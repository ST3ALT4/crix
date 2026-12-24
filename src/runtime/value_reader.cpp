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
    if (kids.size() > MAX_CHILDREN) kids.resize(MAX_CHILDREN);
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

std::vector<unsigned char> base64_decode(const std::string &s) {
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

bool is_vla_grid(const std::string &type) {
  return array_dims(type).size() >= 2 && type.find("[]") != std::string::npos;
}

void read_vla_grid(dap::Session *session, const dap::Variable &v,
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
