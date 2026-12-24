#pragma once
#include "runtime/harness_code.h"

#include <json/json.h>

#include <string>
#include <vector>

// Writing the program around an answer. Used by the harness generator only.
namespace crix::harness {

// A parameter of the entry function and the example input that fills it.
struct Bound {
  Param param;
  const TestInput* input = nullptr;
  Json::Value value;
};

// The harness's source text, "" with `error` set when a parameter's type is not
// supported. `blank` is the answer after blank_comments(). Throws Json::Exception
// when a value does not fit its parameter.
std::string emit_harness(const HarnessSpec& spec, const std::string& blank, const FuncSig& f,
                         const std::vector<Bound>& args, std::string& error);

}  // namespace crix::harness
