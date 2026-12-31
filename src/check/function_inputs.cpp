// New arguments for a function, like those of an example.
#include "check/patterns.h"
#include "common/value_utils.h"

#include <json/json.h>

#include <algorithm>
#include <functional>
#include <map>
#include <numeric>
#include <sstream>

namespace crix::check {

namespace {

class Arguments : public InputMaker {
public:
  Arguments(const std::vector<TestInput> &example, const std::set<std::string> &trees, long long largest, std::string &error) {
    for (const TestInput &in : example) {
      Arg a;
      a.name = in.name;
      Json::CharReaderBuilder b;
      std::istringstream text(in.value);
      std::string why;
      if (!Json::parseFromStream(b, text, &a.value, &why)) {
        error = "cannot read the value of " + in.name + " in the example";
        return;
      }
      a.kind = kind_of(a.value, trees.count(in.name) > 0);
      a.numbers.largest = a.column[0].largest = a.column[1].largest = a.column[2].largest = largest;
      m_args.push_back(std::move(a));
    }
    for (Arg &a : m_args) learn(a);
    for (Arg &a : m_args)
      if (a.kind == ROWS && !a.matrix) tie_vertices(a);
    for (size_t i = 0; i < m_args.size(); ++i)
      if (m_args[i].kind == INT && !m_args[i].counts_vertices) tie_number(m_args[i]);
    if (std::all_of(m_args.begin(), m_args.end(), [](const Arg &a) { return a.kind == FIXED; }))
      error = "CRIX cannot make more inputs like this example. Give a generator, a program that prints one.";
  }

  std::string make(Rng &rng, int size, bool loose) const override {
    std::vector<Json::Value> out(m_args.size());
    std::map<size_t, size_t> lengths;   // lists of one length in the example
    const auto length = [&](const Arg &a) {
      const auto [it, added] = lengths.insert({a.length, 0});
      if (added) it->second = static_cast<size_t>(pick(rng, 1, size));
      return it->second;
    };
    // Lists first: numbers depend on them. But a number of vertices comes before its rows.
    for (size_t i = 0; i < m_args.size(); ++i)
      if (m_args[i].kind == INT && m_args[i].counts_vertices) out[i] = Json::Int64(pick(rng, 2, size + 1));
    for (size_t i = 0; i < m_args.size(); ++i) {
      const Arg &a = m_args[i];
      switch (a.kind) {
        case INT: break;
        case FIXED: out[i] = a.value; break;
        case BOOL: out[i] = chance(rng, 50); break;
        case TEXT: out[i] = a.words.make(rng, a.length ? length(a) : 0); break;
        case NUMBERS: out[i] = a.length ? list(a.numbers.make(rng, length(a), size, loose)) : Json::Value(Json::arrayValue); break;
        case TREE: out[i] = a.length ? tree(rng, a, static_cast<size_t>(pick(rng, 1, size)), size, loose) : Json::Value(Json::arrayValue); break;
        case TEXTS: out[i] = texts(rng, a, length(a), size, loose); break;
        case ROWS: out[i] = a.letters ? letter_grid(rng, a, length(a), size) : a.matrix ? matrix(rng, a, length(a), size, loose) : short_rows(rng, a, out, length(a), size, loose); break;
      }
    }
    for (size_t i = 0; i < m_args.size(); ++i)
      if (m_args[i].kind == INT && !m_args[i].counts_vertices) out[i] = Json::Int64(number(rng, m_args[i], out, size));
    std::string text;
    for (size_t i = 0; i < m_args.size(); ++i) {
      Json::StreamWriterBuilder w;
      w["indentation"] = "";
      text += (i ? ", " : "") + m_args[i].name + " = " + Json::writeString(w, out[i]);
    }
    return text;
  }

private:
  enum Kind { FIXED, INT, BOOL, TEXT, NUMBERS, TEXTS, ROWS, TREE };
  enum class Tie { NONE, LENGTH, UP_TO_LENGTH, INDEX };

  struct Arg {
    std::string name;
    Json::Value value;
    Kind kind = FIXED;
    size_t length = 0;
    Numbers numbers;            // of a list, a whole matrix or one number
    Numbers column[3];          // of short rows: edges, intervals
    Words words;
    Pairs pairs;
    bool matrix = false, square = false, letters = false, search_tree = false;
    bool rows_up = false, columns_up = false, rows_sorted = false;
    size_t width = 0;
    int vertices = -1;          // the argument that says how many there are
    int first_vertex = 0;
    bool is_tree = false;
    bool counts_vertices = false;   // of a number: other rows are edges between so many
    Tie tie = Tie::NONE;
    size_t tied_to = 0;
  };

  static Kind kind_of(const Json::Value &v, bool tree) {
    const auto all = [&](const std::function<bool(const Json::Value &)> &is) { return std::all_of(v.begin(), v.end(), is); };
    const auto integer = [](const Json::Value &x) { return x.isInt64() && x.type() != Json::realValue; };
    if (tree) return TREE;
    if (v.isBool()) return BOOL;
    if (integer(v)) return INT;
    if (v.isString()) return TEXT;
    if (!v.isArray()) return FIXED;
    if (all(integer)) return NUMBERS;
    if (all([&](const Json::Value &x) { return x.isNull() || integer(x); })) return TREE;
    if (all([](const Json::Value &x) { return x.isString(); })) return TEXTS;
    const size_t width = v[0].size();
    if (all([&](const Json::Value &row) {
          return row.isArray() && row.size() == width && width > 0 && row[0].type() == v[0][0].type() &&
                 (std::all_of(row.begin(), row.end(), integer) || std::all_of(row.begin(), row.end(), [](const Json::Value &x) { return x.isString() && x.asString().size() == 1; }));
        }))
      return ROWS;
    return FIXED;
  }

  static Row numbers_of(const Json::Value &v) {
    Row out;
    for (const Json::Value &x : v)
      if (!x.isNull()) out.push_back(x.asInt64());
    return out;
  }
  static Json::Value list(const Row &v) {
    Json::Value out(Json::arrayValue);
    for (const Num x : v) out.append(Json::Int64(x));
    return out;
  }

  static Json::Value list_of(const std::vector<Row> &rows) {
    Json::Value out(Json::arrayValue);
    for (const Row &r : rows) out.append(list(r));
    return out;
  }

  static bool is_search_tree(const Json::Value &levels) {
    std::vector<std::pair<int, int>> kids(levels.size(), {-1, -1});
    std::vector<int> nodes;
    size_t parent = 0;
    bool left = true;
    for (int i = 0; i < static_cast<int>(levels.size()); ++i) {
      const bool node = !levels[i].isNull();
      if (i > 0 && parent < nodes.size()) {
        auto &k = kids[static_cast<size_t>(nodes[parent])];
        if (node) (left ? k.first : k.second) = i;
        if (!left) ++parent;
        left = !left;
      }
      if (node) nodes.push_back(i);
    }
    Row in_order;
    const std::function<void(int)> walk = [&](int i) {
      if (i < 0) return;
      walk(kids[static_cast<size_t>(i)].first);
      in_order.push_back(levels[i].asInt64());
      walk(kids[static_cast<size_t>(i)].second);
    };
    if (!levels.empty()) walk(0);
    return in_order.size() > 2 && std::is_sorted(in_order.begin(), in_order.end());
  }

  static void learn(Arg &a) {
    a.length = a.kind == TEXT ? a.value.asString().size() : a.value.isArray() ? a.value.size() : 0;
    if (a.kind == INT) a.numbers.learn({a.value.asInt64()});
    if (a.kind == TEXT) a.words.learn({a.value.asString()});
    if (a.kind == NUMBERS || a.kind == TREE) a.numbers.learn(numbers_of(a.value));
    if (a.kind == TREE) a.search_tree = is_search_tree(a.value);
    if (a.kind == TEXTS) {
      std::vector<std::string> words;
      for (const Json::Value &x : a.value) words.push_back(x.asString());
      a.words.learn(words);
      a.width = a.words.lengths.size() == 1 && words.size() > 1 ? *a.words.lengths.begin() : 0;
    }
    if (a.kind == ROWS) {
      a.width = a.value[0].size();
      a.letters = a.value[0][0].isString();
      if (a.letters) {
        std::vector<std::string> cells;
        for (const Json::Value &row : a.value)
          for (const Json::Value &x : row) cells.push_back(x.asString());
        a.words.learn(cells);
      } else {
        std::vector<Row> rows;
        for (const Json::Value &row : a.value) rows.push_back(numbers_of(row));
        a.rows_sorted = std::is_sorted(rows.begin(), rows.end());
        a.rows_up = a.columns_up = true;
        Row all;
        for (size_t r = 0; r < rows.size(); ++r) {
          a.rows_up &= std::is_sorted(rows[r].begin(), rows[r].end());
          for (size_t c = 0; c < a.width; ++c) {
            if (c < 3) a.column[c].learn({rows[r][c]});
            if (r > 0) a.columns_up &= rows[r - 1][c] <= rows[r][c];
            all.push_back(rows[r][c]);
          }
        }
        a.numbers.learn(all);
        a.numbers.ascending = a.numbers.descending = false;
        a.pairs.learn(rows);
      }
      a.square = a.width == a.length;
      a.matrix = a.letters || a.width > 3 || a.width < 2 || (a.square && a.length > 2);
    }
  }

  // "n = 4, edges = [[1,2],...]": vertices 1 to n or 0 to n - 1.
  void tie_vertices(Arg &rows) {
    const Num lo = std::min(rows.column[0].lo, rows.column[1].lo), hi = std::max(rows.column[0].hi, rows.column[1].hi);
    for (size_t i = 0; i < m_args.size(); ++i) {
      if (m_args[i].kind != INT) continue;
      const Num n = m_args[i].value.asInt64();
      const int first = lo >= 1 && hi == n ? 1 : lo >= 0 && hi == n - 1 ? 0 : -1;
      if (first < 0) continue;
      rows.vertices = static_cast<int>(i);
      rows.first_vertex = first;
      rows.is_tree = static_cast<Num>(rows.length) == n - 1;
      m_args[i].counts_vertices = true;
      return;
    }
  }

  void tie_number(Arg &a) {
    // "target = 3" is a value like those of the list, whatever its length.
    const std::string name = crix::to_lower(a.name);
    for (const char *word : {"target", "val", "sum", "amount", "limit", "threshold", "key", "money", "goal"})
      if (name.find(word) != std::string::npos) return;
    if (name == "x" || name == "t") return;
    const Num v = a.value.asInt64();
    for (const auto &[tie, fits] : {std::pair<Tie, std::function<bool(Num)>>{Tie::LENGTH, [v](Num n) { return v == n && n > 1; }},
                                    {Tie::UP_TO_LENGTH, [v](Num n) { return v >= 1 && v <= n; }},
                                    {Tie::INDEX, [v](Num n) { return v == 0 && n > 0; }}})
      for (size_t i = 0; i < m_args.size(); ++i)
        if (m_args[i].length && fits(static_cast<Num>(m_args[i].length))) {
          a.tie = tie;
          a.tied_to = i;
          return;
        }
  }

  Num number(Rng &rng, const Arg &a, const std::vector<Json::Value> &made, int size) const {
    if (a.tie != Tie::NONE) {
      const Json::Value &of = made[a.tied_to];
      const Num n = static_cast<Num>(of.isString() ? of.asString().size() : of.size());
      return a.tie == Tie::LENGTH ? n : a.tie == Tie::INDEX ? pick(rng, 0, std::max<Num>(0, n - 1)) : pick(rng, 1, std::max<Num>(1, n));
    }
    // Often a value that is in a list, or the sum of two or of some in a row: a target that can be reached.
    std::vector<const Json::Value *> lists;
    for (size_t i = 0; i < m_args.size(); ++i)
      if ((m_args[i].kind == NUMBERS || m_args[i].kind == TREE) && !made[i].empty()) lists.push_back(&made[i]);
    if (!lists.empty() && chance(rng, 65)) {
      const Row v = numbers_of(*lists[static_cast<size_t>(pick(rng, 0, static_cast<Num>(lists.size()) - 1))]);
      const auto at = [&] { return static_cast<size_t>(pick(rng, 0, static_cast<Num>(v.size()) - 1)); };
      const Num how = pick(rng, 0, 2);
      Num out = v[at()];
      if (how == 1) out += v[at()];
      if (how == 2) {
        const size_t from = at(), to = at();
        out = std::accumulate(v.begin() + static_cast<std::ptrdiff_t>(std::min(from, to)), v.begin() + static_cast<std::ptrdiff_t>(std::max(from, to)) + 1, Num{0});
      }
      if (a.numbers.lo < 0 || out >= (a.numbers.lo > 0 ? 1 : 0)) return out;
    }
    const auto [lo, hi] = a.numbers.range(size + 4, chance(rng, a.numbers.largest ? 30 : 10));
    return pick(rng, lo, hi);
  }

  static Json::Value tree(Rng &rng, const Arg &a, size_t n, int size, bool loose) {
    struct Node { int left = -1, right = -1; Num value = 0; };
    std::vector<Node> nodes(1);
    while (nodes.size() < n) {
      Node &p = nodes[static_cast<size_t>(pick(rng, 0, static_cast<Num>(nodes.size()) - 1))];
      int &side = chance(rng, 50) ? p.left : p.right;
      if (side >= 0) continue;
      side = static_cast<int>(nodes.size());
      nodes.emplace_back();
    }
    Numbers plain = a.numbers;
    const bool search = a.search_tree && !loose;
    plain.ascending = search;
    plain.descending = false;
    const Row values = plain.make(rng, n, size, loose);
    size_t next = 0;
    const std::function<void(int)> fill = [&](int i) {   // in order, so that sorted values make a search tree
      if (i < 0) return;
      fill(nodes[static_cast<size_t>(i)].left);
      nodes[static_cast<size_t>(i)].value = values[next++];
      fill(nodes[static_cast<size_t>(i)].right);
    };
    fill(0);
    Json::Value out(Json::arrayValue);
    std::vector<int> row = {0};
    for (size_t h = 0; h < row.size(); ++h) {
      if (row[h] < 0) {
        out.append(Json::nullValue);
        continue;
      }
      const Node &x = nodes[static_cast<size_t>(row[h])];
      out.append(Json::Int64(x.value));
      row.push_back(x.left);
      row.push_back(x.right);
    }
    while (!out.empty() && out[out.size() - 1].isNull()) out.resize(out.size() - 1);
    return out;
  }

  static Json::Value texts(Rng &rng, const Arg &a, size_t n, int size, bool loose) {
    std::vector<std::string> v;
    const size_t width = a.width ? static_cast<size_t>(pick(rng, 1, size)) : 0;
    for (int tries = 0; v.size() < n && tries < 500; ++tries) {
      std::string w = a.words.make(rng, width ? width : static_cast<size_t>(pick(rng, 1, std::max(2, size / 2 + 1))));
      if (a.words.distinct && !loose && std::find(v.begin(), v.end(), w) != v.end()) continue;
      v.push_back(w);
    }
    if (a.words.ascending && !loose) std::sort(v.begin(), v.end());
    Json::Value out(Json::arrayValue);
    for (const std::string &w : v) out.append(w);
    return out;
  }

  static size_t width_of(Rng &rng, const Arg &a, size_t n, int size) { return a.square ? n : static_cast<size_t>(pick(rng, 1, std::min(size, 6))); }

  static Json::Value letter_grid(Rng &rng, const Arg &a, size_t n, int size) {
    const size_t width = width_of(rng, a, n, size);
    Json::Value out(Json::arrayValue);
    for (size_t r = 0; r < n; ++r) {
      Json::Value row(Json::arrayValue);
      for (size_t c = 0; c < width; ++c) row.append(std::string(1, a.words.letters[static_cast<size_t>(pick(rng, 0, static_cast<Num>(a.words.letters.size()) - 1))]));
      out.append(row);
    }
    return out;
  }

  static Json::Value matrix(Rng &rng, const Arg &a, size_t n, int size, bool loose) {
    n = std::min<size_t>(n, 6);
    const size_t width = width_of(rng, a, n, size);
    const Row values = a.numbers.make(rng, n * width, size, loose);
    std::vector<Row> cells;
    for (size_t r = 0; r < n; ++r) {
      const auto from = values.begin() + static_cast<std::ptrdiff_t>(r * width);
      cells.emplace_back(from, from + static_cast<std::ptrdiff_t>(width));
      if (a.rows_up) std::sort(cells[r].begin(), cells[r].end());
    }
    for (size_t c = 0; a.columns_up && c < width; ++c) {
      Row column;
      for (const Row &r : cells) column.push_back(r[c]);
      std::sort(column.begin(), column.end());
      for (size_t r = 0; r < n; ++r) cells[r][c] = column[r];
    }
    return list_of(cells);
  }

  // Edges, intervals, points.
  static Json::Value short_rows(Rng &rng, const Arg &a, const std::vector<Json::Value> &made, size_t n, int size, bool loose) {
    std::vector<Row> v;
    if (a.vertices >= 0) {
      const Num vertices = made[static_cast<size_t>(a.vertices)].asInt64();
      const size_t m = a.is_tree ? static_cast<size_t>(vertices - 1) : static_cast<size_t>(std::min<Num>(static_cast<Num>(n), a.pairs.most(vertices)));
      for (const auto &[x, y] : a.pairs.make(rng, a.first_vertex, vertices, m, a.is_tree)) v.push_back({x, y});
    } else {   // intervals, points
      const Num far = std::max<Num>(2, std::min<Num>(std::max(a.column[0].hi, a.column[1].hi), 2 * size + 2));
      const Num low = std::min(a.column[0].lo, a.column[1].lo) < 0 ? -size : std::min<Num>(1, std::min(a.column[0].lo, a.column[1].lo));
      for (const auto &[x, y] : a.pairs.make(rng, low, far - low + 1, n, false)) v.push_back({x, y});
    }
    for (Row &r : v)
      if (a.width == 3) r.push_back(a.column[2].make(rng, 1, size, false)[0]);
    if (a.rows_sorted && !loose) std::sort(v.begin(), v.end());
    return list_of(v);
  }

  std::vector<Arg> m_args;
};

}  // namespace

std::unique_ptr<InputMaker> like_arguments(const std::vector<TestInput> &example, const std::set<std::string> &trees,
                                           long long largest, std::string &error) {
  error.clear();
  auto out = std::make_unique<Arguments>(example, trees, largest, error);
  return error.empty() ? std::move(out) : nullptr;
}

}  // namespace crix::check
