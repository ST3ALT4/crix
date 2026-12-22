#include "model/plan_features.h"

#include "common/value_utils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace plan {

const int CAT_SIZES[NUM_CAT] = {
    5,  // KIND
    2,  // NULL
    4,  // DIMS
    7,  // LEN
    6,  // ELEM_KIND
    6,  // FIELDS
    4,  // SELF_FIELDS
    2,  // CHILD_LIST
    5,  // REACH
    2,  // CHANGED
    2,  // ELEM_WRITE
    4,  // INNER
    3,  // RECT
    7,  // INT_VALUE
    4,  // WRITES
    3,  // DELTA
    3,  // TREND
    3,  // IN_BOUNDS
    5,  // DEPTH
};

constexpr int32_t LEX_SYM = 7;  // a symbol occurrence: identity comes from tok_sym

int32_t hash_lexeme(const std::string &lexeme) {
  uint32_t h = 2166136261u;
  for (unsigned char c : lexeme) {
    h ^= c;
    h *= 16777619u;
  }
  return static_cast<int32_t>(LEX_SPECIAL + h % static_cast<uint32_t>(LEX_VOCAB - LEX_SPECIAL));
}

namespace {

bool ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }
bool ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

const char *OPERATORS[] = {"<<=", ">>=", "...", "**=", "//=", "->", "::", "==", "!=", "<=", ">=", "&&", "||", "++",
                           "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "**", "//", ":=",
                           "=>", ".."};

int kind_class(int k) {   // 1 function, 2 type, 3 field, 4 variable, 0 other
  if (k == 6 || k == 9 || k == 12) return 1;
  if (k == 5 || k == 10 || k == 11 || k == 23) return 2;
  if (k == 7 || k == 8) return 3;
  if (k == 13 || k == 14 || k == 18) return 4;
  return 0;
}

int bucket(long long n, std::initializer_list<long long> upper) {   // index of the first upper bound >= n
  int i = 0;
  for (long long u : upper) {
    if (n <= u) return i;
    ++i;
  }
  return i;
}

// "std::vector<Node *>" / "Option<Box<ListNode>>" / "*main.Node" -> innermost user-ish name
std::string base_type(const std::string &t) {
  std::string best;
  std::string cur;
  static const std::set<std::string> wrappers = {"std", "struct", "class", "const", "Option", "Box", "Rc",
                                                 "RefCell", "Optional", "main", "mut", "dyn", "shared_ptr",
                                                 "unique_ptr", "__main__", "object", "at", "Some"};
  for (size_t i = 0; i <= t.size(); ++i) {
    if (i < t.size() && ident_char(t[i])) {
      cur += t[i];
      continue;
    }
    if (!cur.empty() && !wrappers.count(cur) && !std::isdigit(static_cast<unsigned char>(cur[0]))) {
      best = cur;
      break;   // the first non-wrapper name
    }
    cur.clear();
  }
  return best;
}

bool is_nullish(const RuntimeValue &v) {
  const std::string &r = v.raw_value;
  return crix::is_null_address(r) || r == "None" || r == "nil" || r == "nullptr" || r == "NULL" ||
         r == "<nil>" || r == "0x0" || r == "0x0000000000000000";
}

std::string address_of(const RuntimeValue &v) {
  const std::string &r = v.raw_value;
  const size_t p = r.find("0x");
  if (p == std::string::npos || is_nullish(v)) return "";
  size_t e = p + 2;
  while (e < r.size() && std::isxdigit(static_cast<unsigned char>(r[e]))) ++e;
  if (e == p + 2) return "";
  size_t d = p + 2;
  while (d < e && r[d] == '0') ++d;   // lldb pads, other adapters don't
  return d == e ? "" : "0x" + r.substr(d, e - d);
}

void collect_addresses(const RuntimeValue &v, std::unordered_set<std::string> &out, int depth = 0) {
  if (depth > 64) return;
  const std::string a = address_of(v);
  if (!a.empty()) out.insert(a);
  for (const auto &e : v.elements) collect_addresses(e, out, depth + 1);
  for (const auto &f : v.fields) collect_addresses(f.second, out, depth + 1);
}

bool same_node_type(const RuntimeValue &field, const std::string &base) {
  return !base.empty() && base_type(field.type_name) == base;
}

int reach(const RuntimeValue &v, const std::string &base, std::unordered_set<const RuntimeValue *> &seen, int depth = 0) {
  if (depth > 256 || seen.count(&v) || is_nullish(v)) return 0;
  seen.insert(&v);
  int n = 1;
  for (const auto &f : v.fields) {
    if (same_node_type(f.second, base)) n += reach(f.second, base, seen, depth + 1);
    else if (f.second.kind == ValueKind::ARRAY)
      for (const auto &e : f.second.elements)
        if (same_node_type(e, base)) n += reach(e, base, seen, depth + 1);
  }
  return n;
}

}  // namespace

// ─────────────────────────────────────────────────────────────────────────────

std::vector<Lexeme> lex(const std::string &s, const std::string &language) {
  const bool py = language == "python";
  const bool rust = language == "rust";
  std::vector<Lexeme> out;
  int line = 0;
  size_t line_start = 0;
  size_t i = 0;
  auto newline_at = [&](size_t k) { ++line; line_start = k + 1; };
  while (i < s.size()) {
    const char c = s[i];
    if (c == '\n') { newline_at(i); ++i; continue; }
    if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
    const int col = static_cast<int>(i - line_start);
    // comments
    if ((py && c == '#') || (!py && c == '/' && i + 1 < s.size() && s[i + 1] == '/')) {
      while (i < s.size() && s[i] != '\n') ++i;
      continue;
    }
    if (!py && c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
      i += 2;
      while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) {
        if (s[i] == '\n') newline_at(i);
        ++i;
      }
      i += 2;
      continue;
    }
    // strings (Python triple quotes; Rust lifetimes are not char literals)
    if (c == '"' || c == '\'' || c == '`') {
      if (rust && c == '\'' && i + 2 < s.size() && ident_start(s[i + 1]) && s[i + 2] != '\'') {
        size_t e = i + 1;
        while (e < s.size() && ident_char(s[e])) ++e;
        out.push_back({line, col, "'lifetime"});
        i = e;
        continue;
      }
      const bool triple = py && i + 2 < s.size() && s[i + 1] == c && s[i + 2] == c;
      size_t e = i + (triple ? 3 : 1);
      size_t len = 0;
      while (e < s.size()) {
        if (s[e] == '\\') { e += 2; ++len; continue; }
        if (triple ? (e + 2 < s.size() && s[e] == c && s[e + 1] == c && s[e + 2] == c) : s[e] == c) break;
        if (s[e] == '\n') {
          if (!triple && c != '`') break;
          newline_at(e);
        }
        ++e;
        ++len;
      }
      e += triple ? 3 : 1;
      out.push_back({line, col, (c == '\'' && len <= 1 && !py) ? "\x01char" : "\x01str"});
      i = std::min(e, s.size());
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
      size_t e = i;
      while (e < s.size() && (std::isalnum(static_cast<unsigned char>(s[e])) || s[e] == '.' || s[e] == '_')) {
        if (s[e] == '.' && e + 1 < s.size() && s[e + 1] == '.') break;   // Rust ranges 0..n
        ++e;
      }
      out.push_back({line, col, "\x01num:" + s.substr(i, e - i)});
      i = e;
      continue;
    }
    if (ident_start(c)) {
      size_t e = i;
      while (e < s.size() && ident_char(s[e])) ++e;
      out.push_back({line, col, s.substr(i, e - i)});
      i = e;
      continue;
    }
    std::string op(1, c);
    for (const char *o : OPERATORS) {
      const size_t n = std::char_traits<char>::length(o);
      if (s.compare(i, n, o) == 0 && !(py && std::string(o) == "//" && false)) { op = o; break; }
    }
    out.push_back({line, col, op});
    i += op.size();
  }
  return out;
}

namespace {

int32_t lexeme_id(const std::string &t) {
  if (t == "\x01str") return LEX_STR;
  if (t == "\x01char") return LEX_CHAR;
  if (t.rfind("\x01num:", 0) == 0) {
    const std::string n = t.substr(5);
    if (n == "0" || n == "0.0") return LEX_NUM0;
    if (n == "1") return LEX_NUM1;
    int64_t v = 0;
    if (crix::parse_strict_int64(n, v) && v >= 0 && v <= 64) return LEX_NUM_SMALL;
    return LEX_NUM_BIG;
  }
  return hash_lexeme(t);
}

}  // namespace

ProgramInput program_input(const ProgramGraph &g) {
  ProgramInput p;
  const std::vector<Lexeme> lexemes = lex(g.source, g.language);
  std::map<std::pair<int, int>, const ProgramGraph::Occurrence *> occ_at;
  for (const auto &o : g.occurrences) occ_at[{o.line, o.start}] = &o;

  // Keep the end of long files: the answer and the driver come after the harness prelude.
  const size_t first = lexemes.size() > static_cast<size_t>(MAX_TOKENS) ? lexemes.size() - MAX_TOKENS : 0;
  for (size_t k = first; k < lexemes.size(); ++k) {
    const Lexeme &l = lexemes[k];
    auto it = occ_at.find({l.line, l.col});
    if (it != occ_at.end() && it->second->sym >= 0) {
      const ProgramGraph::Occurrence &o = *it->second;
      const ProgramGraph::Symbol &s = g.symbols[static_cast<size_t>(o.sym)];
      p.tok_lex.push_back(LEX_SYM);
      p.tok_sym.push_back(o.sym < MAX_NODES ? o.sym : -1);
      p.tok_role.push_back(1 + kind_class(s.kind) * 4 + (o.is_def ? 2 : 0) + (s.param ? 1 : 0));
    } else {
      p.tok_lex.push_back(lexeme_id(l.text));
      p.tok_sym.push_back(-1);
      p.tok_role.push_back(0);
    }
  }
  p.T = static_cast<int>(p.tok_lex.size());

  // Names that must not reach the model through hover text: every non-type symbol.
  std::unordered_set<std::string> hidden;
  for (const auto &s : g.symbols)
    if (kind_class(s.kind) != 2) hidden.insert(s.name);
  p.N = static_cast<int>(std::min<size_t>(g.symbols.size(), MAX_NODES));
  for (int i = 0; i < p.N; ++i) {
    const auto &s = g.symbols[static_cast<size_t>(i)];
    p.node_kind.push_back(kind_class(s.kind));
    p.node_param.push_back(s.param ? 1 : 0);
    std::string hover = s.hover;
    size_t nl = hover.find('\n');   // the first two lines: declaration and type
    if (nl != std::string::npos) nl = hover.find('\n', nl + 1);
    if (nl != std::string::npos) hover = hover.substr(0, nl);
    int n = 0;
    for (const Lexeme &l : lex(hover, "")) {
      if (n == HOVER_LEN) break;
      if (hidden.count(l.text)) continue;
      p.node_hover.push_back(lexeme_id(l.text));
      ++n;
    }
    for (; n < HOVER_LEN; ++n) p.node_hover.push_back(LEX_PAD);
  }
  return p;
}

namespace {

// List of int lists: could the inner values be indices of the outer list, as in
// an adjacency list? 0 = other shape, 1 = no, 2 = yes, 3 = yes and symmetric.
int inner_indices(const RuntimeValue &v) {
  if (v.kind != ValueKind::ARRAY || v.elements.empty()) return 0;
  const int64_t n = static_cast<int64_t>(v.elements.size());
  std::set<std::pair<int64_t, int64_t>> edges;
  for (int64_t i = 0; i < n; ++i) {
    const RuntimeValue &row = v.elements[static_cast<size_t>(i)];
    if (row.kind != ValueKind::ARRAY) return 0;
    for (const auto &e : row.elements) {
      int64_t x = 0;
      if (e.kind != ValueKind::PRIMITIVE || !crix::parse_strict_int64(e.raw_value, x)) return 0;
      if (x < 0 || x >= n) return 1;
      edges.insert({i, x});
    }
  }
  if (edges.empty()) return 0;
  for (const auto &[a, b] : edges)
    if (!edges.count({b, a})) return 2;
  return 3;
}

// 0 = not a list of lists, 1 = rows differ in length, 2 = equal length.
int rectangular(const RuntimeValue &v) {
  if (v.kind != ValueKind::ARRAY || v.elements.empty()) return 0;
  for (const auto &row : v.elements) {
    if (row.kind != ValueKind::ARRAY) return 0;
    if (row.elements.size() != v.elements[0].elements.size()) return 1;
  }
  return 2;
}

// Snapshot features of one variable at one step.
std::array<int32_t, NUM_CAT> snapshot(const StepRecord &step, const RuntimeValue &rv, bool changed, bool elem_written,
                                      const facts::StepFacts::Var *f) {
  int dims = 0;
  const RuntimeValue *x = &rv;
  while (x->kind == ValueKind::ARRAY && dims < 3) {
    ++dims;
    if (x->elements.empty()) break;
    x = &x->elements[0];
  }
  const std::string base = base_type(rv.type_name);
  int self_fields = 0;
  bool child_list = false;
  for (const auto &fl : rv.fields) {
    if (same_node_type(fl.second, base)) ++self_fields;
    if (fl.second.kind == ValueKind::ARRAY && !fl.second.elements.empty() &&
        same_node_type(fl.second.elements[0], base))
      child_list = true;
  }
  std::unordered_set<const RuntimeValue *> seen;
  const int reachable = (self_fields || child_list) ? reach(rv, base, seen) : 0;
  int64_t iv = 0;
  int int_value = 6;
  if (rv.kind == ValueKind::PRIMITIVE && crix::parse_strict_int64(rv.raw_value, iv))
    int_value = iv < 0 ? 0 : iv == 0 ? 1 : iv == 1 ? 2 : iv <= 16 ? 3 : iv <= 1000 ? 4 : 5;

  const int cat[NUM_CAT] = {
      static_cast<int>(rv.kind),
      is_nullish(rv) && rv.kind != ValueKind::PRIMITIVE ? 1 : (rv.raw_value == "None" || rv.raw_value == "nil" ? 1 : 0),
      dims,
      bucket(static_cast<long long>(rv.elements.size()), {0, 1, 3, 7, 15, 63}),
      rv.elements.empty() ? 0 : static_cast<int>(rv.elements[0].kind) + 1,
      bucket(static_cast<long long>(rv.fields.size()), {0, 1, 2, 3, 6}),
      std::min(self_fields, 3),
      child_list ? 1 : 0,
      bucket(reachable, {0, 1, 3, 7}),
      changed ? 1 : 0,
      elem_written ? 1 : 0,
      inner_indices(rv),
      rectangular(rv),
      int_value,
      f ? std::clamp(f->writes, 0, 3) : 0,
      f ? f->delta + 1 : 1,
      f ? f->trend + 1 : 1,
      f ? f->in_bounds + 1 : 0,
      bucket(static_cast<long long>(step.call_stack.size()), {1, 2, 3, 5}),
  };
  std::array<int32_t, NUM_CAT> out;
  for (int c = 0; c < NUM_CAT; ++c) out[static_cast<size_t>(c)] = std::clamp(cat[c], 0, CAT_SIZES[c] - 1);
  return out;
}

using VarKey = std::pair<std::string, std::string>;   // declaring function, name

// The function whose frame holds `name`, looking outwards from the innermost frame.
std::string declaring_function(const StepRecord &step, const std::string &name) {
  for (const auto &frame : step.call_stack)
    for (const auto &v : frame.variables)
      if (v.first == name) return facts::base_function_name(frame.name);
  return facts::base_function_name(step.function_name);
}

// Addresses a variable held, and those found inside its structure, over the whole trace.
struct Nodes {
  std::unordered_set<std::string> held, inside;
};

}  // namespace

bool is_pseudo_variable(const std::string &name) { return name.empty() || name[0] == '('; }

std::vector<int> run_snapshots(int S) {
  std::vector<int> out;
  const int n = std::min(S, RUN_SNAPSHOTS);
  for (int i = 0; i < n; ++i) out.push_back(n == 1 ? 0 : static_cast<int>(static_cast<int64_t>(i) * (S - 1) / (n - 1)));
  return out;
}

std::vector<FunctionInput> function_inputs(const ExecutionTrace &trace, const ProgramGraph &g,
                                           const std::vector<facts::StepFacts> &step_facts) {
  std::vector<std::string> order;
  std::map<std::string, std::vector<size_t>> steps_of;
  std::map<VarKey, Nodes> nodes;
  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const StepRecord &step = trace.steps[si];
    if (step.variables.empty()) continue;
    const std::string fn = facts::base_function_name(step.function_name);
    if (!steps_of.count(fn)) order.push_back(fn);
    steps_of[fn].push_back(si);
    for (const auto &[name, rv] : step.variables) {
      Nodes &n = nodes[{declaring_function(step, name), name}];
      const std::string a = address_of(rv);
      if (!a.empty()) n.held.insert(a);
      for (const auto &e : rv.elements) collect_addresses(e, n.inside);
      for (const auto &f : rv.fields) collect_addresses(f.second, n.inside);
    }
  }

  std::vector<FunctionInput> out;
  for (const std::string &fn : order) {
    FunctionInput in;
    in.function = fn;

    // Variables: the function's own first, then its callers', by first appearance.
    std::vector<std::pair<std::string, std::string>> own, context;   // name, declaring function
    std::unordered_set<std::string> have;
    for (size_t si : steps_of[fn])
      for (const auto &v : trace.steps[si].variables) {
        if (is_pseudo_variable(v.first) || !have.insert(v.first).second) continue;
        const std::string decl = declaring_function(trace.steps[si], v.first);
        (decl == fn ? own : context).push_back({v.first, decl});
      }
    std::vector<std::pair<std::string, std::string>> vars = own;
    vars.insert(vars.end(), context.begin(), context.end());
    if (vars.size() > static_cast<size_t>(MAX_VARS)) vars.resize(MAX_VARS);
    const size_t V = vars.size();
    if (V == 0) continue;
    in.V = static_cast<int>(V);
    std::unordered_map<std::string, int> index;
    for (size_t i = 0; i < V; ++i) {
      in.names.push_back(vars[i].first);
      in.var_function.push_back(vars[i].second);
      in.var_own.push_back(vars[i].second == fn ? 1 : 0);
      index[vars[i].first] = static_cast<int>(i);
    }
    in.var_node.assign(V, -1);
    in.var_flags.assign(V, 0);
    std::vector<std::string> types(V);

    std::vector<std::vector<int32_t>> cats, seen;             // distinct snapshots
    std::set<std::vector<int32_t>> known;
    std::map<std::array<int, 3>, int> held;                   // (relation, from, to) -> steps
    std::map<std::pair<int, int>, int> together;
    for (size_t si : steps_of[fn]) {
      const StepRecord &step = trace.steps[si];
      const facts::StepFacts *facts = si < step_facts.size() ? &step_facts[si] : nullptr;
      std::unordered_set<std::string> changed(step.delta.modified_vars.begin(), step.delta.modified_vars.end());
      std::unordered_set<std::string> elem_written;
      for (const auto &m : step.delta.array_mutations) elem_written.insert(m.variable_name);

      std::vector<int32_t> cat(V * NUM_CAT, 0), vis(V, 0);
      std::vector<int> at(step.variables.size(), -1);         // step variable -> input row
      std::vector<std::pair<int, const RuntimeValue *>> shown;
      for (size_t vi = 0; vi < step.variables.size(); ++vi) {
        const auto &[name, rv] = step.variables[vi];
        auto it = index.find(name);
        if (it == index.end()) continue;
        const size_t i = static_cast<size_t>(it->second);
        at[vi] = it->second;
        shown.push_back({it->second, &rv});
        const facts::StepFacts::Var *f = facts && vi < facts->vars.size() ? &facts->vars[vi] : nullptr;
        const auto row = snapshot(step, rv, changed.count(name) > 0, elem_written.count(name) > 0, f);
        std::copy(row.begin(), row.end(), cat.begin() + static_cast<std::ptrdiff_t>(i * NUM_CAT));
        vis[i] = 1;
        if (f) in.var_flags[i] |= static_cast<int32_t>(f->flags);
        if (types[i].empty() || types[i] == "NoneType") types[i] = rv.type_name;
        if (in.var_node[i] < 0 && !g.empty()) {
          const int node = g.resolve(step, name);
          if (node >= 0 && node < MAX_NODES) in.var_node[i] = node;
        }
      }
      std::vector<int32_t> key = cat;
      key.insert(key.end(), vis.begin(), vis.end());
      if (known.insert(key).second) {
        cats.push_back(cat);
        seen.push_back(vis);
      }

      for (size_t a = 0; a < V; ++a)
        for (size_t b = 0; b < V; ++b)
          if (a != b && vis[a] && vis[b]) ++together[{static_cast<int>(a), static_cast<int>(b)}];
      std::set<std::array<int, 3>> now;
      if (facts)
        for (const auto &r : facts->rels) {
          const size_t ra = static_cast<size_t>(r[1]), rb = static_cast<size_t>(r[2]);
          if (ra < at.size() && rb < at.size() && at[ra] >= 0 && at[rb] >= 0 && at[ra] != at[rb])
            now.insert({r[0], at[ra], at[rb]});
        }
      // POINTS_INTO: a pointer / object that is one of the nodes inside another variable's structure.
      for (const auto &[b, vb] : shown) {
        std::unordered_set<std::string> inside;
        for (const auto &e : vb->elements) collect_addresses(e, inside);
        for (const auto &fl : vb->fields) collect_addresses(fl.second, inside);
        if (inside.empty()) continue;
        const std::string self = address_of(*vb);
        for (const auto &[a, va] : shown) {
          const std::string addr = address_of(*va);
          if (a != b && !addr.empty() && addr != self && inside.count(addr)) now.insert({REL_POINTS_INTO, a, b});
        }
      }
      for (const auto &r : now) ++held[r];
    }

    for (const auto &[r, n] : held)
      in.rels.push_back({r[0], r[1], r[2], static_cast<float>(n) / static_cast<float>(std::max(1, together[{r[1], r[2]}]))});
    for (size_t a = 0; a < V; ++a) {
      const Nodes &na = nodes[{vars[a].second, vars[a].first}];
      if (na.held.empty()) continue;
      for (size_t b = 0; b < V; ++b) {
        if (a == b) continue;
        const Nodes &nb = nodes[{vars[b].second, vars[b].first}];
        if (nb.inside.empty() && nb.held.empty()) continue;
        int n = 0;
        for (const auto &x : na.held) n += nb.inside.count(x) || nb.held.count(x) ? 1 : 0;
        if (n)
          in.rels.push_back({REL_NODE_OF, static_cast<int32_t>(a), static_cast<int32_t>(b),
                             static_cast<float>(n) / static_cast<float>(na.held.size())});
      }
    }

    for (const std::string &t : types) {
      int n = 0;
      for (const Lexeme &l : lex(t, "")) {
        if (n == TYPE_LEN) break;
        in.var_type.push_back(lexeme_id(l.text));
        ++n;
      }
      for (; n < TYPE_LEN; ++n) in.var_type.push_back(LEX_PAD);
    }

    const size_t total = cats.size(), keep = std::min(total, static_cast<size_t>(MAX_SNAPSHOTS));
    in.S = static_cast<int>(keep);
    for (size_t k = 0; k < keep; ++k) {   // spread over the run
      const size_t i = keep == 1 ? 0 : k * (total - 1) / (keep - 1);
      in.snap_cat.insert(in.snap_cat.end(), cats[i].begin(), cats[i].end());
      in.snap_seen.insert(in.snap_seen.end(), seen[i].begin(), seen[i].end());
    }
    out.push_back(std::move(in));
  }
  return out;
}

// ─────────────────────────────────────────────────────────────────────────────

namespace {
template <typename T>
void json_array(std::ostringstream &o, const std::vector<T> &v) {
  o << "[";
  for (size_t i = 0; i < v.size(); ++i) o << (i ? "," : "") << v[i];
  o << "]";
}
}  // namespace

std::string to_json(const ProgramInput &p) {
  std::ostringstream o;
  o << "{\"version\":" << VERSION << ",\"T\":" << p.T << ",\"N\":" << p.N << ",\"tok_lex\":";
  json_array(o, p.tok_lex);
  o << ",\"tok_sym\":";
  json_array(o, p.tok_sym);
  o << ",\"tok_role\":";
  json_array(o, p.tok_role);
  o << ",\"node_kind\":";
  json_array(o, p.node_kind);
  o << ",\"node_param\":";
  json_array(o, p.node_param);
  o << ",\"node_hover\":";
  json_array(o, p.node_hover);
  o << "}";
  return o.str();
}

std::string to_json(const FunctionInput &f) {
  std::ostringstream o;
  o << "{\"function\":\"" << crix::json_escape(f.function) << "\",\"names\":[";
  for (size_t i = 0; i < f.names.size(); ++i) o << (i ? "," : "") << "\"" << crix::json_escape(f.names[i]) << "\"";
  o << "],\"decl\":[";
  for (size_t i = 0; i < f.var_function.size(); ++i)
    o << (i ? "," : "") << "\"" << crix::json_escape(f.var_function[i]) << "\"";
  o << "],\"V\":" << f.V << ",\"S\":" << f.S << ",\"node\":";
  json_array(o, f.var_node);
  o << ",\"own\":";
  json_array(o, f.var_own);
  o << ",\"flags\":";
  json_array(o, f.var_flags);
  o << ",\"type\":";
  json_array(o, f.var_type);
  o << ",\"cat\":";
  json_array(o, f.snap_cat);
  o << ",\"seen\":";
  json_array(o, f.snap_seen);
  o << ",\"rels\":[";
  o.precision(9);   // a float32 survives the round trip
  for (size_t i = 0; i < f.rels.size(); ++i)
    o << (i ? "," : "") << "[" << f.rels[i].rel << "," << f.rels[i].from << "," << f.rels[i].to << ","
      << f.rels[i].weight << "]";
  o << "]}";
  return o.str();
}

}  // namespace plan
