#ifndef CRIX_INPUT_MAKER_H
#define CRIX_INPUT_MAKER_H

// New inputs that look like a given one: the search for an input on which an answer
// fails (check/checker.h) tries them. What is allowed is known only from the example,
// so what holds there is kept: lengths that are equal or given by a number, vertices
// between 1 and n, no loops, rows of one length, a search tree. Sorted or distinct
// values, and values no larger than n, may be a coincidence: `loose` inputs drop that.

#include "runtime/harness_generator.h"

#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace crix::check {

using Rng = std::mt19937;

class InputMaker {
public:
  virtual ~InputMaker() = default;
  // About `size` values in each list. The text as the example was given.
  virtual std::string make(Rng &rng, int size, bool loose) const = 0;
};

// Numbers go up to those of the example, and now and then up to `largest` if it is not 0.
// Null with `error` set when the example's shape cannot be read.
std::unique_ptr<InputMaker> like_arguments(const std::vector<TestInput> &example, const std::set<std::string> &trees,
                                           long long largest, std::string &error);
std::unique_ptr<InputMaker> like_stdin(const std::string &example, long long largest, std::string &error);

}  // namespace crix::check

#endif  // CRIX_INPUT_MAKER_H
