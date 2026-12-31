#ifndef CRIX_PATTERNS_H
#define CRIX_PATTERNS_H

// What the values of an example have in common, and new values like them. Used by the input makers only.

#include "check/input_maker.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace crix::check {

using Num = long long;
using Row = std::vector<Num>;
using Range = std::pair<Num, Num>;   // both ends are in it

Num pick(Rng &rng, Num lo, Num hi);
bool chance(Rng &rng, int percent);
template <typename T> const T &one_of(Rng &rng, const std::vector<T> &v) { return v[static_cast<size_t>(pick(rng, 0, static_cast<Num>(v.size()) - 1))]; }

// Of a list of numbers, over all its lists in the example.
struct Numbers {
  Num lo = 0, hi = 0;
  Num largest = 0;   // what the problem may allow, though the example has none; 0 = keep to the example
  bool ascending = true, descending = true, distinct = true;

  void learn(const Row &v);
  // Small ones are easier to follow; `far`: as large as they may be.
  Range range(int size, bool far) const;
  Row make(Rng &rng, size_t n, int size, bool loose, const std::optional<Range> &within = {}) const;

private:
  bool any = false;
};

// Of words: which characters, and whether all have one length.
struct Words {
  std::string letters;
  std::set<size_t> lengths;
  bool distinct = true, ascending = true;

  void learn(const std::vector<std::string> &v);
  std::string make(Rng &rng, size_t n) const;
};

// Of pairs of vertices or of ends: what holds for the first two numbers of every row.
struct Pairs {
  bool no_loops = true, distinct = true, ordered = true;

  void learn(const std::vector<Row> &rows);
  // `n` vertices from `first` on, `m` pairs, or a tree's.
  std::vector<std::pair<Num, Num>> make(Rng &rng, Num first, Num n, size_t m, bool tree) const;
  // How many of them there can be.
  Num most(Num n) const;
};

}  // namespace crix::check

#endif  // CRIX_PATTERNS_H
