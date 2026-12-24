#include "runtime/harness_generator.h"
#include "common/temp_files.h"
#include "common/value_utils.h"

#include <json/json.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <unistd.h>

const char* harness_extension(HarnessLanguage lang) {
  switch (lang) {
    case HarnessLanguage::CPP:    return ".cpp";
    case HarnessLanguage::PYTHON: return ".py";
    case HarnessLanguage::RUST:   return ".rs";
    case HarnessLanguage::GO:     return ".go";
    default:                      return ".c";
  }
}

namespace {

using L = HarnessLanguage;

// ─────────────────────────────────────────────────────────────────────────────
// Text helpers
// ─────────────────────────────────────────────────────────────────────────────

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

bool is_ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// Comments and string/char literal contents replaced by spaces (same length), so
// scanning for declarations never matches inside them.
std::string blank_comments(const std::string& s, L lang) {
  std::string out = s;
  const bool py = lang == L::PYTHON;
  size_t i = 0;
  while (i < s.size()) {
    const char c = s[i];
    if (py && c == '#') {
      while (i < s.size() && s[i] != '\n') out[i++] = ' ';
    } else if (!py && c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
      while (i < s.size() && s[i] != '\n') out[i++] = ' ';
    } else if (!py && c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
      out[i] = out[i + 1] = ' ';
      i += 2;
      while (i < s.size() && !(s[i] == '*' && i + 1 < s.size() && s[i + 1] == '/')) {
        if (s[i] != '\n') out[i] = ' ';
        ++i;
      }
      if (i < s.size()) { out[i] = ' '; if (i + 1 < s.size()) out[i + 1] = ' '; i += 2; }
    } else if (py && (c == '"' || c == '\'') && s.compare(i, 3, std::string(3, c)) == 0) {   // docstring
      const size_t close = s.find(std::string(3, c), i + 3);
      const size_t end = close == std::string::npos ? s.size() : close + 3;
      for (; i < end; ++i)
        if (s[i] != '\n') out[i] = ' ';
    } else if (c == '"' || (c == '\'' && lang != L::RUST)) {
      // Rust lifetimes ('a) make ' unreliable; its char literals hold no delimiters that matter here.
      const char q = c;
      ++i;
      while (i < s.size() && s[i] != q && s[i] != '\n') {
        if (s[i] == '\\' && i + 1 < s.size()) { out[i] = ' '; ++i; }
        out[i] = ' ';
        ++i;
      }
      ++i;
    } else {
      ++i;
    }
  }
  return out;
}

// Index just past the bracket matching s[open] ('(' / '[' / '{' / '<'), or npos.
size_t match_close(const std::string& s, size_t open) {
  int depth = 0;
  for (size_t i = open; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '(' || c == '[' || c == '{') ++depth;
    else if (c == ')' || c == ']' || c == '}') {
      if (--depth == 0) return i + 1;
    }
  }
  return std::string::npos;
}

// Splits on `sep` at nesting depth 0 ((), [], {}, and <> except in "->"), outside "strings".
std::vector<std::string> split_top(const std::string& s, char sep) {
  std::vector<std::string> out;
  int depth = 0;
  std::string cur;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '"') {
      const size_t from = i++;
      while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
      cur += s.substr(from, i + 1 - from);
      continue;
    }
    if (c == '(' || c == '[' || c == '{' || c == '<') ++depth;
    else if ((c == ')' || c == ']' || c == '}' || (c == '>' && (i == 0 || s[i - 1] != '-'))) && depth > 0) --depth;
    if (c == sep && depth == 0) {
      out.push_back(trim(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!trim(cur).empty()) out.push_back(trim(cur));
  return out;
}

std::string normalize_name(const std::string& n) {
  std::string o;
  for (char c : n)
    if (c != '_') o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return o;
}

std::string replace_all(std::string s, const std::string& a, const std::string& b) {
  for (size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + b.size())) s.replace(p, a.size(), b);
  return s;
}

std::string strip_type(std::string t) {
  for (const char* w : {"const ", "mut ", "std::", "struct "}) t = replace_all(t, w, "");
  t = replace_all(t, "&", "");
  return trim(t);
}

bool contains_word(const std::string& s, const std::string& w) {
  for (size_t p = s.find(w); p != std::string::npos; p = s.find(w, p + 1)) {
    const bool l = p == 0 || !is_ident_char(s[p - 1]);
    const bool r = p + w.size() >= s.size() || !is_ident_char(s[p + w.size()]);
    if (l && r) return true;
  }
  return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// Signatures
// ─────────────────────────────────────────────────────────────────────────────

struct Param {
  std::string name;
  std::string type;  // declared type text, as written ("" when unannotated)
};

struct FuncSig {
  std::string name;
  std::string ret;
  std::vector<Param> params;
  bool method = false;   // Python: takes self
  size_t pos = 0;
};

const std::set<std::string> C_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "else",
                                          "do", "new", "delete", "throw", "case", "decltype", "static_assert"};

std::vector<Param> parse_params(const std::string& inner, L lang, bool& has_self) {
  std::vector<Param> out;
  has_self = false;
  std::vector<std::string> pending;   // Go: names waiting for a shared type ("a, b int")
  for (std::string p : split_top(inner, ',')) {
    if (p.empty()) continue;
    if (lang == L::PYTHON) {
      if (p[0] == '*' || p == "/") continue;
      p = trim(p.substr(0, p.find('=')));
      const size_t colon = p.find(':');
      Param pr{trim(p.substr(0, colon)), colon == std::string::npos ? "" : trim(p.substr(colon + 1))};
      if (pr.name == "self" || pr.name == "cls") { has_self = true; continue; }
      out.push_back(pr);
    } else if (lang == L::RUST) {
      if (p.find("self") != std::string::npos && p.find(':') == std::string::npos) { has_self = true; continue; }
      const size_t colon = p.find(':');
      if (colon == std::string::npos) continue;
      std::string name = trim(p.substr(0, colon));
      if (name.rfind("mut ", 0) == 0) name = trim(name.substr(4));
      out.push_back({name, trim(p.substr(colon + 1))});
    } else if (lang == L::GO) {
      const size_t sp = p.find_first_of(" \t");
      if (sp == std::string::npos) { pending.push_back(p); continue; }
      const std::string name = trim(p.substr(0, sp)), type = trim(p.substr(sp));
      for (const auto& n : pending) out.push_back({n, type});
      pending.clear();
      out.push_back({name, type});
    } else {   // C / C++: type then name, maybe "name[]"
      if (p == "void") continue;
      std::string arr;
      while (!p.empty() && p.back() == ']') {
        const size_t lb = p.rfind('[');
        if (lb == std::string::npos) break;
        arr += "[]";
        p = trim(p.substr(0, lb));
      }
      size_t e = p.size();
      while (e > 0 && !is_ident_char(p[e - 1])) --e;
      size_t b = e;
      while (b > 0 && is_ident_char(p[b - 1])) --b;
      std::string name = p.substr(b, e - b), type = trim(p.substr(0, b)) + p.substr(e) + arr;
      if (type.empty()) continue;   // unnamed parameter
      out.push_back({name, trim(type)});
    }
  }
  return out;
}

std::vector<FuncSig> find_functions(const std::string& code, L lang) {
  const std::string s = blank_comments(code, lang);
  std::vector<FuncSig> out;
  auto word_at = [&](size_t i, const char* w) {
    const size_t n = std::strlen(w);
    return s.compare(i, n, w) == 0 && (i == 0 || !is_ident_char(s[i - 1])) && i + n < s.size() &&
           std::isspace(static_cast<unsigned char>(s[i + n]));
  };
  for (size_t i = 0; i < s.size(); ++i) {
    FuncSig f;
    size_t name_start = std::string::npos;
    if (lang == L::PYTHON && word_at(i, "def")) name_start = i + 3;
    else if (lang == L::GO && word_at(i, "func")) name_start = i + 4;
    else if (lang == L::RUST && word_at(i, "fn")) name_start = i + 2;
    if (name_start != std::string::npos) {
      size_t a = name_start;
      while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
      size_t b = a;
      while (b < s.size() && is_ident_char(s[b])) ++b;
      if (b == a) continue;   // Go method "func (r *T) ..." or a closure
      f.name = s.substr(a, b - a);
      size_t open = b;
      while (open < s.size() && std::isspace(static_cast<unsigned char>(s[open]))) ++open;
      if (open < s.size() && s[open] == '<') {   // Rust generics
        int d = 0;
        for (; open < s.size(); ++open) {
          if (s[open] == '<') ++d;
          else if (s[open] == '>' && --d == 0) { ++open; break; }
        }
        while (open < s.size() && std::isspace(static_cast<unsigned char>(s[open]))) ++open;
      }
      if (open >= s.size() || s[open] != '(') continue;
      const size_t close = match_close(s, open);
      if (close == std::string::npos) continue;
      bool self = false;
      f.params = parse_params(code.substr(open + 1, close - open - 2), lang, self);
      f.method = self;
      size_t body = s.find(lang == L::PYTHON ? ':' : '{', close);
      std::string ret = body == std::string::npos ? "" : trim(code.substr(close, body - close));
      if (ret.rfind("->", 0) == 0) ret = trim(ret.substr(2));
      const size_t wh = ret.find(" where");
      if (wh != std::string::npos) ret = trim(ret.substr(0, wh));
      f.ret = ret;
      f.pos = i;
      out.push_back(f);
      i = close;
    } else if ((lang == L::C || lang == L::CPP) && s[i] == '(' && i > 0) {
      size_t e = i;
      while (e > 0 && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
      size_t b = e;
      while (b > 0 && is_ident_char(s[b - 1])) --b;
      if (b == e || std::isdigit(static_cast<unsigned char>(s[b]))) continue;
      f.name = s.substr(b, e - b);
      if (C_KEYWORDS.count(f.name)) continue;
      const size_t close = match_close(s, i);
      if (close == std::string::npos) continue;
      size_t after = close;   // must open a body: ") {", ") const {", ") override {"
      while (after < s.size() && (std::isspace(static_cast<unsigned char>(s[after])) || is_ident_char(s[after]))) ++after;
      if (after >= s.size() || s[after] != '{') continue;
      // return type: back to the previous statement boundary
      size_t r = b;
      while (r > 0 && std::string(";{}\n").find(s[r - 1]) == std::string::npos) --r;
      std::string ret = trim(code.substr(r, b - r));
      const size_t colon = ret.rfind(':');   // "public: int f(" / "Foo::f("
      if (colon != std::string::npos && (colon == 0 || ret[colon - 1] != ':') &&
          (colon + 1 >= ret.size() || ret[colon + 1] != ':'))
        ret = trim(ret.substr(colon + 1));
      if (ret.empty() || ret.find('=') != std::string::npos || ret.find('(') != std::string::npos) continue;  // a call
      bool self = false;
      f.params = parse_params(code.substr(i + 1, close - i - 2), lang, self);
      f.ret = ret;
      f.pos = b;
      out.push_back(f);
      i = close - 1;
    }
  }
  return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Types
// ─────────────────────────────────────────────────────────────────────────────

enum class Base { INT, LONG, DOUBLE, BOOL, CHAR, STRING, LIST, TREE, UNKNOWN };

struct VType {
  Base base = Base::UNKNOWN;
  int dims = 0;
};

Base scalar_base(const std::string& t) {
  if (contains_word(t, "ListNode")) return Base::LIST;
  if (contains_word(t, "TreeNode")) return Base::TREE;
  for (const char* w : {"string", "String", "str"}) if (contains_word(t, w)) return Base::STRING;
  for (const char* w : {"double", "float", "f64", "f32", "float64", "float32"}) if (contains_word(t, w)) return Base::DOUBLE;
  for (const char* w : {"bool"}) if (contains_word(t, w)) return Base::BOOL;
  for (const char* w : {"char", "byte", "rune", "u8"}) if (contains_word(t, w)) return Base::CHAR;
  for (const char* w : {"long", "i64", "int64", "u64", "uint64", "int64_t"}) if (contains_word(t, w)) return Base::LONG;
  for (const char* w : {"int", "i32", "usize", "u32", "isize", "int32", "uint", "uint32", "size_t", "unsigned", "short"})
    if (contains_word(t, w)) return Base::INT;
  return Base::UNKNOWN;
}

int count_of(const std::string& s, const std::string& w) {
  int n = 0;
  for (size_t p = s.find(w); p != std::string::npos; p = s.find(w, p + 1)) ++n;
  return n;
}

// Canonical type of a declared parameter type (not C: see emit_c).
VType canonical(const std::string& declared, L lang) {
  const std::string t = strip_type(declared);
  VType v;
  v.base = scalar_base(t);
  switch (lang) {
    case L::CPP:    v.dims = count_of(t, "vector<"); break;
    case L::PYTHON: v.dims = count_of(t, "List[") + count_of(t, "list["); break;
    case L::RUST:   v.dims = count_of(t, "Vec<") + count_of(t, "[") ; break;
    case L::GO:     v.dims = count_of(t, "[]"); break;
    default: break;
  }
  if (lang == L::RUST && v.base == Base::STRING && t == "str") v.dims = 0;
  return v;
}

// Type from a TestInput.type ("int[]", "int[][]", "string", "ListNode", ...).
VType canonical_spec(const std::string& t) {
  VType v;
  v.base = scalar_base(t);
  v.dims = count_of(t, "[]");
  if (t == "list") { v.base = Base::INT; v.dims = 1; }
  return v;
}

// Type guessed from a value (unannotated Python).
VType infer_type(const Json::Value& v) {
  VType t;
  const Json::Value* x = &v;
  while (x->isArray()) {
    ++t.dims;
    if (x->empty()) { t.base = Base::INT; return t; }
    const Json::Value* next = nullptr;
    for (const auto& e : *x) if (!e.isNull()) { next = &e; break; }
    if (!next) { t.base = Base::INT; return t; }
    x = next;
  }
  t.base = x->isBool() ? Base::BOOL : x->isString() ? Base::STRING : x->isDouble() && !x->isIntegral() ? Base::DOUBLE : Base::INT;
  return t;
}

// ─────────────────────────────────────────────────────────────────────────────
// Values
// ─────────────────────────────────────────────────────────────────────────────

bool parse_value(const std::string& text, Json::Value& out) {
  Json::CharReaderBuilder b;
  b["allowSingleQuotes"] = false;
  std::unique_ptr<Json::CharReader> r(b.newCharReader());
  std::string errs;
  const std::string t = trim(text);
  return r->parse(t.data(), t.data() + t.size(), &out, &errs);
}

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

// ─────────────────────────────────────────────────────────────────────────────
// Input binding
// ─────────────────────────────────────────────────────────────────────────────

struct Bound {
  Param param;
  const TestInput* input = nullptr;
  Json::Value value;
};

// Picks the entry function: `wanted` by name (Rust snake_case matches too), else
// the function whose parameters match the most input names.
const FuncSig* pick_entry(const std::vector<FuncSig>& fns, const HarnessSpec& spec) {
  const FuncSig* best = nullptr;
  int best_score = INT_MIN;
  std::set<std::string> in_names;
  for (const auto& in : spec.inputs) in_names.insert(normalize_name(in.name));
  for (const auto& f : fns) {
    if (f.name == "main" || f.name.rfind("crix_h_", 0) == 0 || f.name == "new" || f.name == "__init__" ||
        f.name == "ListNode" || f.name == "TreeNode")
      continue;
    if (!spec.function_name.empty()) {
      if (normalize_name(f.name) == normalize_name(spec.function_name)) return &f;
      continue;
    }
    // +2 per parameter an input fills, -1 per one nothing fills (C's "<x>Size",
    // "<x>ColSize" and "return..." parameters are filled by the harness)
    int score = 0;
    size_t matched = 0, open = 0;
    for (const auto& p : f.params) {
      const std::string n = normalize_name(p.name);
      if (in_names.count(n)) { score += 2; ++matched; }
      else if (!(spec.language == L::C && (n.size() > 4 && (n.compare(n.size() - 4, 4, "size") == 0 ||
                                                              n.compare(n.size() - 5, 5, "sizes") == 0 ||
                                                              n.rfind("return", 0) == 0))))
        { score -= 1; ++open; }
    }
    // No name in common: then the inputs are taken in order, if their number fits.
    if (!matched) score = f.params.empty() ? -1 : open == spec.inputs.size() ? 0 : -100 - static_cast<int>(open);
    if (score > best_score) { best_score = score; best = &f; }
  }
  return best;
}

// Binds inputs to parameters by name, else by position when the counts match.
bool bind(const FuncSig& f, const HarnessSpec& spec, std::vector<Bound>& out, std::string& error, L lang) {
  std::vector<bool> used(spec.inputs.size(), false);
  for (const auto& p : f.params) {
    Bound b{p, nullptr, Json::Value()};
    for (size_t i = 0; i < spec.inputs.size(); ++i) {
      if (!used[i] && normalize_name(spec.inputs[i].name) == normalize_name(p.name)) {
        b.input = &spec.inputs[i];
        used[i] = true;
        break;
      }
    }
    out.push_back(b);
  }
  std::vector<size_t> free_inputs;
  for (size_t i = 0; i < spec.inputs.size(); ++i) if (!used[i]) free_inputs.push_back(i);
  size_t k = 0;
  for (auto& b : out) {
    if (b.input) continue;
    if (lang == L::C) continue;   // C size / out parameters are filled by emit_c
    if (k < free_inputs.size()) b.input = &spec.inputs[free_inputs[k++]];
  }
  for (auto& b : out) {
    if (!b.input) {
      if (lang == L::C) continue;
      error = "no input for parameter '" + b.param.name + "' of " + f.name;
      return false;
    }
    if (!parse_value(b.input->value, b.value)) {
      error = "cannot parse value of '" + b.input->name + "': " + b.input->value;
      return false;
    }
  }
  return true;
}

std::string indent(const std::string& code, const std::string& pad) {
  std::istringstream ss(code);
  std::string out, line;
  while (std::getline(ss, line)) out += (line.empty() ? "" : pad) + line + "\n";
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
  out << "sol." << f.name << "(";
  for (size_t i = 0; i < args.size(); ++i) out << (i ? ", " : "") << args[i].param.name;
  out << ");\n";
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
  out << "    _result = " << (f.method ? "Solution()." : "") << f.name << "(";
  for (size_t i = 0; i < args.size(); ++i) out << (i ? ", " : "") << args[i].param.name;
  out << ")\n";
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
  out << "    let _result = " << (impl ? "Solution::" : "") << f.name << "(";
  for (size_t i = 0; i < pass.size(); ++i) out << (i ? ", " : "") << pass[i];
  out << ");\n}\n";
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
  out << "\t" << (has_ret ? "_result := " : "") << f.name << "(";
  for (size_t i = 0; i < args.size(); ++i) out << (i ? ", " : "") << args[i].param.name;
  out << ")\n";
  if (has_ret) out << "\t_b, _ := json.Marshal(_result)\n\tfmt.Println(\"__CRIX_OUTPUT__:\" + string(_b))\n";
  else out << "\t_ = json.Marshal\n\t_ = fmt.Println\n";
  out << "}\n";
  (void)error;
  return out.str();
}

// C: LeetCode's calling convention (arrays + "<name>Size", 2-D arrays +
// "<name>ColSize", "returnSize" / "returnColumnSizes" out parameters).
std::string emit_c(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                   std::vector<Bound>& args, std::string& error) {
  std::ostringstream out, body;
  out << "// CRIX Arena Harness — auto-generated (C)\n"
      << "#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdbool.h>\n"
      << "#include <limits.h>\n#include <math.h>\n#include <ctype.h>\n\n";
  if (!defines_type(blank, "ListNode", L::C)) out << "struct ListNode {\n    int val;\n    struct ListNode *next;\n};\n";
  if (!defines_type(blank, "TreeNode", L::C))
    out << "struct TreeNode {\n    int val;\n    struct TreeNode *left;\n    struct TreeNode *right;\n};\n";
  out << R"(#define CRIX_NULL (-1099511627776LL)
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
        const std::string sz = size_param(i + 1, "size", "len");
        if (!sz.empty()) { body << "    int " << sz << " = " << v.size() << ";\n"; filled.insert(sz); }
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
      const std::string sz = size_param(i + 1, "size", "len");
      if (!sz.empty()) { body << "    int " << sz << " = " << v.size() << ";\n"; filled.insert(sz); }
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
      const std::string sz = size_param(i + 1, "size", "len");
      if (!sz.empty()) { body << "    int " << sz << " = " << v.size() << ";\n"; filled.insert(sz); }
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
  out << "    " << (ret != "void" ? ret + " _result = " : "") << f.name << "(";
  for (size_t i = 0; i < pass.size(); ++i) out << (i ? ", " : "") << pass[i];
  out << ");\n";
  if (ret != "void") out << "    (void)_result;\n";
  out << "    return 0;\n}\n";
  return out.str();
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Entry points
// ─────────────────────────────────────────────────────────────────────────────

std::map<std::string, std::string> function_return_types(const std::string& code, HarnessLanguage lang) {
  std::map<std::string, std::string> out;
  for (const FuncSig& f : find_functions(code, lang)) out[f.name] = strip_type(f.ret);
  return out;
}

std::string build_harness_source(const HarnessSpec& spec, std::string& function_name, std::string& error) {
  if (spec.function_body.empty()) {
    error = "function_body is empty";
    return "";
  }
  const std::string blank = blank_comments(spec.function_body, spec.language);
  const std::vector<FuncSig> fns = find_functions(spec.function_body, spec.language);
  const FuncSig* f = pick_entry(fns, spec);
  if (!f) {
    error = spec.function_name.empty() ? "no function found in the code" : "function '" + spec.function_name + "' not found";
    return "";
  }
  function_name = f->name;
  std::vector<Bound> args;
  try {   // jsoncpp throws when a value is not what the type asks for
    if (!bind(*f, spec, args, error, spec.language)) return "";
    switch (spec.language) {
      case L::CPP:    return emit_cpp(spec, blank, *f, args, error);
      case L::PYTHON: return emit_python(spec, blank, *f, args, error);
      case L::RUST:   return emit_rust(spec, blank, *f, args, error);
      case L::GO:     return emit_go(spec, blank, *f, args, error);
      default:        return emit_c(spec, blank, *f, args, error);
    }
  } catch (const Json::Exception&) {
    error = "an input value does not fit the type of its parameter in " + f->name;
    return "";
  }
}

GeneratedHarness generate_harness(const HarnessSpec& spec, const std::string& out_path) {
  GeneratedHarness result;
  const std::string source = build_harness_source(spec, result.function_name, result.error);
  if (source.empty()) return result;

  std::string path = out_path;
  if (path.empty()) {
    path = crix::make_temp_file("crix_arena_", harness_extension(spec.language));
    if (path.empty()) {
      result.error = "cannot create a file in /tmp";
      return result;
    }
  }
  std::ofstream f(path);
  if (!f) {
    result.error = "Could not open " + path + " for writing";
    return result;
  }
  f << source;
  result.success = true;
  result.source_path = path;
  return result;
}

std::vector<TestInput> parse_example_inputs(const std::string& pasted) {
  // LeetCode's "Input: " label, and one input per line, are accepted too.
  std::string text = trim(pasted);
  if (text.compare(0, 6, "Input:") == 0 || text.compare(0, 6, "input:") == 0) text = trim(text.substr(6));
  int depth = 0;
  bool quoted = false;
  for (size_t i = 0; i < text.size(); ++i) {
    char& c = text[i];
    if (quoted && c == '\\') ++i;
    else if (c == '"') quoted = !quoted;
    else if (quoted) continue;
    else if (c == '[' || c == '{') ++depth;
    else if (c == ']' || c == '}') --depth;
    else if (c == '\n') c = depth > 0 ? ' ' : ',';   // a value may go over several lines
  }
  std::vector<TestInput> out;
  for (const std::string& part : split_top(text, ',')) {
    if (part.empty()) continue;   // "a = 1,\nb = 2"
    const size_t eq = part.find('=');
    if (eq == std::string::npos) {
      if (!out.empty()) out.back().value += ", " + part;   // a comma inside an unbracketed value
      continue;
    }
    const std::string name = trim(part.substr(0, eq));
    bool ident = !name.empty();
    for (char c : name) ident = ident && is_ident_char(c);
    if (!ident) {
      if (!out.empty()) out.back().value += ", " + part;
      continue;
    }
    out.push_back({name, "", trim(part.substr(eq + 1))});
  }
  return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Answer files
// ─────────────────────────────────────────────────────────────────────────────
bool harness_language_from_name(const std::string& name, HarnessLanguage& out) {
  std::string l = name;
  std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (l == "c") out = HarnessLanguage::C;
  else if (l == "cpp" || l == "c++") out = HarnessLanguage::CPP;
  else if (l == "python" || l == "py") out = HarnessLanguage::PYTHON;
  else if (l == "rust" || l == "rs") out = HarnessLanguage::RUST;
  else if (l == "go") out = HarnessLanguage::GO;
  else return false;
  return true;
}

bool load_harness_spec(const std::string& path, HarnessSpec& spec, std::string& error) {
  std::ifstream f(path);
  if (!f.is_open()) {
    error = "could not open " + path;
    return false;
  }
  Json::CharReaderBuilder builder;
  Json::Value root;
  std::string errs;
  if (!Json::parseFromStream(builder, f, &root, &errs) || !root.isObject()) {
    error = "JSON parse error: " + errs;
    return false;
  }
  if (root["language"].isString() && !harness_language_from_name(root["language"].asString(), spec.language)) {
    error = "unknown language " + root["language"].asString();
    return false;
  }
  if (root["function_name"].isString()) spec.function_name = root["function_name"].asString();
  if (root["code"].isString()) spec.function_body = root["code"].asString();
  if (root["example"].isString()) spec.inputs = parse_example_inputs(root["example"].asString());
  if (root["inputs"].isArray()) {
    spec.inputs.clear();
    for (const auto& item : root["inputs"]) {
      spec.inputs.push_back({item["name"].asString(), item["type"].asString(), item["value"].asString()});
    }
  }
  return true;
}

std::string example_in_comment(const std::string& code) {
  std::istringstream lines(code);
  std::string line;
  while (std::getline(lines, line)) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos) continue;
    if (line.compare(i, 2, "//") == 0) i += 2;
    else if (line[i] == '#') i += 1;
    else continue;
    i = line.find_first_not_of(" \t", i);
    if (i != std::string::npos && (line.compare(i, 6, "input:") == 0 || line.compare(i, 6, "Input:") == 0))
      return trim(line.substr(i + 6));
  }
  return "";
}

bool load_answer(const std::string& path, HarnessSpec& spec, std::string& error) {
  const size_t dot = path.rfind('.');
  const std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
  if (ext == "json") {
    if (!load_harness_spec(path, spec, error)) return false;
  } else {
    const bool cpp = ext == "cc" || ext == "cxx";
    if (!harness_language_from_name(cpp ? "cpp" : ext, spec.language)) {
      error = path + ": not an answer CRIX can run (.c, .cpp, .py, .rs, .go or a testcase .json)";
      return false;
    }
    if (!crix::read_text_file(path, spec.function_body)) {
      error = "could not open " + path;
      return false;
    }
    const std::string example = example_in_comment(spec.function_body);
    if (!example.empty()) spec.inputs = parse_example_inputs(example);
  }
  if (spec.function_body.find_first_not_of(" \t\r\n") == std::string::npos) {
    error = path + ": no code";
    return false;
  }
  return true;
}
