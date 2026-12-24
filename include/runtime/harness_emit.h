#pragma once
#include "runtime/harness_code.h"

#include <json/json.h>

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

// The harness's source text, "" with `error` set when a parameter's type is not
// supported. `blank` is the answer after blank_comments(). Throws Misfit when a
// value does not fit its parameter.
std::string emit_harness(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                         const std::vector<Bound>& args, std::string& error);

}  // namespace crix::harness
