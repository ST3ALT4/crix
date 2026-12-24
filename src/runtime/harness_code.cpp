#include "runtime/harness_code.h"

#include <cctype>
#include <cstring>
#include <set>

namespace crix::harness {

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
static size_t match_close(const std::string& s, size_t open) {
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

static std::string replace_all(std::string s, const std::string& a, const std::string& b) {
  for (size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + b.size())) s.replace(p, a.size(), b);
  return s;
}

std::string strip_type(std::string t) {
  for (const char* w : {"const ", "mut ", "std::", "struct "}) t = replace_all(t, w, "");
  t = replace_all(t, "&", "");
  return trim(t);
}

static bool contains_word(const std::string& s, const std::string& w) {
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

static const std::set<std::string> C_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "else",
                                          "do", "new", "delete", "throw", "case", "decltype", "static_assert"};

static std::vector<Param> parse_params(const std::string& inner, L lang, bool& has_self) {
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

VType canonical_spec(const std::string& t) {
  VType v;
  v.base = scalar_base(t);
  v.dims = count_of(t, "[]");
  if (t == "list") { v.base = Base::INT; v.dims = 1; }
  return v;
}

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

}  // namespace crix::harness
