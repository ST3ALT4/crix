#include "runtime/value_reader.h"
#include "common/value_utils.h"
#include "runtime/dap_request.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <type_traits>
#include <unordered_set>

namespace {

// Grouping entries some adapters (debugpy) add next to real variables.
bool is_adapter_pseudo_variable(const std::string &name) {
  if (name.size() > 4 && name.rfind("__", 0) == 0 && name.compare(name.size() - 2, 2, "__") == 0)
    return true;   // Python dunders (__module__, __qualname__, ... of class bodies)
  if (name.rfind("(return) ", 0) == 0) return true;   // debugpy's showReturnValue
  return name == "special variables" || name == "function variables" ||
         name == "class variables" || name == "protected variables" || name == "len()";
}

// Python names bound to code rather than data (imports, functions, classes,
// typing forms). A module scope holds hundreds after `from x import *`; fetching
// and expanding them every step makes tracing crawl, and they are never drawn.
bool is_code_value(const dap::Variable &v) {
  static const char *prefixes[] = {"<module ", "<function ", "<built-in ", "<class ", "<bound method ",
                                   "<cyfunction ", "<method ", "typing.", "<enum "};
  for (const char *p : prefixes)
    if (v.value.rfind(p, 0) == 0) return true;
  const std::string t = v.type.value("");
  return t == "module" || t == "function" || t == "type" || t == "builtin_function_or_method" ||
         t == "_SpecialForm" || t == "_GenericAlias" || t == "_SpecialGenericAlias" || t == "ABCMeta" ||
         t == "EnumType" || t == "EnumMeta" || t == "TypeVar";
}

bool all_index_names(const std::vector<dap::Variable> &vars) {
  if (vars.empty()) return false;
  for (const auto &v : vars) {
    if (v.name.empty() || v.name.find_first_not_of("0123456789") != std::string::npos) return false;
  }
  return true;
}

// ── Rust values ──────────────────────────────────────────────────────────────
// Nodes are wrapped (Option<Rc<RefCell<TreeNode>>>). Unwrapped here into what
// C++ shows, a pointer to the node, so the rest of crix sees one shape.

bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

bool rust_smart_pointer(const std::string &t) {
  return starts_with(t, "alloc::boxed::Box<") || starts_with(t, "alloc::rc::Rc<") ||
         starts_with(t, "alloc::sync::Arc<");
}

bool rust_reference(const std::string &t) {
  return t.size() > 1 && t[0] == '&' && t[1] != '[' && !starts_with(t, "&str");
}

const char RUST_OPTION[] = "core::option::Option<";
const char RUST_REFCELL[] = "core::cell::RefCell<";

// "core::option::Option<alloc::boxed::Box<m::Node, A>>" -> "m::Node *"
std::string rust_pointee(std::string t) {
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

dap::Variable unwrap_rust(dap::Session *session, dap::Variable var) {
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

// What is still allowed while one variable is expanded.
struct Expansion {
  dap::Session *session;
  bool rust;
  std::unordered_set<int64_t> visited_refs;
  int nodes_budget = 128;
  int max_children = 256;
};

RuntimeValue expand(Expansion &ex, const dap::Variable &wrapped, int depth, const std::string &parent_type) {
  const dap::Variable var = ex.rust ? unwrap_rust(ex.session, wrapped) : wrapped;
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
  bool can_expand = (depth < 2) || (same_type_chain && ex.nodes_budget > 0);

  if (var.variablesReference > 0 && can_expand &&
      ex.visited_refs.find(var.variablesReference) == ex.visited_refs.end()) {
    ex.visited_refs.insert(var.variablesReference);
    ex.nodes_budget--;

    // An uninitialized container reports garbage sizes ("size=4294967295"):
    // never fetch more than MAX_CHILDREN children, and none of an absurd one.
    const int MAX_CHILDREN = ex.max_children;
    const size_t sz = rv.raw_value.find("size=");
    if (sz != std::string::npos && std::strtoull(rv.raw_value.c_str() + sz + 5, nullptr, 10) > 1000000ull) {
      rv.kind = ValueKind::ARRAY;
      return rv;
    }
    dap::VariablesRequest child_req;
    child_req.variablesReference = var.variablesReference;
    child_req.start = 0;
    child_req.count = MAX_CHILDREN;
    auto child_res = await_response(ex.session->send(child_req));

    std::vector<dap::Variable> kids =
        child_res.error ? std::vector<dap::Variable>{} : real_variables(child_res.response.variables);
    // debugpy puts the items after the 100th into an entry "more".
    while (kids.size() > 100 && kids.back().name == "more") {
      dap::VariablesRequest rest;
      rest.variablesReference = kids.back().variablesReference;
      kids.pop_back();
      const auto res = await_response(ex.session->send(rest));
      if (res.error) break;
      const std::vector<dap::Variable> more = real_variables(res.response.variables);
      kids.insert(kids.end(), more.begin(), more.end());
    }
    size_t total = kids.size();
    if (sz != std::string::npos) total = std::max<size_t>(total, std::strtoull(rv.raw_value.c_str() + sz + 5, nullptr, 10));
    if (kids.size() > static_cast<size_t>(MAX_CHILDREN)) kids.resize(MAX_CHILDREN);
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
        if (total > kids.size()) rv.total = total;
        for (const auto &c : kids) {
          rv.elements.push_back(expand(ex, c, depth + 1, current_base_type));
        }
      } else {
        rv.kind = ValueKind::STRUCT;
        for (const auto &c : kids) {
          rv.fields.push_back({c.name, expand(ex, c, depth + 1, current_base_type)});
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
std::vector<int> array_dims(const std::string &type) {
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

std::string memory_read(size_t bytes) { return "memory read --force --format x --size 1 --num-per-line 64 --count " + std::to_string(bytes); }

// The bytes in what lldb's `memory read` prints: "0x7ffc10: 0x01 0x00 ..." per line.
std::vector<unsigned char> dumped_bytes(const std::string &text) {
  std::vector<unsigned char> out;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    const size_t colon = line.find(": ");
    if (line.rfind("0x", 0) != 0 || colon == std::string::npos) continue;
    std::istringstream bytes(line.substr(colon + 2));
    for (std::string b; bytes >> b;) out.push_back(static_cast<unsigned char>(std::strtoul(b.c_str(), nullptr, 16)));
  }
  return out;
}

template <typename T>
std::string number_at(const unsigned char *p) {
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

const ElementReader *element_reader(const std::string &type) {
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

RuntimeValue number_in(const std::string &type, const ElementReader &reader, const unsigned char *bytes) {
  RuntimeValue e;
  e.kind = ValueKind::PRIMITIVE;
  e.type_name = type;
  e.raw_value = reader.read(bytes);
  return e;
}

// ── Return values ────────────────────────────────────────────────────────────

// Name without scope and parameters: "Solution::f(int)", "Solution.f", "m::Solution::f" -> "f".
std::string bare_function(const std::string &name) {
  const std::string head = name.substr(0, name.find('('));
  const size_t cut = head.find_last_of(":.");
  return cut == std::string::npos ? head : head.substr(cut + 1);
}

// The C expression that reads a value of this return type where the call put
// it, right after it returned; "" for types that are not one plain register.
std::string return_register(const std::string &type) {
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

}  // namespace

std::vector<dap::Variable> real_variables(const std::vector<dap::Variable> &vars) {
  std::vector<dap::Variable> out;
  out.reserve(vars.size());
  for (const auto &v : vars) {
    if (!is_adapter_pseudo_variable(v.name) && !is_code_value(v)) out.push_back(v);
  }
  return out;
}

RuntimeValue read_variable(dap::Session *session, const dap::Variable &v, bool rust) {
  Expansion ex{session, rust, {}};
  return expand(ex, v, 0, "");
}

namespace {

// "int[5][3]" and Go's "[5][3]int" -> 5, 3
std::vector<int> global_dims(const std::string &type) {
  if (type.empty() || type[0] != '[') return array_dims(type);
  return array_dims(type.substr(0, type.rfind(']') + 1));
}

// Elements up to the last one that differs from those at the end.
size_t in_use(const std::vector<RuntimeValue> &elements) {
  size_t n = elements.size();
  const std::string rest = elements.back().to_string();
  while (n > 0 && elements[n - 1].to_string() == rest) --n;
  return n;
}

void measure(const RuntimeValue &v, size_t level, std::vector<size_t> &used) {
  if (v.kind != ValueKind::ARRAY || v.elements.empty()) return;
  if (used.size() <= level) used.resize(level + 1, 0);
  used[level] = std::max(used[level], in_use(v.elements));
  for (const RuntimeValue &e : v.elements) measure(e, level + 1, used);
}

void cut(RuntimeValue &v, size_t level, const std::vector<int> &dims, const std::vector<size_t> &used) {
  constexpr int SMALL = 16;         // shown whole
  constexpr size_t AT_LEAST = 8;    // shown even if unused
  if (v.kind != ValueKind::ARRAY || level >= dims.size()) return;
  if (dims[level] > SMALL) {
    v.elements.resize(std::min(v.elements.size(), std::max(AT_LEAST, used[level] + 1)));
    v.total = static_cast<size_t>(dims[level]);
  }
  for (RuntimeValue &e : v.elements) cut(e, level + 1, dims, used);
}

// An array of plain numbers, straight from memory: asking lldb for its elements takes
// milliseconds for each row. False if it is of another kind.
bool read_plain_array(dap::Session *session, int64_t frame_id, const dap::Variable &v, const std::vector<int> &dims,
                      size_t limit, RuntimeValue &out) {
  const std::string type = v.type.value(""), value = v.value;   // "int[5] @ 0x555555558040"
  const std::string elem = type.substr(0, type.find('['));
  const ElementReader *reader = element_reader(elem);
  const size_t at = value.find("@ 0x");
  if (!reader || at == std::string::npos || dims.empty() || dims.size() > 2) return false;
  const uint64_t base = std::strtoull(value.c_str() + at + 2, nullptr, 16);
  const auto shown = [&](int n) { return std::min(static_cast<size_t>(n), limit); };
  const size_t rows = dims.size() == 2 ? shown(dims[0]) : 1, cols = shown(dims.back());
  std::vector<RuntimeValue> lines(rows);
  for (size_t r = 0; r < rows; ++r) {
    std::ostringstream command;
    command << "`" << memory_read(cols * reader->size) << " 0x" << std::hex
            << base + r * static_cast<size_t>(dims.back()) * reader->size;
    dap::EvaluateRequest er;
    er.expression = command.str();
    er.frameId = frame_id;
    er.context = "repl";
    const auto res = await_response(session->send(er));
    const std::vector<unsigned char> bytes = res.error ? std::vector<unsigned char>{} : dumped_bytes(res.response.result);
    if (bytes.size() < cols * reader->size) return false;
    RuntimeValue &line = lines[r];
    line.kind = ValueKind::ARRAY;
    line.type_name = line.raw_value = elem + "[" + std::to_string(dims.back()) + "]";
    for (size_t c = 0; c < cols; ++c) line.elements.push_back(number_in(elem, *reader, bytes.data() + c * reader->size));
  }
  if (dims.size() == 1) {
    out = std::move(lines[0]);
  } else {
    out.kind = ValueKind::ARRAY;
    out.elements = std::move(lines);
  }
  out.type_name = type;
  out.raw_value = value;
  return true;
}

}  // namespace

RuntimeValue read_global(dap::Session *session, int64_t frame_id, const dap::Variable &v, bool rust, std::vector<size_t> &used) {
  // The type; dlv has it in front of the value: "[100005]int [0,2,4,...+99941 more]".
  const std::string type = v.type.value("").empty() ? std::string(v.value).substr(0, v.value.find(' ')) : v.type.value("");
  const std::vector<int> dims = global_dims(type);
  const size_t limit = dims.size() > 1 && dims[0] > 32 ? 32 : 256;   // each row is a request of its own
  RuntimeValue out;
  if (!read_plain_array(session, frame_id, v, dims, limit, out)) {
    Expansion ex{session, rust, {}};
    ex.max_children = static_cast<int>(limit);
    out = expand(ex, v, 0, "");
  }
  if (dims.empty()) return out;   // a vector is as long as it should be
  measure(out, 0, used);
  used.resize(std::max(used.size(), dims.size()), 0);
  cut(out, 0, dims, used);
  return out;
}

bool is_vla_grid(const std::string &type) {
  return array_dims(type).size() >= 2 && type.find("[]") != std::string::npos;
}

void read_vla_grid(const std::string &type, const std::function<long long(int)> &size_of,
                   const std::function<std::string(const std::string &)> &memory, RuntimeValue &rv) {
  constexpr long long MAX_SIDE = 256, MAX_BYTES = 1 << 18;
  const std::string elem = type.substr(0, type.find('['));
  const ElementReader *reader = element_reader(elem);
  std::vector<int> dims = array_dims(type);
  if (!reader) return;
  long long count = 1;
  int k = 0;
  for (int &d : dims) {
    const long long n = d >= 0 ? d : size_of(k++);
    if (n <= 0 || n > MAX_SIDE || (count *= n) > MAX_BYTES) return;
    d = static_cast<int>(n);
  }
  const size_t bytes = static_cast<size_t>(count) * reader->size;
  const std::vector<unsigned char> mem =
      dumped_bytes(memory(memory_read(bytes)));
  if (mem.size() < bytes) return;

  size_t at = 0;
  std::function<void(RuntimeValue &, size_t)> fill = [&](RuntimeValue &out, size_t dim) {
    out.kind = ValueKind::ARRAY;
    out.type_name = elem;
    for (size_t d = dim; d < dims.size(); ++d) out.type_name += "[" + std::to_string(dims[d]) + "]";
    out.raw_value = out.type_name;
    for (int i = 0; i < dims[dim]; ++i) {
      if (dim + 1 < dims.size()) {
        fill(out.elements.emplace_back(), dim + 1);
      } else {
        out.elements.push_back(number_in(elem, *reader, mem.data() + at));
        at += reader->size;
      }
    }
  };
  fill(rv, 0);
}

std::string read_return_value(dap::Session *session, int64_t frame_id, const std::string &callee,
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
