#include "check/patterns.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <numeric>

namespace crix::check {

Num pick(Rng &rng, Num lo, Num hi) { return lo >= hi ? lo : std::uniform_int_distribution<Num>(lo, hi)(rng); }
bool chance(Rng &rng, int percent) { return pick(rng, 1, 100) <= percent; }

template <typename T> static bool all_distinct(const std::vector<T> &v) { return std::set<T>(v.begin(), v.end()).size() == v.size(); }

void Numbers::learn(const Row &v) {
  for (const Num x : v) {
    lo = any ? std::min(lo, x) : x;
    hi = any ? std::max(hi, x) : x;
    any = true;
  }
  if (v.size() < 2) return;
  ascending &= std::is_sorted(v.begin(), v.end());
  descending &= std::is_sorted(v.rbegin(), v.rend());
  distinct &= all_distinct(v);
}

Range Numbers::range(int size, bool far) const {
  Num a = lo > 0 ? 1 : lo == 0 ? 0 : std::max<Num>(far ? lo : -size - 1, lo);
  Num b = far ? std::max(hi, largest) : std::min<Num>(hi, size + 2);
  if (far && largest && lo < 0) a = -largest;
  return {a, std::max(a, b)};
}

Row Numbers::make(Rng &rng, size_t n, int size, bool loose, const std::optional<Range> &within) const {
  const bool far = !within && chance(rng, largest ? 30 : 10);
  auto [a, b] = within ? *within : range(size, far);
  const bool differ = distinct && !loose;
  if (differ && !within) b = std::max<Num>(b, a + static_cast<Num>(n) + 1);
  Row v;
  std::set<Num> have;
  for (int tries = 0; v.size() < n && tries < 2000; ++tries) {
    const Num x = far && chance(rng, 50) ? pick(rng, b - std::min<Num>(b - a, 3), b) : pick(rng, a, b);
    if (differ && b - a + 1 >= static_cast<Num>(n) && !have.insert(x).second) continue;
    v.push_back(x);
  }
  while (v.size() < n) v.push_back(a);
  if (ascending && !loose) std::sort(v.begin(), v.end());
  else if (descending && !loose) std::sort(v.rbegin(), v.rend());
  return v;
}

void Words::learn(const std::vector<std::string> &v) {
  for (const std::string &w : v) {
    lengths.insert(w.size());
    for (const char c : w)
      if (letters.find(c) == std::string::npos) letters += c;
  }
  distinct &= all_distinct(v);
  ascending &= std::is_sorted(v.begin(), v.end());
}

std::string Words::make(Rng &rng, size_t n) const {
  std::string some = letters;
  // Few different letters: they then meet again. All signs of a language of brackets are needed.
  const bool text = std::all_of(some.begin(), some.end(), [](unsigned char c) { return std::isalpha(c); });
  std::shuffle(some.begin(), some.end(), rng);
  if (text && some.size() > 3) some.resize(static_cast<size_t>(pick(rng, 2, 3)));
  std::string w;
  while (w.size() < n && !some.empty()) {
    const char c = some[static_cast<size_t>(pick(rng, 0, static_cast<Num>(some.size()) - 1))];
    if (c == ' ' && some.size() > 1 && (w.empty() || w.back() == ' ' || w.size() + 1 == n)) continue;
    w += c;
  }
  return w;
}

void Pairs::learn(const std::vector<Row> &rows) {
  std::set<std::pair<Num, Num>> have;
  for (const Row &r : rows) {
    if (r.size() < 2) return;
    no_loops &= r[0] != r[1];
    ordered &= r[0] <= r[1];
    distinct &= have.insert(std::minmax(r[0], r[1])).second;
  }
}

std::vector<std::pair<Num, Num>> Pairs::make(Rng &rng, Num first, Num n, size_t m, bool tree) const {
  std::vector<std::pair<Num, Num>> out;
  std::set<std::pair<Num, Num>> have;
  Row names(static_cast<size_t>(std::max<Num>(n, 0)));
  std::iota(names.begin(), names.end(), first);
  if (tree && !ordered) std::shuffle(names.begin(), names.end(), rng);
  for (int tries = 0; out.size() < m && tries < 3000; ++tries) {
    const size_t k = out.size() + 1;
    Num a, b;
    if (tree) {
      if (k >= names.size()) break;
      a = names[static_cast<size_t>(pick(rng, 0, static_cast<Num>(k) - 1))];
      b = names[k];
      if (!ordered && chance(rng, 50)) std::swap(a, b);
    } else {
      a = pick(rng, first, first + n - 1);
      b = pick(rng, first, first + n - 1);
      if (ordered && a > b) std::swap(a, b);
      if (no_loops && a == b && n > 1) continue;
      if (distinct && n > 1 && !have.insert(std::minmax(a, b)).second && tries < 2000) continue;
    }
    out.push_back({a, b});
  }
  return out;
}

Num Pairs::most(Num n) const {
  return distinct ? n * (n - 1) / 2 + (no_loops ? 0 : n) : INT32_MAX;
}

}  // namespace crix::check
