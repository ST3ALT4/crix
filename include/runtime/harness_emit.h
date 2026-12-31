#pragma once
#include "runtime/harness_code.h"

#include <json/json.h>

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// Writing the program around an answer. Used by the harness generator only.
namespace crix::harness {

// A parameter of the entry function and the example input that fills it.
struct Bound {
  Param param;
  const TestInput* input = nullptr;
  Json::Value value;
  int cycle = -1;        // of a list: its last node points back to this position
  std::string node_of;   // "p = 5": the node with that value in this tree
};

// A value that is not one of its parameter's type.
struct Misfit : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// The entry function and what to call it with.
struct Call {
  FuncSig function;
  std::vector<Bound> args;
};

// Names of parameters that take a tree: by their type or, in Python without types, by the docstring and use.
std::set<std::string> tree_parameters(const std::string& code, crix::SourceLanguage lang);

// The harness's source text, "" with `error` set when a parameter's type is not
// supported. `blank` is the answer after blank_comments(). Throws Misfit when a
// value does not fit its parameter.
std::string emit_harness(const HarnessSpec& spec, const std::string& blank, const Call& call, std::string& error);

// One program for all the calls: `program 3` makes calls[3] and prints what the function
// returns, or its first argument if it returns nothing, as LeetCode writes it after OUTPUT_MARK.
std::string emit_batch(const HarnessSpec& spec, const std::string& blank, const std::vector<Call>& calls, std::string& error);

}  // namespace crix::harness
