#include "runtime/harness_emit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

namespace crix::harness {

namespace {

using L = HarnessLanguage;

// ─────────────────────────────────────────────────────────────────────────────
// Values
// ─────────────────────────────────────────────────────────────────────────────

std::string quote(const std::string& s, char q = '"') {
  std::string o(1, q);
  for (char c : s) {
    if (c == '\\' || c == q) { o += '\\'; o += c; }
    else if (c == '\n') o += "\\n";
    else if (c == '\t') o += "\\t";
    else if (c == '\r') o += "\\r";
    else o += c;
  }
  return o + q;
}

std::string char_of(const Json::Value& v) {
  if (v.isString() && !v.asString().empty()) return v.asString().substr(0, 1);
  if (v.isIntegral()) return std::string(1, static_cast<char>(v.asInt()));
  return " ";
}

std::string number(const Json::Value& v, Base b, L lang) {
  if (b == Base::DOUBLE) {
    std::ostringstream o;
    o.precision(17);
    o << (v.isNumeric() ? v.asDouble() : std::atof(v.asCString()));
    std::string s = o.str();
    if (lang == L::RUST && s.find_first_of(".eE") == std::string::npos) s += ".0";
    return s;
  }
  if (v.isDouble() && !v.isIntegral() && std::abs(v.asDouble()) >= 9.2e18) throw Json::LogicError("number too large");
  long long n = v.isNumeric() ? static_cast<long long>(v.asDouble()) : v.isString() ? std::atoll(v.asCString()) : 0;
  if (v.isIntegral()) n = v.asLargestInt();
  return std::to_string(n);
}

constexpr long long NULL_SENTINEL = -1099511627776LL;

std::string scalar(const Json::Value& v, Base b, L lang) {
  switch (b) {
    case Base::BOOL: {
      const bool x = v.isBool() ? v.asBool() : v.isNumeric() ? v.asDouble() != 0 : v.asString() == "true";
      return lang == L::PYTHON ? (x ? "True" : "False") : (x ? "true" : "false");
    }
    case Base::CHAR:
      return lang == L::PYTHON ? quote(char_of(v)) : quote(char_of(v), '\'');
    case Base::STRING: {
      const std::string s = v.isString() ? v.asString() : v.toStyledString();
      if (lang == L::RUST) return "String::from(" + quote(s) + ")";
      return quote(s);
    }
    default:
      return number(v, b, lang);
  }
}

// Node values of a list / level-order tree ("null" -> sentinel / None).
std::string node_values(const Json::Value& v, L lang, bool tree) {
  std::string o;
  for (Json::ArrayIndex i = 0; i < v.size(); ++i) {
    if (i) o += ", ";
    const Json::Value& e = v[i];
    if (lang == L::RUST && tree) o += e.isNull() ? "None" : "Some(" + number(e, Base::INT, lang) + ")";
    else if (lang == L::PYTHON) o += e.isNull() ? "None" : number(e, Base::INT, lang);
    else if (e.isNull()) o += lang == L::GO ? "crixNull" : "CRIX_NULL";
    else o += number(e, Base::INT, lang);
  }
  return o;
}

// Literal of `v` with type `t` (not C). `decl` is the declared type text for
// the outermost Go composite literal.
std::string literal(const Json::Value& v, VType t, L lang, const std::string& go_type = "") {
  if (t.dims == 0) {
    if (t.base == Base::LIST || t.base == Base::TREE) {
      const bool tree = t.base == Base::TREE;
      const std::string vals = v.isArray() ? node_values(v, lang, tree) : "";
      const std::string fn = tree ? "crix_h_tree" : "crix_h_list";
      switch (lang) {
        case L::PYTHON: return fn + "([" + vals + "])";
        case L::RUST:   return fn + "(vec![" + vals + "])";
        case L::GO:     return fn + "([]int{" + vals + "})";
        default:        return fn + "({" + vals + "})";
      }
    }
    return scalar(v, t.base, lang);
  }
  // a string value for a char array ("abc" as char[] / []byte)
  if (v.isString() && t.dims == 1 && t.base == Base::CHAR) {
    Json::Value arr(Json::arrayValue);
    for (char c : v.asString()) arr.append(std::string(1, c));
    return literal(arr, t, lang, go_type);
  }
  VType inner{t.base, t.dims - 1};
  std::string items;
  if (v.isArray()) {
    for (Json::ArrayIndex i = 0; i < v.size(); ++i) {
      if (i) items += ", ";
      items += literal(v[i], inner, lang, go_type.size() > 2 ? go_type.substr(2) : "");
    }
  }
  switch (lang) {
    case L::PYTHON: return "[" + items + "]";
    case L::RUST:   return "vec![" + items + "]";
    case L::GO:     return go_type + "{" + items + "}";
    default:        return "{" + items + "}";
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Preludes
// ─────────────────────────────────────────────────────────────────────────────

bool defines_type(const std::string& code_blank, const std::string& name, L lang) {
  switch (lang) {
    case L::PYTHON: return code_blank.find("class " + name) != std::string::npos;
    case L::GO:     return code_blank.find("type " + name) != std::string::npos;
    default:        return code_blank.find("struct " + name + " {") != std::string::npos ||
                           code_blank.find("struct " + name + "{") != std::string::npos ||
                           code_blank.find("struct " + name + "\n") != std::string::npos ||
                           code_blank.find("class " + name) != std::string::npos;
  }
}

const char* CPP_LIST = R"(struct ListNode {
    int val;
    ListNode *next;
    ListNode() : val(0), next(nullptr) {}
    ListNode(int x) : val(x), next(nullptr) {}
    ListNode(int x, ListNode *next) : val(x), next(next) {}
};
)";
const char* CPP_TREE = R"(struct TreeNode {
    int val;
    TreeNode *left;
    TreeNode *right;
    TreeNode() : val(0), left(nullptr), right(nullptr) {}
    TreeNode(int x) : val(x), left(nullptr), right(nullptr) {}
    TreeNode(int x, TreeNode *left, TreeNode *right) : val(x), left(left), right(right) {}
};
)";
const char* CPP_BUILDERS = R"(const long long CRIX_NULL = -1099511627776LL;
ListNode* crix_h_list(const vector<long long>& v) {
    ListNode* head = nullptr;
    for (size_t i = v.size(); i-- > 0;) head = new ListNode((int)v[i], head);
    return head;
}
TreeNode* crix_h_tree(const vector<long long>& v) {
    if (v.empty() || v[0] == CRIX_NULL) return nullptr;
    vector<TreeNode*> q{new TreeNode((int)v[0])};
    for (size_t i = 1, h = 0; i < v.size() && h < q.size(); ++h) {
        TreeNode* n = q[h];
        if (v[i] != CRIX_NULL) { n->left = new TreeNode((int)v[i]); q.push_back(n->left); }
        if (++i < v.size() && v[i] != CRIX_NULL) { n->right = new TreeNode((int)v[i]); q.push_back(n->right); }
        ++i;
    }
    return q[0];
}
)";

// LeetCode's Python has typing / collections / heapq / math / ... names in scope
// unqualified. They go into builtins, not the module: module globals show up in
// every traced step (the module frame is everyone's caller).
const char* PY_PRELUDE = R"(import json

def crix_h_env():
    import builtins, collections, heapq, math, bisect, itertools, functools, string, operator, re, typing
    for m in (typing, collections, heapq, math, bisect, itertools, functools):
        for k in getattr(m, "__all__", [n for n in dir(m) if not n.startswith("_")]):
            if not hasattr(builtins, k):
                setattr(builtins, k, getattr(m, k))
    for m in (collections, heapq, math, bisect, itertools, functools, string, operator, re):
        setattr(builtins, m.__name__, m)

crix_h_env()
)";
const char* PY_LIST = R"(class ListNode:
    def __init__(self, val=0, next=None):
        self.val = val
        self.next = next

)";
const char* PY_TREE = R"(class TreeNode:
    def __init__(self, val=0, left=None, right=None):
        self.val = val
        self.left = left
        self.right = right

)";
const char* PY_BUILDERS = R"(def crix_h_list(vals):
    head = None
    for v in reversed(vals):
        head = ListNode(v, head)
    return head

def crix_h_tree(vals):
    if not vals or vals[0] is None:
        return None
    q = [TreeNode(vals[0])]
    i, h = 1, 0
    while i < len(vals) and h < len(q):
        n = q[h]; h += 1
        if vals[i] is not None:
            n.left = TreeNode(vals[i]); q.append(n.left)
        i += 1
        if i < len(vals) and vals[i] is not None:
            n.right = TreeNode(vals[i]); q.append(n.right)
        i += 1
    return q[0]

)";

const char* RS_LIST = R"(#[derive(PartialEq, Eq, Clone, Debug)]
pub struct ListNode {
    pub val: i32,
    pub next: Option<Box<ListNode>>,
}
impl ListNode {
    #[inline]
    fn new(val: i32) -> Self { ListNode { next: None, val } }
}
)";
const char* RS_TREE = R"(#[derive(Debug, PartialEq, Eq)]
pub struct TreeNode {
    pub val: i32,
    pub left: Option<Rc<RefCell<TreeNode>>>,
    pub right: Option<Rc<RefCell<TreeNode>>>,
}
impl TreeNode {
    #[inline]
    pub fn new(val: i32) -> Self { TreeNode { val, left: None, right: None } }
}
)";
const char* RS_BUILDERS = R"(fn crix_h_list(v: Vec<i32>) -> Option<Box<ListNode>> {
    let mut head = None;
    for &x in v.iter().rev() {
        let mut n = Box::new(ListNode::new(x));
        n.next = head;
        head = Some(n);
    }
    head
}
fn crix_h_tree(v: Vec<Option<i32>>) -> Option<Rc<RefCell<TreeNode>>> {
    if v.is_empty() || v[0].is_none() { return None; }
    let root = Rc::new(RefCell::new(TreeNode::new(v[0].unwrap())));
    let mut q = std::collections::VecDeque::new();
    q.push_back(root.clone());
    let mut i = 1;
    while i < v.len() {
        let n = match q.pop_front() { Some(n) => n, None => break };
        if let Some(x) = v[i] {
            let c = Rc::new(RefCell::new(TreeNode::new(x)));
            n.borrow_mut().left = Some(c.clone());
            q.push_back(c);
        }
        i += 1;
        if i < v.len() {
            if let Some(x) = v[i] {
                let c = Rc::new(RefCell::new(TreeNode::new(x)));
                n.borrow_mut().right = Some(c.clone());
                q.push_back(c);
            }
        }
        i += 1;
    }
    Some(root)
}
)";

const char* GO_LIST = "type ListNode struct {\n\tVal  int\n\tNext *ListNode\n}\n\n";
const char* GO_TREE = "type TreeNode struct {\n\tVal   int\n\tLeft  *TreeNode\n\tRight *TreeNode\n}\n\n";
const char* GO_BUILDERS = R"(const crixNull = -1099511627776

func crix_h_list(v []int) *ListNode {
	var head *ListNode
	for i := len(v) - 1; i >= 0; i-- {
		head = &ListNode{Val: v[i], Next: head}
	}
	return head
}

func crix_h_tree(v []int) *TreeNode {
	if len(v) == 0 || v[0] == crixNull {
		return nil
	}
	q := []*TreeNode{{Val: v[0]}}
	for i, h := 1, 0; i < len(v) && h < len(q); h++ {
		n := q[h]
		if v[i] != crixNull {
			n.Left = &TreeNode{Val: v[i]}
			q = append(q, n.Left)
		}
		i++
		if i < len(v) && v[i] != crixNull {
			n.Right = &TreeNode{Val: v[i]}
			q = append(q, n.Right)
		}
		i++
	}
	return q[0]
}

)";

// Standard packages a Go answer uses (LeetCode adds imports implicitly).
std::vector<std::string> go_imports(const std::string& blank) {
  static const std::vector<std::pair<const char*, const char*>> pkgs = {
      {"sort.", "sort"}, {"math.", "math"}, {"strings.", "strings"}, {"strconv.", "strconv"},
      {"heap.", "container/heap"}, {"list.", "container/list"}, {"bits.", "math/bits"}, {"rand.", "math/rand"},
      {"slices.", "slices"}, {"maps.", "maps"}, {"unicode.", "unicode"}, {"bytes.", "bytes"},
      {"utf8.", "unicode/utf8"}, {"cmp.", "cmp"}, {"reflect.", "reflect"}, {"regexp.", "regexp"},
      {"errors.", "errors"}, {"atomic.", "sync/atomic"}};
  std::vector<std::string> out;
  for (const auto& [use, pkg] : pkgs) {
    for (size_t p = blank.find(use); p != std::string::npos; p = blank.find(use, p + 1)) {
      if (p == 0 || (!is_ident_char(blank[p - 1]) && blank[p - 1] != '.')) { out.push_back(pkg); break; }
    }
  }
  return out;
}

std::string indent(const std::string& code, const std::string& pad) {
  std::istringstream ss(code);
  std::string out, line;
  while (std::getline(ss, line)) out += (line.empty() ? "" : pad) + line + "\n";
  return out;
}

std::vector<std::string> names_of(const std::vector<Bound>& args) {
  std::vector<std::string> out;
  for (const Bound& a : args) out.push_back(a.param.name);
  return out;
}

std::string joined(const std::vector<std::string>& parts) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) out += (i ? ", " : "") + parts[i];
  return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Emitters
// ─────────────────────────────────────────────────────────────────────────────

std::string emit_cpp(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                     const std::vector<Bound>& args, std::string& error) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (C++)\n#include <bits/stdc++.h>\nusing namespace std;\n\n";
  if (!defines_type(blank, "ListNode", L::CPP)) out << CPP_LIST;
  if (!defines_type(blank, "TreeNode", L::CPP)) out << CPP_TREE;
  out << CPP_BUILDERS << "\n";
  const bool in_class = blank.find("class Solution") != std::string::npos || blank.find("struct Solution") != std::string::npos;
  if (in_class) out << spec.function_body << "\n\n";
  else out << "class Solution {\npublic:\n" << indent(spec.function_body, "    ") << "};\n\n";
  out << "int main() {\n";
  for (const auto& a : args) {
    const VType t = canonical(a.param.type, L::CPP);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type '" + a.param.type + "'"; return ""; }
    std::string decl = strip_type(a.param.type);
    out << "    " << decl << " " << a.param.name << " = " << literal(a.value, t, L::CPP) << ";\n";
  }
  out << "    Solution sol;\n    ";
  if (strip_type(f.ret) != "void") out << "auto _result = ";
  out << "sol." << f.name << "(" << joined(names_of(args)) << ");\n";
  if (strip_type(f.ret) != "void") out << "    (void)_result;\n";
  out << "    return 0;\n}\n";
  return out.str();
}

std::string emit_python(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                        const std::vector<Bound>& args, std::string& error) {
  std::ostringstream out;
  out << "# CRIX Arena Harness — auto-generated (Python)\n" << PY_PRELUDE << "\n";
  if (!defines_type(blank, "ListNode", L::PYTHON)) out << PY_LIST;
  if (!defines_type(blank, "TreeNode", L::PYTHON)) out << PY_TREE;
  out << PY_BUILDERS;
  const bool in_class = blank.find("class Solution") != std::string::npos;
  if (in_class || !f.method) out << spec.function_body << "\n\n";
  else out << "class Solution:\n" << indent(spec.function_body, "    ") << "\n";
  // The driver runs in a function: at module level its locals would be every star-imported name.
  out << "def main():\n";
  for (const auto& a : args) {
    VType t = canonical(a.param.type, L::PYTHON);
    if (t.base == Base::UNKNOWN) t = a.input && !a.input->type.empty() ? canonical_spec(a.input->type) : infer_type(a.value);
    if (t.base == Base::UNKNOWN) t = infer_type(a.value);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type for '" + a.param.name + "'"; return ""; }
    out << "    " << a.param.name << " = " << literal(a.value, t, L::PYTHON) << "\n";
  }
  out << "    _result = " << (f.method ? "Solution()." : "") << f.name << "(" << joined(names_of(args)) << ")\n";
  out << "    print(\"__CRIX_OUTPUT__:\" + json.dumps(_result, default=str))\n\n";
  out << "if __name__ == \"__main__\":\n    main()\n";
  return out.str();
}

std::string emit_rust(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                      const std::vector<Bound>& args, std::string& error) {
  std::ostringstream out;
  out << "#![allow(dead_code, unused_imports, unused_variables, unused_mut, non_snake_case)]\n"
      << "// CRIX Arena Harness — auto-generated (Rust)\n"
      << "use std::collections::*;\nuse std::rc::*;\nuse std::cell::*;\nuse std::cmp::*;\n\n";
  if (!defines_type(blank, "ListNode", L::RUST)) out << RS_LIST;
  if (!defines_type(blank, "TreeNode", L::RUST)) out << RS_TREE;
  out << RS_BUILDERS << "\n";
  const bool impl = blank.find("impl Solution") != std::string::npos;
  if (impl && !defines_type(blank, "Solution", L::RUST)) out << "struct Solution;\n\n";
  out << spec.function_body << "\n\nfn main() {\n";
  std::vector<std::string> pass;
  for (const auto& a : args) {
    std::string decl = trim(a.param.type);
    std::string ref;
    if (decl.rfind("&mut ", 0) == 0) { ref = "&mut "; decl = trim(decl.substr(5)); }
    else if (decl.rfind("&", 0) == 0) { ref = "&"; decl = trim(decl.substr(1)); }
    if (decl == "str") decl = "String";
    if (decl.size() > 2 && decl.front() == '[' && decl.back() == ']') decl = "Vec<" + decl.substr(1, decl.size() - 2) + ">";
    const VType t = canonical(decl, L::RUST);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type '" + a.param.type + "'"; return ""; }
    out << "    let mut " << a.param.name << ": " << decl << " = " << literal(a.value, t, L::RUST) << ";\n";
    pass.push_back(ref + a.param.name);
  }
  out << "    let _result = " << (impl ? "Solution::" : "") << f.name << "(" << joined(pass) << ");\n}\n";
  return out.str();
}

std::string emit_go(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                    const std::vector<Bound>& args, std::string& error) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (Go)\npackage main\n\nimport (\n\t\"encoding/json\"\n\t\"fmt\"\n";
  for (const auto& p : go_imports(blank)) out << "\t\"" << p << "\"\n";
  out << ")\n\n";
  if (!defines_type(blank, "ListNode", L::GO)) out << GO_LIST;
  if (!defines_type(blank, "TreeNode", L::GO)) out << GO_TREE;
  out << GO_BUILDERS << spec.function_body << "\n\nfunc main() {\n";
  for (const auto& a : args) {
    const VType t = canonical(a.param.type, L::GO);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type '" + a.param.type + "'"; return ""; }
    std::string lit = literal(a.value, t, L::GO, trim(a.param.type));
    if (t.dims == 0 && t.base != Base::LIST && t.base != Base::TREE && t.base != Base::STRING && t.base != Base::BOOL)
      lit = trim(a.param.type) + "(" + lit + ")";   // int64(5), byte('a'), float64(2)
    out << "\t" << a.param.name << " := " << lit << "\n";
  }
  const bool has_ret = !trim(f.ret).empty();
  out << "\t" << (has_ret ? "_result := " : "") << f.name << "(" << joined(names_of(args)) << ")\n";
  if (has_ret) out << "\t_b, _ := json.Marshal(_result)\n\tfmt.Println(\"__CRIX_OUTPUT__:\" + string(_b))\n";
  else out << "\t_ = json.Marshal\n\t_ = fmt.Println\n";
  out << "}\n";
  return out.str();
}

const char* C_BUILDERS = R"(#define CRIX_NULL (-1099511627776LL)
static struct ListNode* crix_h_list(const long long* v, int n) {
    struct ListNode* head = NULL;
    for (int i = n - 1; i >= 0; --i) {
        struct ListNode* x = malloc(sizeof *x);
        x->val = (int)v[i]; x->next = head; head = x;
    }
    return head;
}
static struct TreeNode* crix_h_tree(const long long* v, int n) {
    if (n == 0 || v[0] == CRIX_NULL) return NULL;
    struct TreeNode** q = malloc(sizeof(*q) * n);
    int len = 0;
    q[len] = calloc(1, sizeof(struct TreeNode)); q[len]->val = (int)v[0]; ++len;
    for (int i = 1, h = 0; i < n && h < len; ++h) {
        struct TreeNode* t = q[h];
        if (v[i] != CRIX_NULL) { t->left = calloc(1, sizeof *t); t->left->val = (int)v[i]; q[len++] = t->left; }
        if (++i < n && v[i] != CRIX_NULL) { t->right = calloc(1, sizeof *t); t->right->val = (int)v[i]; q[len++] = t->right; }
        ++i;
    }
    struct TreeNode* root = q[0];
    free(q);
    return root;
}

)";

// C: LeetCode's calling convention (arrays + "<name>Size", 2-D arrays +
// "<name>ColSize", "returnSize" / "returnColumnSizes" out parameters).
std::string emit_c(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                   const std::vector<Bound>& args, std::string& error) {
  std::ostringstream out, body;
  out << "// CRIX Arena Harness — auto-generated (C)\n"
      << "#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdbool.h>\n"
      << "#include <limits.h>\n#include <math.h>\n#include <ctype.h>\n\n";
  if (!defines_type(blank, "ListNode", L::C)) out << "struct ListNode {\n    int val;\n    struct ListNode *next;\n};\n";
  if (!defines_type(blank, "TreeNode", L::C))
    out << "struct TreeNode {\n    int val;\n    struct TreeNode *left;\n    struct TreeNode *right;\n};\n";
  out << C_BUILDERS;
  out << spec.function_body << "\n\nint main(void) {\n";

  auto elem_c = [](const Json::Value& e, Base b) {
    if (b == Base::CHAR) return quote(char_of(e), '\'');
    if (b == Base::STRING) return quote(e.isString() ? e.asString() : "");
    if (b == Base::BOOL) return std::string(e.asBool() ? "true" : "false");
    return number(e, b, L::C);
  };
  auto items = [&](const Json::Value& v, Base b) {
    std::string s;
    for (Json::ArrayIndex i = 0; v.isArray() && i < v.size(); ++i) s += (i ? ", " : "") + elem_c(v[i], b);
    return s;
  };
  std::set<std::string> filled;   // size / column-size parameters already defined
  std::vector<std::string> pass(args.size());
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& name = args[i].param.name;
    std::string type = strip_type(args[i].param.type);
    const int stars = static_cast<int>(std::count(type.begin(), type.end(), '*')) + count_of(type, "[]");
    std::string base = trim(type.substr(0, type.find_first_of("*[")));
    const Base b = scalar_base(base);
    const Json::Value& v = args[i].value;
    const bool bound = args[i].input != nullptr;
    pass[i] = name;
    if (!bound) {
      if (filled.count(name)) continue;
      if (stars == 1 && b == Base::INT) {   // int* returnSize
        body << "    int " << name << "_v = 0;\n";
        pass[i] = "&" + name + "_v";
      } else if (stars == 2 && b == Base::INT) {   // int** returnColumnSizes
        body << "    int* " << name << "_v = NULL;\n";
        pass[i] = "&" + name + "_v";
      } else {
        error = "no input for parameter '" + name + "' of " + f.name;
        return "";
      }
      continue;
    }
    // the size parameter that follows an array, if the input does not set it
    auto size_param = [&](size_t j, const std::string& suffix_a, const std::string& suffix_b) -> std::string {
      if (j >= args.size() || args[j].input) return "";
      const std::string& n = args[j].param.name;
      std::string ln = n;
      std::transform(ln.begin(), ln.end(), ln.begin(), ::tolower);
      if (ln.find(suffix_a) != std::string::npos || ln.find(suffix_b) != std::string::npos || ln == "n" || ln == "m")
        return n;
      return "";
    };
    auto define_size = [&] {
      const std::string size = size_param(i + 1, "size", "len");
      if (size.empty()) return;
      body << "    int " << size << " = " << v.size() << ";\n";
      filled.insert(size);
    };
    if (b == Base::LIST || b == Base::TREE) {
      const char* fn = b == Base::LIST ? "crix_h_list" : "crix_h_tree";
      auto build = [&](const Json::Value& vals) {
        const std::string vs = items(vals, Base::LONG);
        return std::string(fn) + "(" + (vs.empty() ? "NULL" : "(long long[]){" + vs + "}") +
               ", " + std::to_string(vals.isArray() ? vals.size() : 0) + ")";
      };
      auto with_null = [&](const Json::Value& vals) {   // null -> CRIX_NULL
        Json::Value c(Json::arrayValue);
        for (const auto& e : vals) c.append(e.isNull() ? Json::Value(static_cast<Json::Int64>(NULL_SENTINEL)) : e);
        return c;
      };
      if (stars == 1) {
        body << "    struct " << (b == Base::LIST ? "ListNode" : "TreeNode") << "* " << name << " = "
             << build(with_null(v)) << ";\n";
      } else {   // array of lists / trees
        body << "    struct " << (b == Base::LIST ? "ListNode" : "TreeNode") << "* " << name << "[] = {";
        for (Json::ArrayIndex k = 0; k < v.size(); ++k) body << (k ? ", " : "") << build(with_null(v[k]));
        body << (v.empty() ? "NULL" : "") << "};\n";
        define_size();
      }
    } else if (stars == 0) {
      body << "    " << type << " " << name << " = " << (b == Base::CHAR ? quote(char_of(v), '\'') : elem_c(v, b)) << ";\n";
    } else if (b == Base::CHAR && stars == 1 && v.isString()) {   // char* s
      body << "    char " << name << "[] = " << quote(v.asString()) << ";\n";
    } else if (stars == 1 || (b == Base::CHAR && stars == 2 && v.isArray() && (v.empty() || v[0].isString()))) {
      // 1-D array (char** of strings is a 1-D array of char*)
      const std::string et = b == Base::CHAR && stars == 2 ? "char*" : base;
      const Base eb = b == Base::CHAR && stars == 2 ? Base::STRING : b;
      const std::string it = items(v, eb);
      body << "    " << et << " " << name << "[" << (it.empty() ? "1" : "") << "] = {" << it << "};\n";
      define_size();
    } else if (stars == 2) {   // 2-D array + size + column sizes
      std::string rows;
      for (Json::ArrayIndex r = 0; r < v.size(); ++r) {
        Json::Value row = v[r];
        if (row.isString() && b == Base::CHAR) {   // ["10","01"] as a char grid
          Json::Value a(Json::arrayValue);
          for (char c : row.asString()) a.append(std::string(1, c));
          row = a;
        }
        rows += (r ? ", " : "") + std::string("(") + base + "[]){" + items(row, b) + "}";
      }
      body << "    " << base << "* " << name << "[" << (v.empty() ? "1" : "") << "] = {" << rows << "};\n";
      define_size();
      const std::string col = size_param(i + 2, "colsize", "col");
      if (!col.empty()) {
        body << "    int " << col << "[" << (v.empty() ? "1" : "") << "] = {";
        for (Json::ArrayIndex r = 0; r < v.size(); ++r)
          body << (r ? ", " : "") << (v[r].isString() ? v[r].asString().size() : v[r].size());
        body << "};\n";
        filled.insert(col);
      }
    } else {
      error = "unsupported parameter type '" + args[i].param.type + "'";
      return "";
    }
  }
  out << body.str();
  std::string ret = trim(f.ret);   // keeps "struct" (C needs the tag)
  for (const char* q : {"static ", "inline ", "extern "})
    if (ret.rfind(q, 0) == 0) ret = trim(ret.substr(std::strlen(q)));
  out << "    " << (ret != "void" ? ret + " _result = " : "") << f.name << "(" << joined(pass) << ");\n";
  if (ret != "void") out << "    (void)_result;\n";
  out << "    return 0;\n}\n";
  return out.str();
}

}  // namespace

std::string emit_harness(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                         const std::vector<Bound>& args, std::string& error) {
  switch (spec.language) {
    case L::CPP:    return emit_cpp(spec, blank, f, args, error);
    case L::PYTHON: return emit_python(spec, blank, f, args, error);
    case L::RUST:   return emit_rust(spec, blank, f, args, error);
    case L::GO:     return emit_go(spec, blank, f, args, error);
    default:        return emit_c(spec, blank, f, args, error);
  }
}

}  // namespace crix::harness
