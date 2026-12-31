#ifndef CRIX_CHECKER_H
#define CRIX_CHECKER_H

// Why does this answer fail? Runs it on many small inputs, without a debugger, until
// it crashes, does not end, or gives another output than a reference: a slow answer
// that is surely right. The failing input can then be traced step by step.

#include "common/trace_model.h"
#include "runtime/answer_lines.h"
#include "runtime/harness_generator.h"

#include <optional>
#include <string>

namespace crix::check {

struct Task {
  HarnessSpec answer;                    // with the example: its inputs, or its stdin
  std::optional<HarnessSpec> reference;
  std::optional<HarnessSpec> generator;  // a program: reads "seed size", prints an input
  std::optional<std::string> expected;   // for the example
  bool any_order = false;                // the outputs' values may come in any order
  bool strict = false;                   // only inputs as regular as the example, that have an answer
  int seconds = 12;                      // to search for, compiling not counted
};

struct Finding {
  enum How { WRONG, CRASH, ENDLESS };
  bool found = false;
  How how = WRONG;
  bool example = false;       // it fails on the example already
  HarnessSpec answer;         // the task's; with the failing input if there is one
  std::string expected, got;  // of WRONG
  std::string reason;         // of the others; also undefined arithmetic behind a wrong output
  int line = 0;               // where in the answer; 0 = not known
  std::string passes;         // the most similar input that works; "" = none seen
  bool compared = false;      // with a reference or an expected output, not only for crashes
  std::string doubt;          // why the problem may rule this input out
  int tried = 0;              // inputs run
  std::string note;           // what the search could not do
  std::string error;          // the search did not run: what is missing or does not compile
};

const char *how_name(Finding::How how);

Finding find_failure(const Task &task);

// The step of the traced failing run to look at first.
// `lines`: of the answer in what was traced.
size_t step_of(const Finding &f, const ExecutionTrace &trace, const AnswerLines &lines);

// Whether two outputs say the same: spaces, and the last digits of fractions, do not matter.
bool same_output(const std::string &a, const std::string &b, bool any_order);

// What a crashed program printed on stderr, in a few words. `line` = the last line of
// `source` in it, 0 if none.
std::string crash_reason(const std::string &err, const std::string &source, int &line);

}  // namespace crix::check

#endif  // CRIX_CHECKER_H
