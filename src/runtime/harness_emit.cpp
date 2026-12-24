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
  if (v.isUInt64() && !v.isInt64()) return std::to_string(v.asLargestUInt()) + (lang == L::C || lang == L::CPP ? "ULL" : "");
  if (v.isIntegral()) n = v.asLargestInt();
  return std::to_string(n);
}

// Throws unless `v` is a value of type `t`, declared as `decl`.
void check_fits(const Bound& a, const Json::Value& v, VType t, L lang) {
  const std::string& decl = a.param.type;
  auto refuse = [&](const std::string& wanted) {
    std::string got = Json::FastWriter().write(v);
    got.erase(std::remove(got.begin(), got.end(), '\n'), got.end());
    if (got.size() > 60) got = got.substr(0, 57) + "...";
    throw Misfit("'" + a.param.name + "' should be " + wanted + ", but the input has " + got);
  };
  if (v.isNull()) {
    if (t.dims == 0 && (t.base == Base::LIST || t.base == Base::TREE)) return;
    if (lang == L::PYTHON && (decl.empty() || decl.find("Optional") != std::string::npos || contains_word(decl, "None"))) return;
    refuse("a value");
  }
  if (t.dims > 0) {
    if (t.dims == 1 && t.base == Base::CHAR && v.isString()) return;
    if (!v.isArray()) refuse("a list");
    for (const Json::Value& e : v) check_fits(a, e, {t.base, t.dims - 1}, lang);
    return;
  }
  auto is_node_value = [&](const Json::Value& e) { return e.isInt() || (t.base == Base::TREE && e.isNull()); };
  switch (t.base) {
    case Base::LIST:
    case Base::TREE:
      if (!v.isArray() || !std::all_of(v.begin(), v.end(), is_node_value))
        refuse(t.base == Base::LIST ? "a list of whole numbers" : "a tree like [3,9,20,null,null,15,7]");
      break;
    case Base::BOOL:   if (!v.isBool() && !(v.isInt() && (v.asInt() == 0 || v.asInt() == 1))) refuse("true or false"); break;
    case Base::DOUBLE: if (!v.isNumeric() || v.isBool()) refuse("a number"); break;
    case Base::STRING: if (!v.isString()) refuse("a \"text\""); break;
    case Base::CHAR:
      if (!(v.isString() && v.asString().size() == 1) && !(v.isInt() && v.asInt() >= -128 && v.asInt() < 256)) refuse("one character");
      break;
    case Base::INT:
    case Base::LONG: {
      if (!v.isIntegral() || v.isBool()) refuse("a whole number");
      // Python's have no limit; Go's int, size_t and usize are 64 bits wide.
      const bool wide = t.base == Base::LONG || lang == L::PYTHON || lang == L::GO || contains_word(decl, "size_t") || contains_word(decl, "usize");
      const bool is_unsigned = decl.find('u') != std::string::npos && (contains_word(decl, "unsigned") || contains_word(decl, "u32") || contains_word(decl, "uint32_t"));
      if (!wide && !(is_unsigned ? v.isUInt() : v.isInt())) refuse("a number that fits in 32 bits");
      break;
    }
    case Base::UNKNOWN: break;
  }
}

constexpr long long NULL_SENTINEL = -1099511627776LL;

std::string scalar(const Json::Value& v, Base b, L lang) {
  if (v.isNull() && lang == L::PYTHON) return "None";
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
  if (v.isNull() && t.dims > 0 && lang == L::PYTHON) return "None";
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
                           code_blank.find("struct " + name + ";") != std::string::npos ||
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
    for (size_t i = v.size(); i-- > 0;) {
        ListNode* n = new ListNode((int)v[i]);
        n->next = head;
        head = n;
    }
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
    import copy, random, sys
    for m in (typing, collections, heapq, math, bisect, itertools, functools, operator):
        for k in getattr(m, "__all__", [n for n in dir(m) if not n.startswith("_")]):
            if not hasattr(builtins, k):
                setattr(builtins, k, getattr(m, k))
    for m in (collections, heapq, math, bisect, itertools, functools, string, operator, re, copy, random, sys):
        setattr(builtins, m.__name__, m)
    for m, names in ((copy, ("deepcopy",)), (random, ("randint", "randrange", "choice", "shuffle", "sample"))):
        for k in names:
            setattr(builtins, k, getattr(m, k))
    try:
        import sortedcontainers
        for k in ("SortedList", "SortedDict", "SortedSet"):
            setattr(builtins, k, getattr(sortedcontainers, k))
    except ImportError:
        pass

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
        node = ListNode(v)
        node.next = head
        head = node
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
      {"heap.", "container/heap"}, {"list.New", "container/list"}, {"bits.", "math/bits"}, {"rand.", "math/rand"},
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

// Builders only some inputs need, so that other harnesses stay as they are.
const char* cycle_builder(L lang) {
  switch (lang) {
    case L::C: return R"(static void crix_h_cycle(struct ListNode* head, int pos) {
    struct ListNode *back = head, *last = head;
    for (; pos > 0; --pos) back = back->next;
    while (last->next) last = last->next;
    last->next = back;
}
)";
    case L::CPP: return R"(void crix_h_cycle(ListNode* head, int pos) {
    ListNode *back = head, *last = head;
    for (; pos > 0; --pos) back = back->next;
    while (last->next) last = last->next;
    last->next = back;
}
)";
    case L::PYTHON: return R"(def crix_h_cycle(head, pos):
    back = last = head
    for _ in range(pos):
        back = back.next
    while last.next:
        last = last.next
    last.next = back

)";
    case L::GO: return R"(func crix_h_cycle(head *ListNode, pos int) {
	back, last := head, head
	for ; pos > 0; pos-- {
		back = back.Next
	}
	for last.Next != nil {
		last = last.Next
	}
	last.Next = back
}

)";
    case L::RUST: break;   // refused: a Box has one owner
  }
  return "";
}

const char* node_finder(L lang) {
  switch (lang) {
    case L::C: return R"(static struct TreeNode* crix_h_find(struct TreeNode* n, int val) {
    if (!n || n->val == val) return n;
    struct TreeNode* l = crix_h_find(n->left, val);
    return l ? l : crix_h_find(n->right, val);
}
)";
    case L::CPP: return R"(TreeNode* crix_h_find(TreeNode* n, int val) {
    if (!n || n->val == val) return n;
    TreeNode* l = crix_h_find(n->left, val);
    return l ? l : crix_h_find(n->right, val);
}
)";
    case L::PYTHON: return R"(def crix_h_find(n, val):
    if n is None or n.val == val:
        return n
    return crix_h_find(n.left, val) or crix_h_find(n.right, val)

)";
    case L::GO: return R"(func crix_h_find(n *TreeNode, val int) *TreeNode {
	if n == nil || n.Val == val {
		return n
	}
	if l := crix_h_find(n.Left, val); l != nil {
		return l
	}
	return crix_h_find(n.Right, val)
}

)";
    case L::RUST: return R"(fn crix_h_find(n: &Option<Rc<RefCell<TreeNode>>>, val: i32) -> Option<Rc<RefCell<TreeNode>>> {
    let node = n.as_ref()?;
    if node.borrow().val == val { return Some(node.clone()); }
    let left = crix_h_find(&node.borrow().left, val);
    if left.is_some() { left } else { crix_h_find(&node.borrow().right, val) }
}
)";
  }
  return "";
}

std::string extra_builders(const std::vector<Bound>& args, L lang) {
  std::string out;
  if (std::any_of(args.begin(), args.end(), [](const Bound& a) { return a.cycle >= 0; })) out += cycle_builder(lang);
  if (std::any_of(args.begin(), args.end(), [](const Bound& a) { return !a.node_of.empty(); })) out += node_finder(lang);
  return out;
}

// The value of a parameter in the harness's main; not for C arrays.
std::string value_of(const Bound& a, VType t, L lang, const std::string& go_type = "") {
  if (!a.node_of.empty())
    return std::string("crix_h_find(") + (lang == L::RUST ? "&" : "") + a.node_of + ", " + number(a.value, Base::INT, lang) + ")";
  check_fits(a, a.value, t, lang);
  return literal(a.value, t, lang, go_type);
}

std::string cycle_call(const Bound& a) {
  return a.cycle < 0 ? "" : "crix_h_cycle(" + a.param.name + ", " + std::to_string(a.cycle) + ")";
}

// The answer, and what the harness defines around it. An own ListNode or TreeNode
// must come before the builders that use it.
std::string with_builders(const std::string& builders, const std::string& answer, bool own_types) {
  return own_types ? answer + "\n" + builders : builders + "\n" + answer;
}

// A C or C++ answer may bring its own main().
std::string with_own_main(const std::string& body, const std::string& blank, L lang) {
  for (const FuncSig& f : find_functions(blank, lang))
    if (f.name == "main") return "#define main crix_h_own_main\n" + body + "\n#undef main\n";
  return body;
}

// An unannotated Python parameter: LeetCode's docstring tells its type, else how it is used.
std::string python_type(const std::string& name, const std::string& code) {
  const std::string mark = ":type " + name + ":";
  if (const size_t at = code.find(mark); at != std::string::npos) {
    const size_t from = at + mark.size();
    return trim(code.substr(from, code.find('\n', from) - from));
  }
  const std::string n = normalize_name(name);
  if (n.rfind("root", 0) == 0 && code.find(".left") != std::string::npos) return "TreeNode";
  if ((n.rfind("head", 0) == 0 || n == "l1" || n == "l2" || n == "list1" || n == "list2") && code.find(".next") != std::string::npos) return "ListNode";
  return "";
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
  const std::string builders = std::string(CPP_BUILDERS) + extra_builders(args, L::CPP) +
      "__attribute__((constructor)) static void crix_h_unbuffered() { setvbuf(stdout, nullptr, _IONBF, 0); }\n"
      "static const bool crix_h_cout = (cout << unitbuf, true);\n";
  const bool in_class = blank.find("class Solution") != std::string::npos || blank.find("struct Solution") != std::string::npos;
  const std::string answer = in_class ? with_own_main(spec.function_body, blank, L::CPP) + "\n\n"
                                      : "class Solution {\npublic:\n" + indent(spec.function_body, "    ") + "};\n\n";
  out << with_builders(builders, answer, defines_type(blank, "ListNode", L::CPP) || defines_type(blank, "TreeNode", L::CPP));
  out << "int main() {\n";
  for (const auto& a : args) {
    const VType t = canonical(a.param.type, L::CPP);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type '" + a.param.type + "'"; return ""; }
    std::string decl = strip_type(a.param.type);
    out << "    " << decl << " " << a.param.name << " = " << value_of(a, t, L::CPP) << ";\n";
    if (a.cycle >= 0) out << "    " << cycle_call(a) << ";\n";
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
  out << PY_BUILDERS << extra_builders(args, L::PYTHON);
  const bool in_class = blank.find("class Solution") != std::string::npos;
  if (in_class || !f.method) out << spec.function_body << "\n\n";
  else out << "class Solution:\n" << indent(spec.function_body, "    ") << "\n";
  // The driver runs in a function: at module level its locals would be every star-imported name.
  out << "def main():\n";
  for (const auto& a : args) {
    const std::string type = a.param.type.empty() ? python_type(a.param.name, spec.function_body) : a.param.type;
    if (contains_word(type, "Node")) { error = "'" + a.param.name + "' is a Node: problems with their own Node class are not supported yet"; return ""; }
    VType t = canonical(type, L::PYTHON);
    if (t.base == Base::UNKNOWN) t = a.input && !a.input->type.empty() ? canonical_spec(a.input->type) : infer_type(a.value);
    if (t.base == Base::UNKNOWN) t = infer_type(a.value);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type for '" + a.param.name + "'"; return ""; }
    out << "    " << a.param.name << " = " << value_of(a, t, L::PYTHON) << "\n";
    if (a.cycle >= 0) out << "    " << cycle_call(a) << "\n";
  }
  out << "    _result = " << (f.method || f.solution ? "Solution()." : "") << f.name << "(" << joined(names_of(args)) << ")\n";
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
  out << RS_BUILDERS << extra_builders(args, L::RUST) << "\n";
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
    out << "    let mut " << a.param.name << ": " << decl << " = " << value_of(a, t, L::RUST) << ";\n";
    pass.push_back(ref + a.param.name);
  }
  out << "    let _result = " << (impl ? "Solution::" : "") << f.name << "(" << joined(pass) << ");\n    std::hint::black_box(&_result);\n}\n";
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
  out << GO_BUILDERS << extra_builders(args, L::GO) << spec.function_body << "\n\nfunc main() {\n";
  for (const auto& a : args) {
    const VType t = canonical(a.param.type, L::GO);
    if (t.base == Base::UNKNOWN) { error = "unsupported parameter type '" + a.param.type + "'"; return ""; }
    std::string lit = value_of(a, t, L::GO, trim(a.param.type));
    if (t.dims == 0 && t.base != Base::LIST && t.base != Base::TREE && t.base != Base::STRING && t.base != Base::BOOL)
      lit = trim(a.param.type) + "(" + lit + ")";   // int64(5), byte('a'), float64(2)
    out << "\t" << a.param.name << " := " << lit << "\n";
    if (a.cycle >= 0) out << "\t" << cycle_call(a) << "\n";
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
      << "#include <limits.h>\n#include <math.h>\n#include <ctype.h>\n#include <stdint.h>\n\n";
  if (!defines_type(blank, "ListNode", L::C)) out << "struct ListNode {\n    int val;\n    struct ListNode *next;\n};\n";
  if (!defines_type(blank, "TreeNode", L::C))
    out << "struct TreeNode {\n    int val;\n    struct TreeNode *left;\n    struct TreeNode *right;\n};\n";
  out << with_builders(std::string(C_BUILDERS) + extra_builders(args, L::C) +
                           "__attribute__((constructor)) static void crix_h_unbuffered(void) { setvbuf(stdout, NULL, _IONBF, 0); }\n",
                       with_own_main(spec.function_body, blank, L::C),
                       defines_type(blank, "ListNode", L::C) || defines_type(blank, "TreeNode", L::C))
      << "\n\nint main(void) {\n";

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
    if (!args[i].node_of.empty()) {
      body << "    struct TreeNode* " << name << " = " << value_of(args[i], {b, 0}, L::C) << ";\n";
      continue;
    }
    const bool node = b == Base::LIST || b == Base::TREE;
    if (b != Base::UNKNOWN)   // "char*" is a text, "char**" a list of them or a grid
      check_fits(args[i], v, b == Base::CHAR && stars == 2 && v.isArray() && (v.empty() || v[0].isString()) ? VType{Base::STRING, 1}
                                                                                                     : VType{b, stars - (node ? 1 : 0)}, L::C);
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
        if (args[i].cycle >= 0) body << "    " << cycle_call(args[i]) << ";\n";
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
