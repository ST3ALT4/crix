#include "static/fact_extractor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace facts {

namespace {

using crix::SourceLanguage;

// ── Lexer ────────────────────────────────────────────────────────────────────

struct Tok {
  enum Kind { ID, NUM, STR, OP, NL } kind;
  std::string s;
  int line;
};

bool id_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool id_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

std::vector<Tok> lex(const std::string &src, SourceLanguage lang) {
  static const char *ops[] = {"<<=", ">>=", "**=", "//=", "...", "->", "::", "==", "!=", "<=", ">=", "&&", "||",
                              "+=",  "-=",  "*=",  "/=",  "%=",  "&=", "|=", "^=", "++", "--", ":=", "<<", ">>"};
  const bool py = lang == SourceLanguage::PYTHON;
  std::vector<Tok> out;
  int line = 1;
  size_t i = 0;
  const size_t n = src.size();
  bool line_start = true;
  while (i < n) {
    const char c = src[i];
    if (c == '\n') {
      out.push_back({Tok::NL, "", line});
      ++line;
      ++i;
      line_start = true;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }
    // comments, preprocessor lines, attributes
    if ((py && c == '#') || (!py && c == '#' && line_start) || (!py && c == '/' && i + 1 < n && src[i + 1] == '/')) {
      while (i < n && src[i] != '\n') ++i;
      continue;
    }
    line_start = false;
    if (!py && c == '/' && i + 1 < n && src[i + 1] == '*') {
      i += 2;
      while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
        if (src[i] == '\n') ++line;
        ++i;
      }
      i += 2;
      continue;
    }
    // strings
    if (c == '"' || c == '`' || (c == '\'' && (py || lang != SourceLanguage::RUST || (i + 2 < n && (src[i + 2] == '\'' || src[i + 1] == '\\'))))) {
      const int l0 = line;
      if (py && i + 2 < n && src[i + 1] == c && src[i + 2] == c) {  // triple quoted
        i += 3;
        while (i + 2 < n && !(src[i] == c && src[i + 1] == c && src[i + 2] == c)) {
          if (src[i] == '\n') ++line;
          ++i;
        }
        i += 3;
      } else {
        ++i;
        while (i < n && src[i] != c) {
          if (src[i] == '\\' && c != '`') ++i;
          else if (src[i] == '\n') {
            if (c != '`') break;  // unterminated: resume at the newline
            ++line;
          }
          ++i;
        }
        if (i < n && src[i] == c) ++i;
      }
      out.push_back({Tok::STR, "", l0});
      continue;
    }
    if (c == '\'') {  // Rust lifetime / label
      ++i;
      continue;
    }
    if (id_start(c)) {
      size_t j = i;
      while (j < n && id_char(src[j])) ++j;
      out.push_back({Tok::ID, src.substr(i, j - i), line});
      i = j;
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c))) {
      size_t j = i;
      while (j < n && (id_char(src[j]) || (src[j] == '.' && j + 1 < n && std::isdigit(static_cast<unsigned char>(src[j + 1]))))) ++j;
      out.push_back({Tok::NUM, src.substr(i, j - i), line});
      i = j;
      continue;
    }
    bool matched = false;
    for (const char *op : ops) {
      const size_t len = std::char_traits<char>::length(op);
      if (src.compare(i, len, op) == 0) {
        out.push_back({Tok::OP, op, line});
        i += len;
        matched = true;
        break;
      }
    }
    if (!matched) {
      out.push_back({Tok::OP, std::string(1, c), line});
      ++i;
    }
  }
  return out;
}

// ── Statements ───────────────────────────────────────────────────────────────

using Stmt = std::vector<Tok>;

bool is_open(const std::string &s, bool py) { return s == "(" || s == "[" || (py && s == "{"); }
bool is_close(const std::string &s, bool py) { return s == ")" || s == "]" || (py && s == "}"); }

// Splits tokens into statements at depth-0 ';', newlines and (outside Python)
// braces. A Python ':' that ends a line ends a block header.
std::vector<Stmt> split_statements(const std::vector<Tok> &toks, bool py) {
  std::vector<Stmt> out;
  Stmt cur;
  int depth = 0;
  auto flush = [&] {
    if (!cur.empty()) out.push_back(cur);
    cur.clear();
  };
  for (size_t i = 0; i < toks.size(); ++i) {
    const Tok &t = toks[i];
    if (t.kind == Tok::OP && is_open(t.s, py)) ++depth;
    if (t.kind == Tok::OP && is_close(t.s, py)) depth = std::max(0, depth - 1);
    if (depth == 0) {
      if (t.kind == Tok::NL || (t.kind == Tok::OP && (t.s == ";" || (!py && (t.s == "{" || t.s == "}"))))) {
        flush();
        if (t.kind == Tok::OP && t.s == "{") out.push_back({t});  // keep '{' as a marker for for-headers
        continue;
      }
      if (py && t.kind == Tok::OP && t.s == ":" && (i + 1 == toks.size() || toks[i + 1].kind == Tok::NL)) {
        flush();
        continue;
      }
    }
    if (t.kind != Tok::NL) cur.push_back(t);
  }
  flush();
  return out;
}

bool is_assign_op(const std::string &s) {
  static const std::unordered_set<std::string> a = {"=",  ":=", "+=", "-=", "*=", "/=",  "%=",  "&=",
                                                    "|=", "^=", "<<=", ">>=", "**=", "//="};
  return a.count(s) > 0;
}
bool is_cmp(const std::string &s) {
  return s == "<" || s == ">" || s == "<=" || s == ">=" || s == "==" || s == "!=";
}
bool is_arith(const std::string &s) {
  return s == "+" || s == "-" || s == "*" || s == "/" || s == "%" || s == "|" || s == "&" || s == "^" || s == "<<" ||
         s == ">>";
}
bool is_member_op(const std::string &s) { return s == "." || s == "->" || s == "::"; }

size_t match_close(const Stmt &s, size_t open) {
  int d = 0;
  for (size_t i = open; i < s.size(); ++i) {
    if (s[i].kind != Tok::OP) continue;
    if (s[i].s == "(" || s[i].s == "[" || s[i].s == "{") ++d;
    if (s[i].s == ")" || s[i].s == "]" || s[i].s == "}") {
      if (--d == 0) return i;
    }
  }
  return s.size();
}

std::string lower(std::string s) {
  for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// ── Extraction ───────────────────────────────────────────────────────────────

struct FnRange {
  std::string name;
  int lo, hi;
};

class Extractor {
 public:
  Extractor(ProgramFacts &pf, bool py) : pf_(pf), py_(py) {}

  std::string fn;
  const std::unordered_set<std::string> *known = nullptr;
  const std::unordered_set<std::string> *fn_names = nullptr;
  bool header_fn = false;  // statement is the current function's signature

  void statement(const Stmt &s, bool loop_header) {
    if (s.empty()) return;
    // C-like for (init; cond; step)
    if (s[0].kind == Tok::ID && s[0].s == "for" && s.size() > 1 && s[1].s == "(") {
      const size_t close = match_close(s, 1);
      Stmt inner(s.begin() + 2, s.begin() + static_cast<long>(std::min(close, s.size())));
      range_for(inner);
      Stmt part;
      for (const Tok &t : inner) {
        if (t.kind == Tok::OP && t.s == ";") {
          statement(part, true);
          part.clear();
        } else {
          part.push_back(t);
        }
      }
      statement(part, true);
      if (close + 1 < s.size()) statement(Stmt(s.begin() + static_cast<long>(close) + 1, s.end()), false);  // one-line body
      return;
    }
    const bool header = loop_header || (s[0].kind == Tok::ID && (s[0].s == "for" || s[0].s == "while"));
    if (header) {
      for (size_t i = 0; i < s.size(); ++i)
        if (var_at(s, i)) flag(s[i].s, LOOP_HEADER);
      if (s[0].s == "for") range_for(Stmt(s.begin() + 1, s.end()));
    }
    if (header_fn) {
      for (size_t i = 0; i < s.size(); ++i)
        if (var_at(s, i)) flag(s[i].s, PARAM);
      return;
    }
    assignment(s);
    scan(s);
  }

 private:
  ProgramFacts &pf_;
  bool py_;

  bool var_at(const Stmt &s, size_t i) const {
    if (i >= s.size() || s[i].kind != Tok::ID || !known->count(s[i].s)) return false;
    if (i > 0 && s[i - 1].kind == Tok::OP && is_member_op(s[i - 1].s)) return false;  // field / method name
    return true;
  }
  void flag(const std::string &v, uint32_t f) { pf_.vars[{fn, v}].flags |= f; }
  void rel(int r, const std::string &a, const std::string &b) {
    if (a != b) pf_.rels.emplace_back(r, fn, a, b);
  }
  std::vector<std::string> vars_in(const Stmt &s, size_t lo, size_t hi) const {
    std::vector<std::string> v;
    for (size_t i = lo; i < hi && i < s.size(); ++i)
      if (var_at(s, i)) v.push_back(s[i].s);
    return v;
  }

  // for X in Y / for _, X := range Y / for (auto &X : Y)
  void range_for(const Stmt &s) {
    size_t sep = s.size();
    int depth = 0;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i].kind == Tok::OP && (s[i].s == "(" || s[i].s == "[")) ++depth;
      if (s[i].kind == Tok::OP && (s[i].s == ")" || s[i].s == "]")) --depth;
      if (depth == 0 && ((s[i].kind == Tok::ID && (s[i].s == "in" || s[i].s == "range")) ||
                         (s[i].kind == Tok::OP && s[i].s == ":"))) {
        sep = i;
        break;
      }
    }
    if (sep == s.size()) return;
    if (py_ && sep + 1 < s.size() && s[sep + 1].s == "range") return;  // counting loop
    for (size_t i = sep + 1; i + 1 < s.size(); ++i)
      if (s[i].s == "." && s[i + 1].s == ".") return;  // Rust 0..n
    const auto xs = vars_in(s, 0, sep);
    const auto ys = vars_in(s, sep + 1, s.size());
    if (ys.empty()) return;
    flag(ys[0], ITERATED);
    for (const auto &x : xs) rel(ITERATES, x, ys[0]);
  }

  // target of one comma-separated LHS part; kind: 0 plain, 1 element write, 2 field write
  std::pair<std::string, int> lhs_target(const Stmt &part) const {
    size_t end = part.size();
    for (size_t i = 0; i < part.size(); ++i)
      if (part[i].kind == Tok::OP && part[i].s == ":") end = std::min(end, i);  // annotations
    for (size_t i = 0; i < end; ++i) {
      if (!var_at(part, i)) continue;
      if (i + 1 < end && part[i + 1].kind == Tok::OP) {
        if (part[i + 1].s == "[") return {part[i].s, 1};
        if (part[i + 1].s == "." || part[i + 1].s == "->") return {part[i].s, 2};
      }
    }
    std::string last;
    for (size_t i = 0; i < end; ++i)
      if (var_at(part, i)) last = part[i].s;
    return {last, 0};
  }

  static std::vector<Stmt> split_commas(const Stmt &s) {
    std::vector<Stmt> parts(1);
    int depth = 0;
    for (const Tok &t : s) {
      if (t.kind == Tok::OP && (t.s == "(" || t.s == "[" || t.s == "{" || t.s == "<")) ++depth;
      if (t.kind == Tok::OP && (t.s == ")" || t.s == "]" || t.s == "}" || t.s == ">")) --depth;
      if (depth <= 0 && t.kind == Tok::OP && t.s == ",") {
        parts.emplace_back();
        continue;
      }
      parts.back().push_back(t);
    }
    return parts;
  }

  // y.f / y->f / y.borrow().left (a field access, not just method calls)
  bool field_chain(const Stmt &s, size_t i) const {
    size_t j = i + 1;
    while (j + 1 < s.size() && s[j].kind == Tok::OP && (s[j].s == "." || s[j].s == "->" || s[j].s == "?")) {
      if (s[j].s == "?") {
        ++j;
        continue;
      }
      if (s[j + 1].kind != Tok::ID) return false;
      if (j + 2 < s.size() && s[j + 2].s == "(") {
        j = match_close(s, j + 2) + 1;
        continue;
      }
      return true;
    }
    return false;
  }

  static bool allocates(const Stmt &rhs) {
    static const std::unordered_set<std::string> kw = {"new", "malloc", "calloc", "Box", "Rc"};
    static const std::unordered_set<std::string> not_types = {"Some", "None", "Ok", "Err", "Option", "Result",
                                                              "String", "Vec", "HashMap", "HashSet", "VecDeque",
                                                              "BinaryHeap", "BTreeMap", "BTreeSet", "True", "False"};
    for (size_t i = 0; i < rhs.size(); ++i) {
      if (rhs[i].kind != Tok::ID) continue;
      if (kw.count(rhs[i].s)) return true;
      const std::string &w = rhs[i].s;
      const bool cap = std::isupper(static_cast<unsigned char>(w[0])) &&
                       std::any_of(w.begin(), w.end(), [](char c) { return std::islower(static_cast<unsigned char>(c)); });
      if (cap && !not_types.count(w) && i + 1 < rhs.size() && (rhs[i + 1].s == "(" || rhs[i + 1].s == "{")) return true;
    }
    return false;
  }

  void assignment(const Stmt &s) {
    size_t k = s.size();
    int depth = 0;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i].kind != Tok::OP) continue;
      if (s[i].s == "(" || s[i].s == "[" || s[i].s == "{") ++depth;
      if (s[i].s == ")" || s[i].s == "]" || s[i].s == "}") --depth;
      if (depth == 0 && is_assign_op(s[i].s)) {
        k = i;
        break;
      }
    }
    if (k == s.size() || k == 0) return;
    const std::string op = s[k].s;
    const Stmt lhs(s.begin(), s.begin() + static_cast<long>(k));
    const Stmt rhs(s.begin() + static_cast<long>(k) + 1, s.end());
    const auto lparts = split_commas(lhs);
    const auto rparts = split_commas(rhs);
    const bool positional = lparts.size() > 1 && lparts.size() == rparts.size();
    for (size_t p = 0; p < lparts.size(); ++p) {
      const auto [t, kind] = lhs_target(lparts[p]);
      if (t.empty()) continue;
      if (kind == 1) {
        flag(t, ELEM_WRITTEN);
        continue;
      }
      if (kind == 2) {
        flag(t, FIELD_WRITTEN);
        continue;
      }
      pf_.vars[{fn, t}].writes++;
      const Stmt &r = positional ? rparts[p] : rhs;
      if (op != "=" && op != ":=") {
        flag(t, r.size() == 1 && r[0].kind == Tok::NUM && r[0].s == "1" && (op == "+=" || op == "-=") ? INCREMENTED
                                                                                                     : ACCUMULATED);
        continue;
      }
      // x = x + 1 / x = x op y / x = max(x, y)
      bool self_ref = false, arith = false, minmax = false;
      for (size_t i = 0; i < r.size(); ++i) {
        if (var_at(r, i) && r[i].s == t && !field_chain(r, i)) self_ref = true;
        if (r[i].kind == Tok::OP && is_arith(r[i].s)) arith = true;
        if (r[i].kind == Tok::ID && (r[i].s == "max" || r[i].s == "min" || r[i].s == "fmax" || r[i].s == "fmin"))
          minmax = true;
      }
      if (self_ref && r.size() == 3 && r[0].s == t && (r[1].s == "+" || r[1].s == "-") && r[2].s == "1")
        flag(t, INCREMENTED);
      else if (self_ref && (arith || minmax))
        flag(t, ACCUMULATED);
      // q = q[1:] (pop front) / st = st[:len(st)-1] (pop back)
      if (r.size() >= 4 && r[0].s == t && r[1].s == "[") {
        if (r[2].kind == Tok::NUM && r[3].s == ":") flag(t, POPPED_FRONT);
        if (r[2].s == ":") flag(t, POPPED_BACK);
      }
      if (allocates(r)) flag(t, ALLOCATES);
      for (size_t i = 0; i < r.size(); ++i) {
        if (!var_at(r, i) || r[i].s == t) continue;
        if (field_chain(r, i)) {
          flag(t, FIELD_STEP);
          rel(FIELD_STEP_OF, t, r[i].s);
        } else {
          rel(ASSIGNED_FROM, t, r[i].s);
        }
      }
      for (size_t i = 0; i < r.size(); ++i)  // cur = cur->next
        if (var_at(r, i) && r[i].s == t && field_chain(r, i)) flag(t, FIELD_STEP);
    }
  }

  void scan(const Stmt &s) {
    static const std::unordered_set<std::string> push = {"push", "push_back", "append", "add", "offer",
                                                         "appendleft", "push_front", "Push", "PushBack", "enqueue"};
    static const std::unordered_set<std::string> popb = {"pop", "pop_back", "removeLast", "Pop"};
    static const std::unordered_set<std::string> popf = {"popleft", "pop_front", "poll", "removeFirst", "dequeue",
                                                         "shift", "Remove"};
    static const std::unordered_set<std::string> index_methods = {"swap", "get", "get_mut", "at", "remove",
                                                                  "swap_remove", "split_at", "insert", "Swap"};
    const bool is_return = s[0].kind == Tok::ID && s[0].s == "return";
    for (size_t i = 0; i < s.size(); ++i) {
      const Tok &t = s[i];
      if (is_return && var_at(s, i)) flag(t.s, RETURNED);
      // x++ / ++x
      if (t.kind == Tok::OP && (t.s == "++" || t.s == "--")) {
        for (size_t j : {i - 1, i + 1}) {
          if (j < s.size() && var_at(s, j)) {
            flag(s[j].s, INCREMENTED);
            pf_.vars[{fn, s[j].s}].writes++;
          }
        }
      }
      // subscripts, including chained a[i][j]
      if (var_at(s, i) && i + 1 < s.size() && s[i + 1].s == "[") {
        flag(t.s, SUBSCRIPTED);
        size_t open = i + 1;
        while (open < s.size() && s[open].s == "[") {
          const size_t close = match_close(s, open);
          for (const auto &v : vars_in(s, open + 1, close)) {
            flag(v, SUBSCRIPT);
            rel(INDEXES, v, t.s);
          }
          open = close + 1;
        }
      }
      // comparisons
      if (t.kind == Tok::OP && is_cmp(t.s)) comparison(s, i);
      // calls
      if (t.kind == Tok::ID && i + 1 < s.size()) {
        size_t open = i + 1;
        if (s[open].s == "!" && open + 1 < s.size()) ++open;  // println!(
        if (s[open].s != "(") continue;
        const size_t close = match_close(s, open);
        const auto args = vars_in(s, open + 1, close);
        const std::string lw = lower(t.s);
        if (lw.find("print") != std::string::npos || t.s == "puts" || t.s == "write")
          for (const auto &v : args) flag(v, PRINTED);
        if (fn_names->count(t.s))
          for (const auto &v : args) flag(v, ARG_TO_FN);
        for (const auto &a : args)
          for (const auto &b : args) rel(CO_ARG, a, b);
        if (t.s == "append" && !args.empty() && (i == 0 || !is_member_op(s[i - 1].s))) flag(args[0], PUSHED);
        if (lw.find("heap") != std::string::npos && !args.empty()) flag(args[0], HEAP_OP);
        if (i >= 2 && is_member_op(s[i - 1].s) && var_at(s, i - 2)) {
          const std::string &obj = s[i - 2].s;
          if (push.count(t.s)) flag(obj, PUSHED);
          if (popb.count(t.s)) flag(obj, close == open + 2 && s[open + 1].s == "0" ? POPPED_FRONT : POPPED_BACK);
          if (popf.count(t.s)) flag(obj, POPPED_FRONT);
          if (index_methods.count(t.s))  // a.swap(i, j), v.get(i), v.at(i)
            for (const auto &v : args) {
              flag(v, SUBSCRIPT);
              rel(INDEXES, v, obj);
            }
          for (const auto &v : args) rel(CO_ARG, v, obj);
        }
      }
      // output streams: cout << x
      if (t.kind == Tok::ID && (t.s == "cout" || t.s == "cerr"))
        for (const auto &v : vars_in(s, i + 1, s.size())) flag(v, PRINTED);
    }
  }

  void comparison(const Stmt &s, size_t k) {
    static const std::unordered_set<std::string> stop = {",", "&&", "||", "!", "and", "or", "not", "if", "while",
                                                         "return", "=", ":=", "?", ";", ":", "{", "elif", "assert"};
    auto operand = [&](int dir) {
      std::vector<std::string> out;
      int depth = 0, bracket = 0;
      for (long i = static_cast<long>(k) + dir; i >= 0 && i < static_cast<long>(s.size()); i += dir) {
        const Tok &t = s[static_cast<size_t>(i)];
        if (t.kind == Tok::OP) {
          const bool opens = dir < 0 ? (t.s == ")" || t.s == "]") : (t.s == "(" || t.s == "[");
          const bool closes = dir < 0 ? (t.s == "(" || t.s == "[") : (t.s == ")" || t.s == "]");
          if (opens) {
            ++depth;
            if (t.s == "[" || t.s == "]") ++bracket;
          } else if (closes) {
            if (depth == 0) break;
            --depth;
            if (t.s == "[" || t.s == "]") --bracket;
          } else if (depth == 0 && (stop.count(t.s) || is_cmp(t.s))) {
            break;
          }
        } else if (t.kind == Tok::ID && depth == 0 && stop.count(t.s)) {
          break;
        }
        if (bracket == 0 && var_at(s, static_cast<size_t>(i))) out.push_back(t.s);
      }
      return out;
    };
    const auto l = operand(-1), r = operand(1);
    for (const auto &v : l) flag(v, COMPARED);
    for (const auto &v : r) flag(v, COMPARED);
    for (const auto &a : l)
      for (const auto &b : r) {
        rel(COMPARED_WITH, a, b);
        rel(COMPARED_WITH, b, a);
      }
  }
};

std::string strip_shadow(const std::string &name) {
  const size_t at = name.find(" @ ");
  return at == std::string::npos ? name : name.substr(0, at);
}

std::string file_base(const std::string &p) {
  const size_t s = p.find_last_of('/');
  return s == std::string::npos ? p : p.substr(s + 1);
}

// numeric value of a scalar, or NaN
double numeric(const std::string &v) {
  if (v.empty() || v.rfind("0x", 0) == 0) return std::nan("");
  char *end = nullptr;
  const double d = std::strtod(v.c_str(), &end);
  return end && *end == '\0' ? d : std::nan("");
}

// first hex address in a value (pointers, Python object reprs), or ""
std::string address(const std::string &v) {
  const size_t p = v.find("0x");
  if (p == std::string::npos) return "";
  size_t e = p + 2;
  while (e < v.size() && std::isxdigit(static_cast<unsigned char>(v[e]))) ++e;
  const std::string a = v.substr(p, e - p);
  return (a.size() <= 2 || a.find_first_not_of("0x") == std::string::npos) ? "" : a;
}

}  // namespace

std::string base_function_name(const std::string &fn) {
  std::string s = fn.substr(0, fn.find('('));
  const size_t a = s.rfind("::");
  if (a != std::string::npos) s = s.substr(a + 2);
  const size_t d = s.rfind('.');
  if (d != std::string::npos) s = s.substr(d + 1);
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

ProgramFacts extract_static(const std::string &source_text, crix::SourceLanguage lang, const ExecutionTrace &trace) {
  ProgramFacts pf;
  const bool py = lang == SourceLanguage::PYTHON;
  const std::string src_base = file_base(trace.source_file);

  // functions: observed line ranges and variable names
  std::unordered_map<std::string, std::pair<int, int>> range;
  std::unordered_map<std::string, std::unordered_set<std::string>> known;
  std::unordered_set<std::string> fn_names;
  for (const StepRecord &st : trace.steps) {
    const std::string f = base_function_name(st.function_name);
    fn_names.insert(f);
    for (const auto &v : st.variables) known[f].insert(strip_shadow(v.first));
    if (!st.file.empty() && !src_base.empty() && file_base(st.file) != src_base) continue;
    auto it = range.find(f);
    if (it == range.end()) range[f] = {st.line, st.line};
    else {
      it->second.first = std::min(it->second.first, st.line);
      it->second.second = std::max(it->second.second, st.line);
    }
  }

  const std::vector<Tok> toks = lex(source_text, lang);
  // extend each function back to its signature line: the closest earlier
  // line with `name (`
  std::vector<FnRange> fns;
  std::unordered_map<std::string, int> sig_line;
  for (auto &[f, r] : range) {
    int sig = -1;
    for (size_t i = 0; i + 1 < toks.size(); ++i) {
      const Tok &t = toks[i];
      if (t.line > r.first) break;
      if (t.kind != Tok::ID || t.s != f || toks[i + 1].s != "(" || t.line < r.first - 60 || i == 0) continue;
      // a definition, not a call: `def f(`, `int *f(`, `func (r T) f(`, `Solution::f(`
      static const std::unordered_set<std::string> not_def = {"return", "await", "go", "defer", "not", "and",
                                                              "or", "in", "else", "if", "while"};
      const Tok &p = toks[i - 1];
      if ((p.kind == Tok::ID && !not_def.count(p.s)) ||
          (p.kind == Tok::OP && (p.s == "*" || p.s == "&" || p.s == ")" || p.s == ">" || p.s == "::")))
        sig = t.line;
    }
    if (sig > 0) {
      r.first = sig;
      sig_line[f] = sig;
    }
    if (std::getenv("CRIX_FACTS_DEBUG")) fprintf(stderr, "fn %s [%d,%d] sig %d\n", f.c_str(), r.first, r.second, sig);
    fns.push_back({f, r.first, r.second});
  }
  auto fn_at = [&](int line) -> const FnRange * {
    const FnRange *best = nullptr;
    for (const FnRange &r : fns)  // a signature line belongs to its function
      if (sig_line.count(r.name) && sig_line.at(r.name) == line) return &r;
    for (const FnRange &r : fns)
      if (line >= r.lo && line <= r.hi && (!best || r.hi - r.lo < best->hi - best->lo)) best = &r;
    return best;
  };

  Extractor ex(pf, py);
  ex.fn_names = &fn_names;
  bool in_for_header = false;  // Go: for init; cond; post {
  for (const Stmt &s : split_statements(toks, py)) {
    if (s.size() == 1 && s[0].s == "{") {
      in_for_header = false;
      continue;
    }
    const FnRange *r = fn_at(s[0].line);
    if (!r) continue;
    ex.fn = r->name;
    ex.known = &known[r->name];
    const auto sl = sig_line.find(r->name);
    ex.header_fn = false;
    if (sl != sig_line.end() && s[0].line <= sl->second && s.back().line >= sl->second) {
      for (size_t i = 0; i + 1 < s.size(); ++i)
        if (s[i].kind == Tok::ID && s[i].s == r->name && s[i + 1].s == "(") ex.header_fn = true;
    }
    const bool starts_for = s[0].kind == Tok::ID && s[0].s == "for" && (s.size() < 2 || s[1].s != "(");
    ex.statement(s, in_for_header);
    if (starts_for && !py) in_for_header = true;
  }

  std::sort(pf.rels.begin(), pf.rels.end());
  pf.rels.erase(std::unique(pf.rels.begin(), pf.rels.end()), pf.rels.end());
  return pf;
}

std::vector<StepFacts> compute_step_facts(const ProgramFacts &pf, const ExecutionTrace &trace) {
  // relations per function, by (from, to)
  std::map<std::string, std::vector<std::tuple<int, std::string, std::string>>> rels_by_fn;
  for (const auto &[r, f, a, b] : pf.rels) rels_by_fn[f].emplace_back(r, a, b);
  // functions each variable name has facts in (fallback for caller-frame variables)
  std::unordered_map<std::string, std::vector<std::string>> fns_of;
  for (const auto &[key, v] : pf.vars) fns_of[key.second].push_back(key.first);

  struct Hist {
    double last = std::nan("");
    int ups = 0, downs = 0;
    size_t seen = 0;
  };
  std::map<std::tuple<size_t, std::string, std::string>, Hist> hist;

  std::vector<StepFacts> out(trace.steps.size());
  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const StepRecord &st = trace.steps[si];
    const std::string fn = base_function_name(st.function_name);
    StepFacts &sf = out[si];
    sf.vars.resize(st.variables.size());
    std::unordered_map<std::string, int> index;
    std::vector<std::string> owner(st.variables.size(), fn);  // function whose facts apply
    for (size_t vi = 0; vi < st.variables.size(); ++vi) {
      const std::string name = strip_shadow(st.variables[vi].first);
      index.emplace(name, static_cast<int>(vi));
      auto it = pf.vars.find({fn, name});
      if (it == pf.vars.end()) {
        // a caller frame's variable: use the innermost caller that has facts for it
        const VarFacts *vf = nullptr;
        for (auto fr = st.call_stack.begin(); fr != st.call_stack.end() && !vf; ++fr) {
          auto jt = pf.vars.find({base_function_name(fr->name), name});
          if (jt != pf.vars.end()) {
            vf = &jt->second;
            owner[vi] = jt->first.first;
          }
        }
        if (!vf && fns_of.count(name)) {
          owner[vi] = fns_of[name].front();
          vf = &pf.vars.at({owner[vi], name});
        }
        if (vf) {
          sf.vars[vi].flags = vf->flags;
          sf.vars[vi].writes = vf->writes;
        }
      } else {
        sf.vars[vi].flags = it->second.flags;
        sf.vars[vi].writes = it->second.writes;
      }
      int &w = sf.vars[vi].writes;
      w = w <= 1 ? w : (w <= 3 ? 2 : 3);

      // dynamic: change since the last value in this frame
      const double val = numeric(st.variables[vi].second.raw_value);
      Hist &h = hist[{st.call_stack.size(), fn, name}];
      if (h.seen + 1 != si || si == 0) h = Hist{};  // frame (re)entered
      if (!std::isnan(val) && !std::isnan(h.last)) {
        sf.vars[vi].delta = val > h.last ? 1 : (val < h.last ? -1 : 0);
        h.ups += val > h.last;
        h.downs += val < h.last;
      }
      sf.vars[vi].trend = h.ups > h.downs ? 1 : (h.ups < h.downs ? -1 : 0);
      h.last = val;
      h.seen = si;
    }

    std::set<std::array<int, 3>> rels;
    for (size_t vi = 0; vi < st.variables.size(); ++vi) {
      const std::string name = strip_shadow(st.variables[vi].first);
      auto rf = rels_by_fn.find(owner[vi]);
      if (rf == rels_by_fn.end()) continue;
      for (const auto &[r, a, b] : rf->second) {
        if (a != name) continue;
        auto jt = index.find(b);
        if (jt == index.end()) continue;
        rels.insert({r, static_cast<int>(vi), jt->second});
        if (r == INDEXES) {
          const double v = numeric(st.variables[vi].second.raw_value);
          const size_t len = st.variables[static_cast<size_t>(jt->second)].second.elements.size();
          if (!std::isnan(v) && len > 0) {
            const int ok = v >= 0 && v <= static_cast<double>(len) ? 1 : 0;
            sf.vars[vi].in_bounds = std::max(sf.vars[vi].in_bounds, ok);
          }
        }
      }
    }
    // aliases: same address
    std::unordered_map<std::string, std::vector<int>> by_addr;
    for (size_t vi = 0; vi < st.variables.size(); ++vi) {
      const std::string a = address(st.variables[vi].second.raw_value);
      if (!a.empty()) by_addr[a].push_back(static_cast<int>(vi));
    }
    for (const auto &[a, ids] : by_addr)
      for (int x : ids)
        for (int y : ids)
          if (x != y) rels.insert({ALIAS, x, y});
    sf.rels.assign(rels.begin(), rels.end());
  }
  return out;
}

}  // namespace facts
