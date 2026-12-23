#include <algorithm>
#include <cstdlib>
#include "runtime/runtime_analyze.h"
#include "common/compiler_helper.h"
#include "common/temp_files.h"
#include "runtime/harness_generator.h"
#include "common/language.h"
#include "common/subprocess.h"
#include "common/trace_model.h"
#include "common/value_utils.h"
#include "static/fact_extractor.h"

#include <dap/dap.h>
#include <dap/io.h>
#include <dap/protocol.h>
#include <dap/network.h>
#include <dap/session.h>
#include <dap/typeof.h>

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <iostream>
#include <memory>
#include <atomic>
#include <mutex>
#include <regex>
#include <condition_variable>
#include <unordered_map>
#include <unordered_set>
#include <chrono>
#include <thread>
#include <sys/select.h>

namespace {
// Set while runtime_analyze_dap runs on this thread: true once the debug adapter
// is dead (exited, crashed, or killed by the memory watchdog). cppdap never
// answers a request whose adapter is gone, so every wait checks it.
thread_local const std::atomic<bool> *t_adapter_dead = nullptr;

// cppdap drops an error response without a "message" field (lldb-dap sends them,
// e.g. "variable not available") and never completes its future; it only reports
// this text to the session's error handler, which counts it here.
constexpr const char *DROPPED_RESPONSE = "Failed to deserialize message";
thread_local std::atomic<int> *t_dropped_responses = nullptr;

// Requests are sent one at a time, so a dropped response answers the one waited for.
template <typename T>
dap::ResponseOrError<T> await_response(dap::future<dap::ResponseOrError<T>> f) {
  while (f.wait_for(std::chrono::milliseconds(20)) == dap::future_status::timeout) {
    if (t_adapter_dead && t_adapter_dead->load()) return dap::Error("debug adapter stopped");
    if (t_dropped_responses && t_dropped_responses->exchange(0) > 0) {
      // It may have been for a request nobody waits for (a step): allow a late answer.
      if (f.wait_for(std::chrono::milliseconds(200)) == dap::future_status::timeout)
        return dap::Error("the debug adapter reported an error");
      break;
    }
  }
  return f.get();
}
}  // namespace

namespace dap {
struct CrixLaunchRequest : public LaunchRequest {
  string program;
  string cwd;
  boolean stopOnEntry = false;
  optional<boolean> showReturnValue;     // debugpy
  optional<string> mode;  // dlv: "exec" to debug a prebuilt binary
  optional<array<string>> initCommands;  // lldb-dap: run before the target is created
};

DAP_DECLARE_STRUCT_TYPEINFO(CrixLaunchRequest);
DAP_IMPLEMENT_STRUCT_TYPEINFO_EXT(
    CrixLaunchRequest,
    LaunchRequest,
    "launch",
    DAP_FIELD(program, "program"),
    DAP_FIELD(cwd, "cwd"),
    DAP_FIELD(stopOnEntry, "stopOnEntry"),
    DAP_FIELD(showReturnValue, "showReturnValue"),
    DAP_FIELD(mode, "mode"),
    DAP_FIELD(initCommands, "initCommands")
);
} // namespace dap

// Grouping entries some adapters (debugpy) add next to real variables.
static bool is_adapter_pseudo_variable(const std::string &name) {
  if (name.size() > 4 && name.rfind("__", 0) == 0 && name.compare(name.size() - 2, 2, "__") == 0)
    return true;   // Python dunders (__module__, __qualname__, ... of class bodies)
  if (name.rfind("(return) ", 0) == 0) return true;   // debugpy's showReturnValue
  return name == "special variables" || name == "function variables" ||
         name == "class variables" || name == "protected variables" || name == "len()";
}

// Python names bound to code rather than data (imports, functions, classes,
// typing forms). A module scope holds hundreds after `from x import *`; fetching
// and expanding them every step makes tracing crawl, and they are never drawn.
static bool is_code_value(const dap::Variable &v) {
  static const char *prefixes[] = {"<module ", "<function ", "<built-in ", "<class ", "<bound method ",
                                   "<cyfunction ", "<method ", "typing.", "<enum "};
  for (const char *p : prefixes)
    if (v.value.rfind(p, 0) == 0) return true;
  const std::string t = v.type.value("");
  return t == "module" || t == "function" || t == "type" || t == "builtin_function_or_method" ||
         t == "_SpecialForm" || t == "_GenericAlias" || t == "_SpecialGenericAlias" || t == "ABCMeta" ||
         t == "EnumType" || t == "EnumMeta" || t == "TypeVar";
}

static std::vector<dap::Variable> real_variables(const std::vector<dap::Variable> &vars) {
  std::vector<dap::Variable> out;
  out.reserve(vars.size());
  for (const auto &v : vars) {
    if (!is_adapter_pseudo_variable(v.name) && !is_code_value(v)) out.push_back(v);
  }
  return out;
}

static bool all_index_names(const std::vector<dap::Variable> &vars) {
  if (vars.empty()) return false;
  for (const auto &v : vars) {
    if (v.name.empty() || v.name.find_first_not_of("0123456789") != std::string::npos) return false;
  }
  return true;
}

// ── Rust values ──────────────────────────────────────────────────────────────
// Nodes are wrapped (Option<Rc<RefCell<TreeNode>>>). Unwrapped here into what
// C++ shows, a pointer to the node, so the rest of crix sees one shape.

static bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

static bool rust_smart_pointer(const std::string &t) {
  return starts_with(t, "alloc::boxed::Box<") || starts_with(t, "alloc::rc::Rc<") ||
         starts_with(t, "alloc::sync::Arc<");
}

static bool rust_reference(const std::string &t) {
  return t.size() > 1 && t[0] == '&' && t[1] != '[' && !starts_with(t, "&str");
}

static const char RUST_OPTION[] = "core::option::Option<";
static const char RUST_REFCELL[] = "core::cell::RefCell<";

// "core::option::Option<alloc::boxed::Box<m::Node, A>>" -> "m::Node *"
static std::string rust_pointee(std::string t) {
  for (bool again = true; again;) {
    again = false;
    if (rust_reference(t)) {
      t = t.substr(starts_with(t, "&mut ") ? 5 : 1);
      again = true;
    } else if (starts_with(t, RUST_OPTION) || starts_with(t, RUST_REFCELL) || rust_smart_pointer(t)) {
      size_t i = t.find('<') + 1, e = i;
      for (int depth = 0; e < t.size() && !(depth == 0 && (t[e] == ',' || t[e] == '>')); ++e)
        depth += t[e] == '<' ? 1 : t[e] == '>' ? -1 : 0;
      t = t.substr(i, e - i);
      again = true;
    }
  }
  while (!t.empty() && (t.back() == ' ' || t.back() == '*')) t.pop_back();
  return t + " *";
}

static dap::Variable unwrap_rust(dap::Session *session, dap::Variable var) {
  const std::string name = var.name;
  auto child = [&](const char *wanted) {
    dap::VariablesRequest req;
    req.variablesReference = var.variablesReference;
    auto res = await_response(session->send(req));
    if (res.error) return false;
    for (const auto &c : res.response.variables)
      if (!wanted || c.name == wanted) {
        const dap::Variable found = c;   // `c` lives in res
        var = found;
        return true;
      }
    return false;
  };
  for (int i = 0; i < 12; ++i) {
    std::string t = var.type.value("");
    int stars = 0;
    for (; !t.empty() && (t.back() == ' ' || t.back() == '*'); t.pop_back()) stars += t.back() == '*';
    if (t == "alloc::string::String" || starts_with(t, "&str") || starts_with(t, "&mut str")) {
      var.variablesReference = 0;   // text, not a list of characters
      break;
    }
    if (var.variablesReference <= 0) break;
    const std::string value = var.value;
    if (starts_with(t, RUST_OPTION)) {
      const std::string inner = t.substr(sizeof(RUST_OPTION) - 1);
      if (!rust_smart_pointer(inner) && !rust_reference(inner)) break;
      if (value == "None" || (value.size() > 5 && value.compare(value.size() - 5, 5, " None") == 0 && stars)) {
        var.type = rust_pointee(t);
        var.value = "0x0";
        var.variablesReference = 0;
        break;
      }
      if (!child("0")) break;
    } else if (rust_smart_pointer(t) && !starts_with(t, "alloc::boxed::Box<")) {
      if (!child("value")) break;
    } else if (starts_with(t, RUST_REFCELL)) {
      if (!child("value")) break;
      const std::string inner = var.type.value("");
      std::string at = var.memoryReference.value("");
      // a struct in the cell is a node: refer to it by address
      if (var.variablesReference > 0 && starts_with(at, "0x") && !inner.empty() && inner.back() != '*' &&
          !starts_with(inner, "alloc::") && !starts_with(inner, "core::") && !starts_with(inner, "std::") &&
          inner[0] != '(' && inner[0] != '&' && inner.find('[') == std::string::npos) {
        for (char &c : at) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (at.size() < 18) at.insert(2, 18 - at.size(), '0');
        var.type = inner + " *";
        var.value = at;
        break;
      }
    } else if (stars >= 2) {   // &Box<Node>, &&Node
      if (!child(nullptr)) break;
    } else if (starts_with(t, "alloc::collections::binary_heap::BinaryHeap<")) {
      const auto type = var.type;
      if (!child("data")) break;
      var.type = type;
      break;
    } else {
      break;
    }
  }
  // "0x... {val:1, next:...}" -> the address, as for C++
  const std::string v = var.value;
  const size_t brace = v.find(" {");
  if (starts_with(v, "0x") && brace != std::string::npos) var.value = v.substr(0, brace);
  var.name = name;
  return var;
}

thread_local bool t_rust = false;   // the traced program is Rust

static RuntimeValue parse_variable(
    dap::Session *session,
    const dap::Variable &wrapped,
    std::unordered_set<int64_t> &visited_refs,
    int &nodes_budget,
    int depth = 0,
    const std::string &parent_type = "") {
  const dap::Variable var = t_rust ? unwrap_rust(session, wrapped) : wrapped;
  RuntimeValue rv;
  rv.type_name = var.type.value("");
  rv.raw_value = var.value;

  if ((crix::is_null_address(rv.raw_value) || crix::has_dap_error(rv.raw_value)) &&
      rv.type_name.find('*') != std::string::npos) {
    rv.kind = ValueKind::POINTER;
    return rv;
  }

  // Dynamic Structure-Aware Expansion:
  // 1. Regular scope variables expand up to depth 2.
  // 2. Self-referential or pointer-connected structures (trees, lists) dynamically
  //    continue expanding as long as nodes_budget > 0 and unvisited.
  bool same_type_chain = (!parent_type.empty() && !rv.type_name.empty() &&
                          (rv.type_name == parent_type ||
                           rv.type_name.find(parent_type) != std::string::npos ||
                           parent_type.find(rv.type_name) != std::string::npos));
  bool can_expand = (depth < 2) || (same_type_chain && nodes_budget > 0);

  if (var.variablesReference > 0 && can_expand &&
      visited_refs.find(var.variablesReference) == visited_refs.end()) {
    visited_refs.insert(var.variablesReference);
    nodes_budget--;

    // An uninitialized container reports garbage sizes ("size=4294967295"):
    // never fetch more than MAX_CHILDREN children, and none of an absurd one.
    constexpr int MAX_CHILDREN = 256;
    const size_t sz = rv.raw_value.find("size=");
    if (sz != std::string::npos && std::strtoull(rv.raw_value.c_str() + sz + 5, nullptr, 10) > 1000000ull) {
      rv.kind = ValueKind::ARRAY;
      return rv;
    }
    dap::VariablesRequest child_req;
    child_req.variablesReference = var.variablesReference;
    child_req.start = 0;
    child_req.count = MAX_CHILDREN;
    auto child_res = await_response(session->send(child_req));

    const std::vector<dap::Variable> kids =
        child_res.error ? std::vector<dap::Variable>{} : real_variables(child_res.response.variables);
    if (!kids.empty()) {
      bool is_array = false;
      if (rv.type_name.find('[') != std::string::npos ||
          kids[0].name.rfind("[", 0) == 0 ||
          all_index_names(kids)) {  // Python lists/tuples: "0", "1", ...
        is_array = true;
      }

      std::string current_base_type = rv.type_name;
      size_t star = current_base_type.find('*');
      if (star != std::string::npos) current_base_type = current_base_type.substr(0, star);
      while (!current_base_type.empty() && (current_base_type.back() == ' ' || current_base_type.back() == '*'))
        current_base_type.pop_back();

      if (is_array) {
        rv.kind = ValueKind::ARRAY;
        for (const auto &c : kids) {
          rv.elements.push_back(parse_variable(session, c, visited_refs, nodes_budget, depth + 1, current_base_type));
        }
      } else {
        rv.kind = ValueKind::STRUCT;
        for (const auto &c : kids) {
          rv.fields.push_back({c.name, parse_variable(session, c, visited_refs, nodes_budget, depth + 1, current_base_type)});
        }
      }
      return rv;
    }
  }

  if (rv.type_name.find('*') != std::string::npos) {
    rv.kind = ValueKind::POINTER;
  } else {
    rv.kind = ValueKind::PRIMITIVE;
  }
  return rv;
}

// ── Multi-dimensional variable-length arrays (C / C++) ───────────────────────

// Sizes in a type like "int[3][]": -1 = not known to the debugger.
static std::vector<int> array_dims(const std::string &type) {
  std::vector<int> dims;
  size_t i = type.find('[');
  while (i != std::string::npos && i < type.size() && type[i] == '[') {
    const size_t e = type.find(']', i);
    if (e == std::string::npos || type.find_first_not_of("0123456789", i + 1) != e) return {};
    dims.push_back(e == i + 1 ? -1 : std::atoi(type.c_str() + i + 1));
    i = e + 1;
  }
  return i == type.size() ? dims : std::vector<int>{};
}

static std::vector<unsigned char> base64_decode(const std::string &s) {
  std::vector<unsigned char> out;
  unsigned buf = 0;
  int bits = 0;
  for (const char c : s) {
    const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                  : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0) break;
    buf = buf << 6 | static_cast<unsigned>(v);
    if ((bits += 6) >= 8) out.push_back(static_cast<unsigned char>(buf >> (bits -= 8)));
  }
  return out;
}

template <typename T>
static std::string number_at(const unsigned char *p) {
  T v;
  std::memcpy(&v, p, sizeof v);
  if constexpr (std::is_floating_point_v<T>) {
    std::ostringstream os;
    os << v;
    return os.str();
  } else {
    return std::to_string(v);
  }
}

struct ElementReader {
  size_t size;
  std::string (*read)(const unsigned char *);
};

static const ElementReader *element_reader(const std::string &type) {
  static const std::map<std::string, ElementReader> readers = {
      {"int", {4, number_at<int32_t>}},
      {"unsigned int", {4, number_at<uint32_t>}},
      {"long", {8, number_at<int64_t>}},
      {"long long", {8, number_at<int64_t>}},
      {"unsigned long", {8, number_at<uint64_t>}},
      {"unsigned long long", {8, number_at<uint64_t>}},
      {"short", {2, number_at<int16_t>}},
      {"float", {4, number_at<float>}},
      {"double", {8, number_at<double>}},
      {"bool", {1, [](const unsigned char *p) { return std::string(*p ? "true" : "false"); }}},
      {"char", {1, [](const unsigned char *p) {
         return std::isprint(*p) ? std::string("'") + static_cast<char>(*p) + "'"
                                 : std::to_string(static_cast<int>(static_cast<signed char>(*p)));
       }}},
  };
  const auto it = readers.find(type);
  return it == readers.end() ? nullptr : &it->second;
}

// lldb forgets all but one size of "int f[m][n]" and shows rows from the wrong
// addresses. Rebuild it from the sizes clang recorded (`size_of(k)`: the k-th
// non-literal one) and the memory itself. Leaves `rv` empty when in doubt.
static void read_vla_grid(dap::Session *session, const dap::Variable &v,
                          const std::function<long long(int)> &size_of, RuntimeValue &rv) {
  constexpr long long MAX_SIDE = 256, MAX_BYTES = 1 << 18;
  const std::string type = v.type.value("");
  const std::string elem = type.substr(0, type.find('['));
  const ElementReader *reader = element_reader(elem);
  std::vector<int> dims = array_dims(type);
  if (!reader || !v.memoryReference) return;
  long long count = 1;
  int k = 0;
  for (int &d : dims) {
    const long long n = d >= 0 ? d : size_of(k++);
    if (n <= 0 || n > MAX_SIDE || (count *= n) > MAX_BYTES) return;
    d = static_cast<int>(n);
  }
  const size_t bytes = static_cast<size_t>(count) * reader->size;
  dap::ReadMemoryRequest req;
  req.memoryReference = *v.memoryReference;
  req.count = static_cast<int64_t>(bytes);
  auto res = await_response(session->send(req));
  if (res.error || !res.response.data) return;
  const std::vector<unsigned char> mem = base64_decode(*res.response.data);
  if (mem.size() < bytes) return;

  size_t at = 0;
  std::function<void(RuntimeValue &, size_t)> fill = [&](RuntimeValue &out, size_t dim) {
    out.kind = ValueKind::ARRAY;
    out.type_name = elem;
    for (size_t d = dim; d < dims.size(); ++d) out.type_name += "[" + std::to_string(dims[d]) + "]";
    out.raw_value = out.type_name;
    for (int i = 0; i < dims[dim]; ++i) {
      RuntimeValue e;
      if (dim + 1 < dims.size()) {
        fill(e, dim + 1);
      } else {
        e.kind = ValueKind::PRIMITIVE;
        e.type_name = elem;
        e.raw_value = reader->read(mem.data() + at);
        at += reader->size;
      }
      out.elements.push_back(std::move(e));
    }
  };
  fill(rv, 0);
}

// The Python that has debugpy: a .venv where crix was started, or crix's own.
static std::string debug_python() {
  for (const std::string &venv : {std::string(".venv"), crix::exe_dir() + "/../.venv"}) {
    std::error_code ec;
    for (const auto &lib : std::filesystem::directory_iterator(venv + "/lib", ec))
      if (std::filesystem::exists(lib.path() / "site-packages" / "debugpy", ec)) return venv + "/bin/python";
  }
  return "python3";
}

// Command line used to launch a DAP adapter by its short name.
// `py_hook` is the directory of PythonHook ("" = none).
static std::vector<std::string> adapter_command(const std::string &adapter, const std::string &py_hook) {
  if (adapter == "debugpy") {
    std::vector<std::string> cmd = {debug_python(), "-m", "debugpy.adapter"};
    if (!py_hook.empty()) {
      const char *old = std::getenv("PYTHONPATH");
      cmd.insert(cmd.begin(), {"env", "PYTHONPATH=" + py_hook + (old && *old ? std::string(":") + old : "")});
    }
    return cmd;
  }
  if (adapter == "dlv-dap") return {"dlv", "dap", "--listen=127.0.0.1:0"};
  // Without this lldb downloads libc's debug symbols (Arch sets a debuginfod
  // server), which stalls a run for seconds to minutes and is never shown.
  return {"env", "-u", "DEBUGINFOD_URLS", adapter};
}

// A Python module crix hands to the adapter, in a directory of its own.
class PythonHook {
public:
  PythonHook(const char *module, const char *source) {
    char dir[] = "/tmp/crix_py_XXXXXX";
    if (!mkdtemp(dir)) return;
    m_dir = dir;
    m_file = m_dir + "/" + module + ".py";
    crix::track_temp_file(m_file);
    crix::track_temp_file(m_dir);
    std::ofstream(m_file) << source;
  }
  ~PythonHook() {
    if (m_dir.empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(m_dir, ec);
    crix::remove_temp_file(m_file);
    crix::remove_temp_file(m_dir);
  }
  PythonHook(const PythonHook &) = delete;
  PythonHook &operator=(const PythonHook &) = delete;
  const std::string &dir() const { return m_dir; }

private:
  std::string m_dir, m_file;
};

// debugpy's debuggee side answers each request in two small writes, and Nagle's
// algorithm then holds the second for 40 ms: a second per step on a nested
// list. This turns it off for the debugger's connection.
static const char DEBUGPY_SITE[] = R"(import socket
_connect = socket.socket.connect
def _connect_nodelay(self, address):
    socket.socket.connect = _connect
    _connect(self, address)
    try:
        self.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except OSError:
        pass
socket.socket.connect = _connect_nodelay
)";

// lldb shows a Rust Vec or HashMap as an opaque struct. The Rust toolchain ships
// formatters for them, but its RefCell one has no children under lldb-dap.
static const char RUST_FORMATTERS[] = R"(class RefCell:
    def __init__(self, obj, _dict):
        self.obj = obj.GetNonSyntheticValue()
    def num_children(self):
        return 1
    def get_child_index(self, name):
        return 0 if name == "value" else -1
    def get_child_at_index(self, index):
        cell = self.obj.GetChildMemberWithName("value").GetNonSyntheticValue()
        return cell.GetChildMemberWithName("value") if index == 0 else None
    def update(self):
        pass
    def has_children(self):
        return True
def __lldb_init_module(debugger, _dict):
    debugger.HandleCommand('type synthetic add -w crix -l crix_rust.RefCell -x "^core::cell::RefCell<.+>$"')
    debugger.HandleCommand("type category enable crix")
)";

static std::vector<std::string> rust_init_commands(const std::string &hook_dir) {
  std::vector<std::string> out;
  std::string sysroot;
  crix::PipedChild rustc = crix::spawn_piped({"rustc", "--print", "sysroot"}, true);
  if (rustc.ok()) {
    char buf[512];
    for (ssize_t n; (n = read(rustc.stdout_fd, buf, sizeof buf)) > 0;) sysroot.append(buf, static_cast<size_t>(n));
    close(rustc.stdin_fd);
    close(rustc.stdout_fd);
    waitpid(rustc.pid, nullptr, 0);
  }
  while (!sysroot.empty() && std::isspace(static_cast<unsigned char>(sysroot.back()))) sysroot.pop_back();
  const std::string lookup = sysroot + "/lib/rustlib/etc/lldb_lookup.py";
  if (!sysroot.empty() && access(lookup.c_str(), R_OK) == 0) out.push_back("command script import \"" + lookup + "\"");
  if (!hook_dir.empty()) out.push_back("command script import \"" + hook_dir + "/crix_rust.py\"");
  return out;
}

// dlv only speaks DAP over TCP: read "DAP server listening at: HOST:PORT" from
// its stdout, connect, and keep draining stdout so dlv never blocks on a full pipe.
static std::shared_ptr<dap::ReaderWriter> connect_tcp_adapter(crix::PipedChild &child,
                                                              std::string &error) {
  std::string line;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (line.find('\n') == std::string::npos) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0) { error = "timed out waiting for the DAP server address"; return nullptr; }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(child.stdout_fd, &rfds);
    timeval tv{static_cast<time_t>(left / 1000), static_cast<suseconds_t>((left % 1000) * 1000)};
    if (select(child.stdout_fd + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
    char buf[256];
    ssize_t n = read(child.stdout_fd, buf, sizeof(buf));
    if (n <= 0) { error = "adapter exited before printing its address"; return nullptr; }
    line.append(buf, static_cast<size_t>(n));
  }
  const size_t colon = line.rfind(':', line.find('\n'));
  const int port = colon == std::string::npos ? 0 : std::atoi(line.c_str() + colon + 1);
  if (port <= 0) { error = "could not parse the DAP server address: " + line; return nullptr; }

  const int out_fd = child.stdout_fd;
  std::thread([out_fd] {
    char sink[512];
    while (read(out_fd, sink, sizeof(sink)) > 0) {}
    close(out_fd);
  }).detach();
  child.stdout_fd = -1;  // owned by the drain thread now

  auto rw = dap::net::connect("127.0.0.1", port, 5000);
  if (!rw) error = "could not connect to the DAP server on port " + std::to_string(port);
  return rw;
}

// Debuggee state shared between DAP event handlers and the stepping loop.
struct DapEventState {
  std::mutex mtx;
  std::condition_variable cv;
  bool is_stopped = false;
  bool is_terminated = false;
  int64_t stopped_tid = 0;
  std::string accumulated_stdout;
};

static void register_event_handlers(dap::Session *session, DapEventState &st, const std::string &entry) {
  session->registerHandler([session, entry](const dap::InitializedEvent &) {
    if (!entry.empty()) {
      // Breakpoint at entry function to start tracing from user code
      dap::SetFunctionBreakpointsRequest fbp;
      dap::FunctionBreakpoint bp;
      bp.name = entry;
      fbp.breakpoints = {bp};
      await_response(session->send(fbp));
    }

    session->send(dap::ConfigurationDoneRequest{});
  });

  session->registerHandler([&st](const dap::StoppedEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_stopped = true;
    st.stopped_tid = ev.threadId.value(0);
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::OutputEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    // Only capture program stdout, not DAP adapter console messages
    std::string category = ev.category.value("");
    if (category == "stdout" || category == "") {
      st.accumulated_stdout += ev.output;
    }
  });

  session->registerHandler([&st](const dap::TerminatedEvent &) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_terminated = true;
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::ExitedEvent &) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_terminated = true;
    st.cv.notify_one();
  });
}

// True when a stack frame belongs to the traced source file (or, with no
// source file, to any non-system file).
static bool is_user_source(const std::string &frame_file, const std::string &frame_path,
                           const std::string &src_basename) {
  if (!src_basename.empty()) {
    return frame_file == src_basename || crix::path_basename(frame_path) == src_basename;
  }
  return !frame_file.empty() && frame_path.find("/usr/") == std::string::npos;
}

// Which locals of the two innermost frames have been initialized. Debuggers
// list every local of a C / C++ / Rust scope from its first line on; until the
// declaration runs it holds whatever was on the stack: a pointer to nowhere, a
// vector of 4 billion elements, or a variable-length array of random size that
// makes lldb allocate gigabytes just to list it.
class LiveLocals {
public:
  // `only_known`: hide locals that are not in the source (Rust's `for` and
  // `println!` expand to some named iter and args).
  LiveLocals(const ProgramGraph *graph, bool only_known) {
    if (!graph) return;
    if (only_known)
      for (const auto &s : graph->symbols) m_known.insert(s.name);
    if (!m_known.empty()) m_known.insert("self");
    std::vector<std::string> lines;
    std::stringstream text(graph->source);
    for (std::string l; std::getline(text, l);) lines.push_back(l);
    for (const auto &s : graph->symbols) {
      if (s.function < 0 || s.param || s.def_line < 0 || s.kind != 13) continue;
      Local &v = m_locals[graph->symbols[static_cast<size_t>(s.function)].name][s.name];
      if (v.line < 0 || s.def_line + 1 < v.line) {   // the first of several scopes
        v.line = s.def_line + 1;
        v.col = s.def_col;
      }
      // name[expr] with a non-literal size
      if (static_cast<size_t>(s.def_line) < lines.size() && s.def_col >= 0) {
        const std::string &l = lines[static_cast<size_t>(s.def_line)];
        size_t i = static_cast<size_t>(s.def_col) + s.name.size();
        while (i < l.size() && l[i] == ' ') ++i;
        if (i < l.size() && l[i] == '[') {
          const size_t end = l.find_first_of("=;", i);
          for (size_t k = i; k < std::min(end, l.size()); ++k) v.vla |= std::isalpha(static_cast<unsigned char>(l[k])) != 0;
          v.sizes = variable_sizes(l, i);
        }
      }
    }
    for (const auto &s : graph->symbols)
      if (s.function >= 0 && s.param) m_params[graph->symbols[static_cast<size_t>(s.function)].name].push_back(s.name);
  }

  // Call at every recorded stop, before reading variables.
  void enter(const std::vector<dap::StackFrame> &stack) {
    const size_t depth = stack.size();
    if (m_locals.empty()) return;
    while (m_frames.size() > depth) m_frames.pop_back();
    m_frames.resize(depth);
    const bool stayed = m_last_depth == depth;
    m_last_depth = depth;
    m_at.clear();
    for (size_t i = 0; i < std::min<size_t>(2, depth); ++i) {
      const std::string fn = facts::base_function_name(stack[i].name);
      const int line = static_cast<int>(stack[i].line);
      Frame &f = m_frames[depth - 1 - i];   // outermost first
      if (f.function != fn) f = {fn, {}, 0};
      auto it = m_locals.find(fn);
      if (it != m_locals.end())
        for (const auto &[name, v] : it->second)
          // past its line, or stopped again on it without leaving (a one-line loop)
          if (line > v.line || (i == 0 && stayed && f.last_line == line && line == v.line)) f.live.insert(name);
      if (i == 0) f.last_line = line;
      m_at.push_back(depth - 1 - i);
    }
  }

  // clang keeps the sizes of a function's variable-length arrays in hidden
  // variables __vla_expr0, 1, ... in declaration order. The number of the first
  // one of `name`, -1 if unknown.
  int first_vla_size(size_t frame, const std::string &name) const {
    const Local *v = find(frame, name);
    if (!v || !v->sizes) return -1;
    int before = 0;
    for (const auto &[n, o] : m_locals.at(m_frames[m_at[frame]].function))
      if (o.line < v->line || (o.line == v->line && o.col < v->col)) before += o.sizes;
    return before;
  }

  bool is_live(size_t frame, const std::string &name) const {
    if (!m_known.empty() && !m_known.count(name.substr(0, name.find(" @ ")))) return false;
    const Local *v = find(frame, name);
    return !v || m_frames[m_at[frame]].live.count(name) > 0;
  }

  // True while the frame has a variable-length array that is not declared yet:
  // listing its locals would read the array's random size, so read the
  // initialized ones by name instead.
  bool must_read_by_name(size_t frame, std::vector<std::string> &names) const {
    if (frame >= m_at.size()) return false;
    const Frame &f = m_frames[m_at[frame]];
    auto it = m_locals.find(f.function);
    if (it == m_locals.end()) return false;
    bool pending = false;
    for (const auto &[name, v] : it->second) pending |= v.vla && !f.live.count(name);
    if (!pending) return false;
    auto p = m_params.find(f.function);
    if (p != m_params.end()) names = p->second;
    names.insert(names.end(), f.live.begin(), f.live.end());
    return true;
  }

private:
  struct Local { int line = -1, col = 0; bool vla = false; int sizes = 0; };

  // Sizes in "[m][n + 1][26]" that are not literals.
  static int variable_sizes(const std::string &l, size_t i) {
    int n = 0;
    while (i < l.size() && l[i] == '[') {
      int depth = 0;
      bool word = false;
      for (; i < l.size(); ++i) {
        depth += l[i] == '[' ? 1 : l[i] == ']' ? -1 : 0;
        word |= std::isalpha(static_cast<unsigned char>(l[i])) != 0;
        if (depth == 0) break;
      }
      n += word;
      ++i;
    }
    return n;
  }
  struct Frame { std::string function; std::set<std::string> live; int last_line = 0; };

  const Local *find(size_t frame, const std::string &name) const {
    if (frame >= m_at.size()) return nullptr;
    auto it = m_locals.find(m_frames[m_at[frame]].function);
    if (it == m_locals.end()) return nullptr;
    auto v = it->second.find(name.substr(0, name.find(" @ ")));
    return v == it->second.end() ? nullptr : &v->second;
  }

  std::set<std::string> m_known;
  std::map<std::string, std::map<std::string, Local>> m_locals;   // function -> local -> declaration
  std::map<std::string, std::vector<std::string>> m_params;
  std::vector<Frame> m_frames;                                    // outermost first
  std::vector<size_t> m_at;                                       // m_frames index of stack frame 0, 1
  size_t m_last_depth = 0;
};

// Name without scope and parameters: "Solution::f(int)", "Solution.f", "m::Solution::f" -> "f".
static std::string bare_function(const std::string &name) {
  const std::string head = name.substr(0, name.find('('));
  const size_t cut = head.find_last_of(":.");
  return cut == std::string::npos ? head : head.substr(cut + 1);
}

// The C expression that reads a value of this return type where the call put
// it, right after it returned; "" for types that are not one plain register.
static std::string return_register(const std::string &type) {
#if defined(__x86_64__)
  const std::string reg = "$rax";
#elif defined(__aarch64__)
  const std::string reg = "$x0";
#else
  return "";
#endif
  if (type.empty()) return "";
  if (type == "bool") return "(bool)((int)" + reg + " & 1)";
  if (type.back() == '*') return "(void *)" + reg;
  static const std::map<std::string, std::string> c_types = {
      {"int", "int"}, {"char", "char"}, {"long", "long"}, {"long long", "long long"}, {"unsigned", "unsigned"},
      {"unsigned int", "unsigned"}, {"size_t", "unsigned long"}, {"int64_t", "long long"},
      {"i32", "int"}, {"i64", "long long"}, {"u32", "unsigned"}, {"u64", "unsigned long long"},
      {"usize", "unsigned long"}, {"isize", "long"}};
  const auto it = c_types.find(type);
  return it == c_types.end() ? "" : "(" + it->second + ")" + reg;
}

// What `callee` returned to the frame we are now stopped in.
static std::string read_return_value(dap::Session *session, int64_t frame_id, const std::string &callee,
                                     bool is_python, const std::map<std::string, std::string> &types) {
  const std::string name = bare_function(callee);
  if (is_python) {
    dap::ScopesRequest sc_req;
    sc_req.frameId = frame_id;
    auto sc_res = await_response(session->send(sc_req));
    if (sc_res.error) return "";
    for (const auto &scope : sc_res.response.scopes) {
      if (scope.name != "Locals") continue;
      dap::VariablesRequest vr;
      vr.variablesReference = scope.variablesReference;
      auto vars = await_response(session->send(vr));
      if (vars.error) return "";
      for (const auto &v : vars.response.variables)
        if (v.name.rfind("(return) ", 0) == 0 && bare_function(v.name.substr(9)) == name) return v.value;
    }
    return "";
  }
  const auto type = types.find(name);
  const std::string expr = type == types.end() ? "" : return_register(type->second);
  if (expr.empty()) return "";
  dap::EvaluateRequest er;
  er.expression = expr;
  er.frameId = frame_id;
  er.context = "watch";
  auto res = await_response(session->send(er));
  return res.error ? "" : std::string(res.response.result);
}

// Fills record.call_stack and record.variables from the stopped thread's frames.
// Variables are only fetched for the two innermost user frames.
static void capture_frames(dap::Session *session,
                           const std::vector<dap::StackFrame> &frames,
                           const std::string &src_basename,
                           const LiveLocals &live,
                           StepRecord &record) {
  std::unordered_set<std::string> seen_vars;

  for (size_t frame_idx = 0; frame_idx < frames.size(); ++frame_idx) {
    const auto &sf = frames[frame_idx];
    StackFrameInfo sfi;
    sfi.id = sf.id;
    sfi.name = sf.name;
    sfi.file = sf.source.value({}).name.value("");
    sfi.line = static_cast<int>(sf.line);
    sfi.col = static_cast<int>(sf.column);

    std::string sf_path = sf.source.value({}).path.value("");
    if (sfi.file.empty() && !sf_path.empty()) {
      sfi.file = crix::path_basename(sf_path); // debugpy sends only `path`
    }

    // Only query variables for user frames within direct call chain
    bool is_user_frame = sf.source.has_value() && !sfi.file.empty() &&
                         (sfi.file == src_basename || sf_path.find("/usr/") == std::string::npos);

    auto evaluate = [&](const std::string &expr) {
      dap::EvaluateRequest er;
      er.expression = expr;
      er.frameId = sf.id;
      er.context = "variables";
      return await_response(session->send(er));
    };
    auto keep = [&](const dap::Variable &v) {
      std::unordered_set<int64_t> visited_refs;
      int nodes_budget = 128;
      RuntimeValue rv;
      const std::string type = v.type.value("");
      if (array_dims(type).size() >= 2 && type.find("[]") != std::string::npos) {
        rv.type_name = type;
        rv.raw_value = type;
        rv.kind = ValueKind::ARRAY;
        const int first = live.first_vla_size(frame_idx, v.name);
        if (first >= 0)
          read_vla_grid(session, v, [&](int k) {
            auto res = evaluate("__vla_expr" + std::to_string(first + k));
            return res.error ? 0LL : std::atoll(std::string(res.response.result).c_str());
          }, rv);
      } else {
        rv = parse_variable(session, v, visited_refs, nodes_budget, 0, "");
      }
      sfi.variables.push_back({v.name, rv});

      // Include in record.variables (top frame takes precedence)
      if (frame_idx == 0 || seen_vars.find(v.name) == seen_vars.end()) {
        record.variables.push_back({v.name, rv});
        seen_vars.insert(v.name);
      }
    };
    std::vector<std::string> by_name;
    if (is_user_frame && frame_idx < 2 && live.must_read_by_name(frame_idx, by_name)) {
      for (const std::string &name : by_name) {
        auto res = evaluate(name);
        if (res.error) continue;
        dap::Variable v;
        v.memoryReference = res.response.memoryReference;
        v.name = name;
        v.value = res.response.result;
        v.type = res.response.type;
        v.variablesReference = res.response.variablesReference;
        keep(v);
      }
    } else if (is_user_frame && frame_idx < 2) {
      dap::ScopesRequest sc_req;
      sc_req.frameId = sf.id;
      auto sc_res = await_response(session->send(sc_req));
      if (!sc_res.error) {
        for (const auto &scope : sc_res.response.scopes) {
          if (scope.name != "Locals" && scope.name != "Arguments") continue;
          dap::VariablesRequest vr;
          vr.variablesReference = scope.variablesReference;
          auto vr_res = await_response(session->send(vr));
          if (vr_res.error) continue;
          for (const auto &v : real_variables(vr_res.response.variables))
            if (live.is_live(frame_idx, v.name)) keep(v);
        }
      }
    }
    record.call_stack.push_back(sfi);
  }
}

// "grid[0][1]" -> "grid", {0, 1}
static std::string split_path(const std::string &path, std::vector<std::string> &indexes) {
  size_t i = path.find('[');
  const std::string name = path.substr(0, i);
  while (i != std::string::npos && i < path.size()) {
    const size_t e = path.find(']', i);
    if (e == std::string::npos) break;
    indexes.push_back(path.substr(i + 1, e - i - 1));
    i = path.find('[', e);
  }
  return name;
}

// The value of `path` as recorded; "" if the step does not show it.
static std::string recorded_value(const StepRecord &record, const std::string &path) {
  std::vector<std::string> indexes;
  const std::string name = split_path(path, indexes);
  if (record.call_stack.empty()) return "";
  for (const auto &[n, value] : record.call_stack[0].variables) {
    if (n != name) continue;
    const RuntimeValue *v = &value;
    for (const std::string &i : indexes) {
      const size_t k = std::strtoull(i.c_str(), nullptr, 10);
      if (k >= v->elements.size()) return "";
      v = &v->elements[k];
    }
    return v->to_string();
  }
  return "";
}

// Writes one value into the stopped program. setVariable goes through the
// debugger's own view of a container; elements behind a plain C pointer are not
// in that view, so those are assigned with an expression.
static bool write_value(dap::Session *session, int64_t frame_id, const MidRunOverride &ov) {
  std::vector<std::string> indexes;
  const std::string name = split_path(ov.var_name, indexes);
  auto children = [&](dap::integer ref) {
    dap::VariablesRequest vr;
    vr.variablesReference = ref;
    auto res = await_response(session->send(vr));
    return res.error ? std::vector<dap::Variable>{} : std::vector<dap::Variable>(res.response.variables);
  };
  dap::ScopesRequest sc_req;
  sc_req.frameId = frame_id;
  auto scopes = await_response(session->send(sc_req));
  if (scopes.error) return false;
  for (const auto &scope : scopes.response.scopes) {
    if (scope.name != "Locals" && scope.name != "Arguments") continue;
    dap::integer holder = scope.variablesReference;
    std::string leaf = name;
    bool found = false;
    for (size_t depth = 0;; ++depth) {
      const auto vars = children(holder);
      const auto it = std::find_if(vars.begin(), vars.end(), [&](const dap::Variable &v) {
        return v.name == leaf || (depth > 0 && v.name == "[" + leaf + "]");
      });
      if (it == vars.end()) break;
      leaf = it->name;
      if (depth == indexes.size()) {
        found = true;
        break;
      }
      holder = it->variablesReference;
      if (holder <= 0) break;
      leaf = indexes[depth];
    }
    if (!found) continue;
    dap::SetVariableRequest set;
    set.variablesReference = holder;
    set.name = leaf;
    set.value = ov.new_value;
    if (!await_response(session->send(set)).error) return true;
  }
  dap::EvaluateRequest eval;
  eval.expression = ov.var_name + " = " + ov.new_value;
  eval.frameId = frame_id;
  eval.context = "watch";
  return !await_response(session->send(eval)).error;
}

bool valid_mid_run_edit(const MidRunOverride &edit) {
  static const std::regex name(R"([A-Za-z_]\w*(\[\d{1,9}\])*)");
  static const std::regex value(R"(-?\d{1,20}(\.\d{1,20})?|true|false|True|False|None|'([^'\\\n]|\\.)*'|"([^"\\\n]|\\.)*")");
  return edit.var_name.size() <= 100 && edit.new_value.size() <= 200 && std::regex_match(edit.var_name, name) &&
         std::regex_match(edit.new_value, value);
}

// Kills the debug adapter when its resident memory passes a limit. One request
// (an adapter expanding a huge or uninitialized container) can take gigabytes
// before it answers, so this polls from its own thread instead of between steps.
// Limit: $CRIX_ADAPTER_MAX_MB, default 3072. Linux /proc only; elsewhere a no-op.
class AdapterWatchdog {
public:
  explicit AdapterWatchdog(pid_t pid) : m_pid(pid) {
    long mb = 3072;
    if (const char *env = std::getenv("CRIX_ADAPTER_MAX_MB")) mb = std::max(64L, std::atol(env));
    m_limit_mb = mb;
    m_thread = std::thread([this] { run(); });
  }
  ~AdapterWatchdog() {
    m_stop = true;
    m_thread.join();
  }
  bool tripped() const { return m_tripped; }
  const std::atomic<bool> &dead() const { return m_dead; }
  std::string message() const {
    return "Trace stopped: the debug adapter used more than " + std::to_string(m_limit_mb) +
           " MB of memory (limit: CRIX_ADAPTER_MAX_MB).";
  }

private:
  // Running or sleeping; a zombie or a missing process is dead (never reaped here).
  bool alive() const {
    std::ifstream f("/proc/" + std::to_string(m_pid) + "/stat");
    std::string line;
    if (!std::getline(f, line)) return false;
    const size_t paren = line.rfind(')');
    return paren != std::string::npos && paren + 2 < line.size() && line[paren + 2] != 'Z' && line[paren + 2] != 'X';
  }

  void run() {
    const long page = sysconf(_SC_PAGESIZE);
    const std::string statm = "/proc/" + std::to_string(m_pid) + "/statm";
    while (!m_stop) {
      if (!alive()) {
        m_dead = true;
        return;
      }
      if (FILE *f = fopen(statm.c_str(), "r")) {
        long size = 0, resident = 0;
        const int n = fscanf(f, "%ld %ld", &size, &resident);
        fclose(f);
        if (n == 2 && resident * page / (1024 * 1024) > m_limit_mb) {
          m_tripped = true;
          kill(m_pid, SIGKILL);
          m_dead = true;   // pending requests give up (await_response) and the step loop ends
          return;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }

  pid_t m_pid;
  long m_limit_mb = 0;
  std::atomic<bool> m_stop{false}, m_tripped{false}, m_dead{false};
  std::thread m_thread;
};

// Reap the adapter; SIGKILL it if it hasn't exited after `grace`.
static void wait_or_kill(pid_t pid, std::chrono::milliseconds grace) {
  const auto deadline = std::chrono::steady_clock::now() + grace;
  while (std::chrono::steady_clock::now() < deadline) {
    if (waitpid(pid, nullptr, WNOHANG) == pid) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  kill(pid, SIGKILL);
  waitpid(pid, nullptr, 0);
}

static bool is_harness(const std::string &source_file) {
  std::ifstream f(source_file);
  std::stringstream text;
  text << f.rdbuf();
  return text.str().find("crix_h_env()") != std::string::npos;
}

RuntimeResult runtime_analyze_dap(
    const std::string &binary_path,
    const std::string &source_file,
    const RuntimeConfig &config) {
  RuntimeResult result;
  result.trace.source_file = source_file.empty() ? binary_path : source_file;

  dap::initialize();

  std::string adapter = config.adapter_path.empty()
                            ? detect_dap_adapter(source_file)
                            : config.adapter_path;
  const crix::SourceLanguage lang = crix::language_from_path(source_file);
  bool is_python = lang == crix::SourceLanguage::PYTHON ||
                   adapter.find("debugpy") != std::string::npos;
  bool is_go = lang == crix::SourceLanguage::GO;

  std::optional<PythonHook> py_hook;
  if (adapter == "debugpy") py_hook.emplace("sitecustomize", DEBUGPY_SITE);
  if (lang == crix::SourceLanguage::RUST) py_hook.emplace("crix_rust", RUST_FORMATTERS);
  crix::PipedChild child = crix::spawn_piped(adapter_command(adapter, py_hook ? py_hook->dir() : ""));
  if (!child.ok()) {
    result.error_message = "Failed to launch DAP adapter process.";
    return result;
  }
  const pid_t pid = child.pid;
  AdapterWatchdog watchdog(pid);
  t_adapter_dead = &watchdog.dead();
  std::atomic<int> dropped{0};   // outlives the session, whose thread counts into it
  t_dropped_responses = &dropped;
  struct ResetDead { ~ResetDead() { t_adapter_dead = nullptr; t_dropped_responses = nullptr; } } reset_dead;

  std::shared_ptr<dap::ReaderWriter> rw;
  if (adapter == "dlv-dap") {
    std::string err;
    rw = connect_tcp_adapter(child, err);
    if (!rw) {
      result.error_message = "Failed to connect to DAP adapter (" + adapter + "): " + err;
      crix::kill_and_reap(child);
      return result;
    }
    close(child.stdin_fd);  // dlv doesn't read stdin
    child.stdin_fd = -1;
  } else {
  FILE *in_fp = fdopen(child.stdout_fd, "r");
  FILE *out_fp = fdopen(child.stdin_fd, "w");
  if (!in_fp || !out_fp) {
    result.error_message = "Failed to open stream file descriptors for DAP.";
    if (in_fp) fclose(in_fp); else close(child.stdout_fd);
    if (out_fp) fclose(out_fp); else close(child.stdin_fd);
    child.stdin_fd = child.stdout_fd = -1;
    crix::kill_and_reap(child);
    return result;
  }

  rw = dap::ReaderWriter::create(
      dap::file(in_fp, true),
      dap::file(out_fp, true)
  );
  }

  auto session = dap::Session::create();
  session->onError([&dropped](const char *msg) {
    if (msg && std::string(msg) == DROPPED_RESPONSE) ++dropped;
  });
  session->bind(rw);

  DapEventState ev;
  // A Python script runs from its first line; a harness from its main():
  // module-level precomputation would use up the steps before the answer starts.
  const std::string entry = is_go ? "main.main" : !is_python || is_harness(source_file) ? "main" : "";
  register_event_handlers(session.get(), ev, entry);

  // Initialize
  dap::InitializeRequest init_req;
  init_req.clientID = "crix";
  init_req.adapterID = is_python ? "python" : (adapter == "dlv-dap" ? "go" : "lldb");
  init_req.linesStartAt1 = true;
  init_req.columnsStartAt1 = true;
  auto init_res = await_response(session->send(init_req));
  if (init_res.error) {
    result.error_message = watchdog.tripped() ? watchdog.message()
                           : adapter == "debugpy"
                               ? "Python answers need debugpy, and it did not start. To install it: python3 -m pip install debugpy"
                               : "DAP Initialize failed (" + adapter + "): " + init_res.error.message;
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return result;
  }

  // Launch
  dap::CrixLaunchRequest launch_req;
  launch_req.program = binary_path;
  // An empty "cwd" makes debugpy fail to spawn its launcher; send the real one.
  if (char *cwd = getcwd(nullptr, 0)) {
    launch_req.cwd = cwd;
    free(cwd);
  }
  launch_req.stopOnEntry = entry.empty();
  if (is_python) launch_req.showReturnValue = true;
  if (adapter == "dlv-dap") launch_req.mode = "exec";
  t_rust = lang == crix::SourceLanguage::RUST;
  struct ResetRust { ~ResetRust() { t_rust = false; } } reset_rust;
  if (t_rust) {
    dap::array<dap::string> cmds;
    for (const std::string &c : rust_init_commands(py_hook->dir())) cmds.push_back(c);
    launch_req.initCommands = cmds;
  }
  auto launch_res = await_response(session->send(launch_req));
  if (launch_res.error) {
    result.error_message = watchdog.tripped() ? watchdog.message() : "DAP Launch failed: " + launch_res.error.message;
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return result;
  }

  std::string src_basename = crix::path_basename(source_file);

  size_t step_count = 0;
  int consecutive_non_user_steps = 0;
  const bool uninit = lang == crix::SourceLanguage::C || lang == crix::SourceLanguage::CPP ||
                      lang == crix::SourceLanguage::RUST;
  LiveLocals live(uninit ? config.graph : nullptr, t_rust);
  bool stalled = false;
  // Return registers hold a call's value only if nothing ran since it ended.
  bool direct = false;
  std::map<std::string, std::string> return_types;
  if (HarnessLanguage hl; !is_python && !is_go &&
                          harness_language_from_name(source_file.substr(source_file.rfind('.') + 1), hl)) {
    std::ifstream f(source_file);
    std::ostringstream text;
    text << f.rdbuf();
    return_types = function_return_types(text.str(), hl);
  }

  while (step_count < config.max_steps) {
    std::unique_lock<std::mutex> lk(ev.mtx);
    // Long enough for a busy machine; a trace cut short here would look complete.
    constexpr auto STOP_TIMEOUT = std::chrono::seconds(60);
    const auto deadline = std::chrono::steady_clock::now() + STOP_TIMEOUT;
    while (!ev.is_stopped && !ev.is_terminated && !watchdog.dead() && std::chrono::steady_clock::now() < deadline)
      ev.cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return ev.is_stopped || ev.is_terminated; });

    if (ev.is_terminated || !ev.is_stopped) {
      stalled = !ev.is_terminated && !watchdog.dead();
      break; // program finished, or the adapter died or stalled
    }

    ev.is_stopped = false;
    int64_t tid = ev.stopped_tid;
    std::string step_stdout = std::move(ev.accumulated_stdout);
    ev.accumulated_stdout.clear();
    lk.unlock();

    // Query stack trace
    dap::StackTraceRequest st_req;
    st_req.threadId = tid;
    auto st_res = await_response(session->send(st_req));
    if (st_res.error || st_res.response.stackFrames.empty()) {
      // Step over and continue
      direct = false;
      dap::NextRequest nr;
      nr.threadId = tid;
      session->send(nr);
      continue;
    }

    const auto &top = st_res.response.stackFrames[0];
    std::string frame_file = top.source.value({}).name.value("");
    std::string frame_path = top.source.value({}).path.value("");

    if (!is_user_source(frame_file, frame_path, src_basename)) {
      consecutive_non_user_steps++;
      if (consecutive_non_user_steps > 30) {
        // Prevent getting lost in runtime startup/shutdown
        break;
      }
      direct = false;
      dap::StepOutRequest so;
      so.threadId = tid;
      session->send(so);
      continue;
    }

    // Harness helpers (crix_h_list, crix_h_tree, ...) build inputs; never record them,
    // nor what they call (node constructors): step out until no helper is on the stack.
    const bool in_helper = std::any_of(st_res.response.stackFrames.begin(), st_res.response.stackFrames.end(),
                                       [](const dap::StackFrame &f) { return f.name.find("crix_h_") != std::string::npos; });
    if (in_helper) {
      direct = false;
      dap::StepOutRequest so;
      so.threadId = tid;
      session->send(so);
      continue;
    }

    consecutive_non_user_steps = 0;
    step_count++;

    StepRecord record;
    record.step_number = static_cast<int>(step_count);
    record.file = frame_file.empty() ? src_basename : frame_file;
    record.line = static_cast<int>(top.line);
    record.col = static_cast<int>(top.column);
    record.function_name = top.name;
    record.stdout_chunk = step_stdout;

    if (const StepRecord *prev = result.trace.steps.empty() ? nullptr : &result.trace.steps.back();
        prev && direct && prev->call_stack.size() == st_res.response.stackFrames.size() + 1 &&
        prev->call_stack[1].name == top.name)
      record.return_value = read_return_value(session.get(), top.id, prev->function_name, is_python, return_types);

    live.enter(st_res.response.stackFrames);
    capture_frames(session.get(), st_res.response.stackFrames, src_basename, live, record);
    bool wrote = false;
    for (const MidRunOverride &ov : config.mid_run_overrides) {
      if (ov.step_index != result.trace.steps.size() || !valid_mid_run_edit(ov)) continue;
      MidRunEdit edit{ov, false, recorded_value(record, ov.var_name), ""};
      edit.applied = write_value(session.get(), top.id, ov);
      wrote |= edit.applied;
      result.edits.push_back(edit);
    }
    if (wrote) {   // show what the program holds now, not what was asked for
      record.variables.clear();
      record.call_stack.clear();
      capture_frames(session.get(), st_res.response.stackFrames, src_basename, live, record);
      for (MidRunEdit &edit : result.edits)
        if (edit.request.step_index == result.trace.steps.size()) edit.after = recorded_value(record, edit.request.var_name);
    }

    // Compute deltas from previous step
    if (!result.trace.steps.empty()) {
      record.delta = compute_delta(result.trace.steps.back(), record);
    } else {
      for (const auto &p : record.variables) {
        record.delta.modified_vars.push_back(p.first);
      }
    }

    result.trace.steps.push_back(record);
    direct = true;

    // Advance execution
    if (config.step_into_user_functions) {
      dap::StepInRequest step_in;
      step_in.threadId = tid;
      session->send(step_in);
    } else {
      dap::NextRequest step_next;
      step_next.threadId = tid;
      session->send(step_next);
    }
  }

  const bool watchdog_died = watchdog.dead() && !ev.is_terminated;

  // Disconnect cleanly. Some adapters (debugpy stopped inside a callee) never
  // answer, so don't wait forever.
  dap::DisconnectRequest disc;
  disc.terminateDebuggee = true;
  session->send(disc).wait_for(std::chrono::seconds(5));

  // Make sure the adapter is gone before closing the transport: an adapter that
  // stays alive (debugpy) keeps cppdap's reader blocked, and closing the stream
  // under it deadlocks. Then close transport, destroy session, terminate DAP.
  wait_or_kill(pid, std::chrono::seconds(2));
  rw->close();
  session.reset();
  dap::terminate();

  if (watchdog.tripped()) {
    result.error_message = watchdog.message();
    return result;
  }
  if (stalled || watchdog_died) {
    result.error_message = stalled ? "The debug adapter stopped answering." : "The debug adapter crashed.";
    return result;
  }
  result.success = true;
  return result;
}
