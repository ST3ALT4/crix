// New inputs for a program, like an example: first its shape is read, line by line.
#include "check/patterns.h"
#include "common/value_utils.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <sstream>

namespace crix::check {

namespace {

bool to_number(const std::string &t, Num &out) {
  int64_t v = 0;
  if (!crix::parse_strict_int64(t, v)) return false;
  out = v;
  return true;
}

using Line = std::vector<std::string>;

// The numbers of an input that stand alone, by the order in which they come: "scalars".
class Scalars {
public:
  Num operator[](int i) const { return m_values[static_cast<size_t>(i)]; }
  int size() const { return static_cast<int>(m_values.size()); }
  void add(Num value) { m_values.push_back(value); }
  void set(int i, Num value) {
    if (i >= size()) m_values.resize(static_cast<size_t>(i) + 1, -1);
    m_values[static_cast<size_t>(i)] = value;
  }

private:
  std::vector<Num> m_values;
};

class Lines : public InputMaker {
public:
  Lines(const std::string &example, long long largest, std::string &error) : m_largest(largest) {
    std::istringstream text(example);
    std::vector<Line> lines;
    for (std::string l; std::getline(text, l);) {
      std::istringstream words(l);
      Line line;
      for (std::string w; words >> w;) line.push_back(w);
      if (!line.empty()) lines.push_back(line);
    }
    if (lines.empty()) {
      error = "there is no example input to make others like. Add one, or a generator: a program that prints an input.";
      return;
    }
    for (const Line &l : lines)
      for (const std::string &w : l)
        if (Num n; !to_number(w, n) && w.find('.') != std::string::npos && w.find_first_not_of("+-.0123456789eE") == std::string::npos && w.size() > 1) {
          error = "CRIX cannot make inputs with fractions like " + w + ". Give a generator, a program that prints an input.";
          return;
        }
    if (!read_repeats(lines)) {
      size_t at = 0;
      Scalars env;
      while (at < lines.size()) m_items.push_back(read_item(lines, at, env));
    }
    size_t at = 0;
    Scalars env;
    match(m_items, lines, at, env, true);
    settle(m_items);
  }

  std::string make(Rng &rng, int size, bool loose) const override {
    for (int tries = 0;; ++tries) {
      std::string out;
      Scalars env;
      m_too_small = false;
      print(rng, m_items, env, size + tries / 5, loose, out);
      if (!m_too_small || tries == 50) return out;
    }
  }

private:
  struct Item;
  // One number or word of a line.
  struct Field {
    bool word = false;
    int scalar = -1;            // its place among the numbers that stand alone
    Numbers numbers;
    Words words;
    std::map<int, bool> within; // scalar -> every value is from 1 to it
    std::map<int, bool> long_as;// scalar -> every word has that length
    int bound = -1, length = -1;
    bool counts = false;        // it says how many follow
    std::string single;         // of a grid: letters it has one of, as start and end
    const Item *edges = nullptr;
  };
  struct Item {
    enum Kind { FIELDS, LIST, ROWS, REPEAT } kind = FIELDS;
    std::vector<Field> fields;  // of a list one, for all its values
    int count = -1, less = 0;   // rows or values: the scalar that says how many, minus `less`
    int width = -1;             // rows: the scalar that says how many values each has
    size_t columns = 0;
    Pairs pairs;
    bool is_pairs = false;
    std::vector<Item> body;
  };

  // The number of inputs, scalar 0, is of no use inside them.
  static Scalars inside_repeat() {
    Scalars out;
    out.add(-1);
    return out;
  }

  static bool plain(const Line &l) {
    return std::all_of(l.begin(), l.end(), [](const std::string &w) { Num n; return to_number(w, n); });
  }

  // The scalar with this value: the first that counts nothing yet, else the last.
  int scalar_of(const Scalars &env, Num value, bool unused_only = false) const {
    int last = -1;
    for (int i = 0; i < env.size(); ++i) {
      if (env[i] != value) continue;
      if (!m_counts.count(i)) return i;
      last = i;
    }
    return unused_only ? -1 : last;
  }

  // What the lines from `at` on are, which it moves past them.
  Item read_item(const std::vector<Line> &lines, size_t &at, Scalars &env) {
    const Line &l = lines[at];
    const Num k = static_cast<Num>(l.size());
    Num run = 1;   // lines of the same shape
    while (at + static_cast<size_t>(run) < lines.size() && lines[at + static_cast<size_t>(run)].size() == l.size() && plain(lines[at + static_cast<size_t>(run)]) == plain(l)) ++run;

    const auto as_list = [&](int scalar, int less) {
      Item it = counted(Item::LIST, scalar, less);
      it.fields.resize(1);
      it.fields[0].word = !plain(l);
      ++at;
      return it;
    };
    if (k >= 2 && run == 1)
      if (const int s = scalar_of(env, k); s >= 0) return as_list(s, 0);
    // A list of as many lines as it has values in each may also be several lists: rows of a table.
    if (const int s = rows_from(env, k, run); s >= 0) return read_rows(l, at, env, s, 0);
    if (k >= 2) {
      if (const int s = scalar_of(env, run + 1); s >= 0) return read_rows(l, at, env, s, 1);
      if (const int s = scalar_of(env, k); s >= 0) return as_list(s, 0);
      if (const int s = scalar_of(env, k + 1); s >= 0) return as_list(s, 1);
    }
    Item it;
    for (const std::string &w : l) {
      Field f;
      Num n;
      f.word = !to_number(w, n);
      if (!f.word) {
        f.scalar = env.size();
        env.add(n);
      }
      it.fields.push_back(f);
    }
    ++at;
    return it;
  }

  Item counted(Item::Kind kind, int scalar, int less) {
    Item it;
    it.kind = kind;
    it.count = scalar;
    it.less = less;
    m_counts.insert(scalar);
    return it;
  }

  // The scalar that may say that so many of `run` lines with `k` values follow, -1 if none; one that counts nothing yet, if possible.
  int rows_from(const Scalars &env, Num k, Num run) const {
    for (const bool any : {false, true})
      for (int i = 0; i < env.size(); ++i)
        if (env[i] >= (k >= 2 ? 1 : 2) && env[i] <= run && (any || !m_counts.count(i)) && (env[i] > 1 || run == 1)) return i;
    return -1;
  }

  Item read_rows(const Line &first, size_t &at, const Scalars &env, int scalar, int less) {
    Item it = counted(Item::ROWS, scalar, less);
    const Num k = static_cast<Num>(first.size());
    it.columns = first.size();
    if (k > 3 || (k > 1 && scalar_of(env, k, true) >= 0)) it.width = scalar_of(env, k);
    if (it.width >= 0) m_counts.insert(it.width);
    it.fields.resize(it.width >= 0 ? 1 : first.size());
    for (size_t c = 0; c < it.fields.size(); ++c) {
      Num n;
      it.fields[c].word = !to_number(first[c], n);
    }
    at += static_cast<size_t>(env[scalar] - less);
    return it;
  }

  // "t", and then t inputs of one shape.
  bool read_repeats(const std::vector<Line> &lines) {
    Num t = 0;
    if (lines[0].size() != 1 || !to_number(lines[0][0], t) || t < 2 || static_cast<Num>(lines.size()) <= t) return false;
    for (size_t length = 1; length * static_cast<size_t>(t) <= lines.size() * 2 && length < lines.size(); ++length) {
      m_counts = {0};
      Scalars env;
      env.add(t);
      const std::vector<Line> first(lines.begin() + 1, lines.begin() + 1 + static_cast<std::ptrdiff_t>(length));
      Item repeat;
      repeat.kind = Item::REPEAT;
      repeat.count = 0;
      size_t at = 0;
      Scalars inner = inside_repeat();
      while (at < first.size()) repeat.body.push_back(read_item(first, at, inner));
      Item head;
      head.fields.resize(1);
      head.fields[0].scalar = 0;
      std::vector<Item> all = {head, repeat};
      at = 0;
      env = {};
      if (!match(all, lines, at, env, false) || at != lines.size()) continue;
      m_items = std::move(all);
      return true;
    }
    m_counts.clear();
    return false;
  }

  void learn(Field &f, const std::vector<std::string> &values, const Scalars &env) {
    if (f.word) {
      f.words.learn(values);
      for (int i = 0; i < env.size(); ++i) {
        bool &fits = f.long_as.emplace(i, true).first->second;
        for (const std::string &w : values) fits &= static_cast<Num>(w.size()) == env[i];
      }
      return;
    }
    Row v;
    for (const std::string &w : values)
      if (Num n; to_number(w, n)) v.push_back(n);
    f.numbers.learn(v);
    for (int i = 0; i < env.size(); ++i) {
      if (i == f.scalar) continue;
      bool &fits = f.within.emplace(i, true).first->second;
      for (const Num x : v) fits &= x >= 1 && x <= env[i];
    }
  }

  // Follows the shape through the lines; false where they do not fit. `learning`: notes what the values have in common.
  bool match(std::vector<Item> &items, const std::vector<Line> &lines, size_t &at, Scalars &env, bool learning) {
    for (Item &it : items) {
      bool fits = true;
      switch (it.kind) {
        case Item::REPEAT:
          for (Num k = 0; fits && k < env[it.count]; ++k) {
            Scalars inner = inside_repeat();
            fits = match(it.body, lines, at, inner, learning);
          }
          break;
        case Item::FIELDS: fits = match_fields(it, lines, at, env, learning); break;
        case Item::LIST: fits = match_list(it, lines, at, env, learning); break;
        case Item::ROWS: fits = match_rows(it, lines, at, env, learning); break;
      }
      if (!fits) return false;
    }
    return true;
  }

  bool match_fields(Item &it, const std::vector<Line> &lines, size_t &at, Scalars &env, bool learning) {
    if (at >= lines.size() || lines[at].size() != it.fields.size()) return false;
    for (size_t c = 0; c < it.fields.size(); ++c) {
      Field &f = it.fields[c];
      Num n = 0;
      if (!to_number(lines[at][c], n) && !f.word) return false;
      if (learning) learn(f, {lines[at][c]}, env);
      if (!f.word) env.set(f.scalar, n);
    }
    ++at;
    return true;
  }

  bool match_list(Item &it, const std::vector<Line> &lines, size_t &at, const Scalars &env, bool learning) {
    const Num n = env[it.count] - it.less;
    if (n == 0) return true;
    if (at >= lines.size() || static_cast<Num>(lines[at].size()) != n || (!it.fields[0].word && !plain(lines[at]))) return false;
    if (learning) learn(it.fields[0], lines[at], env);
    ++at;
    return true;
  }

  bool match_rows(Item &it, const std::vector<Line> &lines, size_t &at, const Scalars &env, bool learning) {
    const Num n = env[it.count] - it.less;
    if (n < 0) return false;
    const size_t width = it.width >= 0 ? static_cast<size_t>(std::max<Num>(0, env[it.width])) : it.columns;
    std::vector<Row> rows;
    std::vector<Line> columns(it.fields.size());   // of a grid one, for all its values
    for (Num r = 0; r < n; ++r, ++at) {
      if (at >= lines.size() || lines[at].size() != width) return false;
      Row row;
      for (size_t c = 0; c < width; ++c) {
        const size_t field = it.width >= 0 ? 0 : c;
        Num x = 0;
        if (!to_number(lines[at][c], x) && !it.fields[field].word) return false;
        row.push_back(x);
        columns[field].push_back(lines[at][c]);
      }
      rows.push_back(row);
    }
    if (!learning) return true;
    if (columns.size() == 1 && it.fields[0].word) it.fields[0].single += single_letters(columns[0]);
    for (size_t c = 0; c < columns.size(); ++c) learn(it.fields[c], columns[c], env);
    it.pairs.learn(rows);
    return true;
  }

  // The letters a grid has one of.
  static std::string single_letters(const Line &grid) {
    std::map<char, size_t> count;
    size_t cells = 0;
    for (const std::string &w : grid) {
      cells += w.size();
      for (const char c : w) ++count[c];
    }
    std::string out;
    if (cells >= 9 && count.size() > 2)
      for (const auto &[c, times] : count)
        if (times == 1) out += c;
    return out;
  }

  // Chooses among what held in the example.
  void settle(std::vector<Item> &items) {
    std::map<int, Field *> scalars;
    for (Item &it : items)
      if (it.kind == Item::FIELDS)
        for (Field &f : it.fields)
          if (f.scalar >= 0) scalars[f.scalar] = &f;
    for (Item &it : items) {
      if (it.kind == Item::REPEAT) settle(it.body);
      for (const int s : {it.count, it.width})
        if (s >= 0 && scalars.count(s)) scalars[s]->counts = true;
    }
    for (Item &it : items) {
      for (Field &f : it.fields) {
        f.numbers.largest = m_largest;
        for (const auto &[s, fits] : f.within)
          if (fits && f.bound < 0 && scalars.count(s)) f.bound = s;
        for (const auto &[s, fits] : f.long_as)
          if (fits && f.length < 0 && scalars.count(s)) f.length = s;
        if (f.length >= 0) scalars[f.length]->counts = true;
      }
      // Drawn into the grid afterwards.
      for (Field &f : it.fields)
        for (const char c : f.single) f.words.letters.erase(std::remove(f.words.letters.begin(), f.words.letters.end(), c), f.words.letters.end());
      it.is_pairs = it.kind == Item::ROWS && it.width < 0 && it.columns >= 2 && !it.fields[0].word && !it.fields[1].word &&
                    it.fields[0].bound >= 0 && it.fields[0].bound == it.fields[1].bound;
      if (!it.is_pairs) continue;
      scalars[it.fields[0].bound]->counts = true;   // vertices: answers make lists of that length
      if (!it.less && scalars.count(it.count) && it.count != it.fields[0].bound) scalars[it.count]->edges = &it;
    }
  }

  template <typename T, typename Text> static std::string joined(const std::vector<T> &v, Text text) {
    std::string out;
    for (const T &x : v) out += (out.empty() ? "" : " ") + text(x);
    return out;
  }

  // What the values of a field are between, if the example shows it: a vertex and the number of vertices, say.
  static std::optional<Range> bound_of(const Field &f, const Scalars &env) {
    if (f.bound < 0 || env[f.bound] < 1) return std::nullopt;
    return Range{1, env[f.bound]};
  }

  static std::string value(Rng &rng, const Field &f, const Scalars &env, int size) {
    if (!f.word) return std::to_string(f.numbers.make(rng, 1, size + 2, true, bound_of(f, env))[0]);
    const bool one_letter = f.words.lengths == std::set<size_t>{1};
    return f.words.make(rng, f.length >= 0 ? static_cast<size_t>(env[f.length]) : one_letter ? 1 : static_cast<size_t>(pick(rng, 1, size)));
  }

  void print(Rng &rng, const std::vector<Item> &items, Scalars &env, int size, bool loose, std::string &out) const {
    // "t", and then t inputs. One at a time: easier to follow.
    const int tests = items.size() == 2 && items[1].kind == Item::REPEAT ? items[1].count : -1;
    for (const Item &it : items) {
      switch (it.kind) {
        case Item::REPEAT:
          for (Num k = 0; k < env[it.count]; ++k) {
            Scalars inner = inside_repeat();
            print(rng, it.body, inner, size, loose, out);
          }
          break;
        case Item::FIELDS:
          out += joined(it.fields, [&](const Field &f) { return f.scalar < 0 ? value(rng, f, env, size) : std::to_string(scalar(rng, f, env, size, f.scalar == tests)); }) + "\n";
          break;
        case Item::LIST: print_list(rng, it, env, size, loose, out); break;
        case Item::ROWS: print_rows(rng, it, env, size, out); break;
      }
    }
  }

  static Num scalar(Rng &rng, const Field &f, Scalars &env, int size, bool tests) {
    Num n = 1;
    if (!tests) {
      if (f.counts) n = pick(rng, 1, size);
      else (void)to_number(value(rng, f, env, size), n);
    }
    if (f.edges) n = std::min(n, std::max<Num>(0, f.edges->pairs.most(env[f.edges->fields[0].bound])));
    env.set(f.scalar, n);
    return n;
  }

  static size_t count_of(const Item &it, const Scalars &env) { return static_cast<size_t>(std::max<Num>(0, env[it.count] - it.less)); }

  static std::string values(Rng &rng, const Field &f, const Scalars &env, size_t n, int size) {
    std::string out;
    for (size_t i = 0; i < n; ++i) out += (i ? " " : "") + value(rng, f, env, size);
    return out;
  }

  static void print_list(Rng &rng, const Item &it, const Scalars &env, int size, bool loose, std::string &out) {
    const Field &f = it.fields[0];
    const size_t n = count_of(it, env);
    if (f.word) out += values(rng, f, env, n, size) + "\n";
    else   // between bounds: a permutation, say
      out += joined(f.numbers.make(rng, n, size, loose, loose ? std::nullopt : bound_of(f, env)), [](Num x) { return std::to_string(x); }) + "\n";
  }

  void print_rows(Rng &rng, const Item &it, const Scalars &env, int size, std::string &out) const {
    const size_t n = count_of(it, env), from = out.size();
    if (it.width >= 0) {
      for (size_t r = 0; r < n; ++r) out += values(rng, it.fields[0], env, static_cast<size_t>(env[it.width]), size) + "\n";
      return;
    }
    std::vector<std::pair<Num, Num>> pairs;
    if (it.is_pairs) {
      const int vertices = it.fields[0].bound;
      pairs = it.pairs.make(rng, 1, env[vertices], n, it.less == 1 && vertices == it.count);
      pairs.resize(std::max(n, pairs.size()), {1, 1});
    }
    for (size_t r = 0; r < n; ++r) {
      std::string line = it.is_pairs ? std::to_string(pairs[r].first) + " " + std::to_string(pairs[r].second) : "";
      Num first = 0, x = 0;
      for (size_t c = it.is_pairs ? 2 : 0; c < it.fields.size(); ++c) {
        std::string text = value(rng, it.fields[c], env, size);
        if (c == 0) (void)to_number(text, first);
        if (c == 1 && it.pairs.ordered && !it.fields[0].word && to_number(text, x) && x < first) text = std::to_string(first + (it.pairs.no_loops ? 1 : 0));
        line += (line.empty() ? "" : " ") + text;
      }
      out += line + "\n";
    }
    if (it.fields.size() == 1) place(rng, it.fields[0].single, from, out);
  }

  // Puts each of these letters somewhere into the grid that begins at `from`.
  void place(Rng &rng, const std::string &letters, size_t from, std::string &out) const {
    if (letters.empty()) return;
    std::vector<size_t> cells;
    for (size_t i = from; i < out.size(); ++i)
      if (out[i] != '\n') cells.push_back(i);
    std::shuffle(cells.begin(), cells.end(), rng);
    m_too_small |= cells.size() < letters.size();
    for (size_t i = 0; i < std::min(letters.size(), cells.size()); ++i) out[cells[i]] = letters[i];
  }

  std::vector<Item> m_items;
  std::set<int> m_counts;   // scalars that say how many of something follow, while the shape is read
  long long m_largest;
  mutable bool m_too_small = false;   // the grid had no room for its single letters
};

}  // namespace

std::unique_ptr<InputMaker> like_stdin(const std::string &example, long long largest, std::string &error) {
  error.clear();
  auto out = std::make_unique<Lines>(example, largest, error);
  return error.empty() ? std::move(out) : nullptr;
}

}  // namespace crix::check
