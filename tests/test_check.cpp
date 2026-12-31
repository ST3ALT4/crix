// What crix --doctor says.
#include "check.h"
#include "common/doctor.h"
#include "crix_process.h"
#include "runtime/harness_code.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <thread>

namespace {

// The VS Code extension puts the lines with "  $ " into a terminal.
int test_doctor() {
  std::ostringstream out;
  const bool ready = crix::print_doctor(out, {}, "python");
  CHECK(out.str().find("Python") != std::string::npos && (ready || !crix::sandbox_problem().empty() || out.str().find("\n  $ ") != std::string::npos));
  return 0;
}

}  // namespace

int run_check_tests() {
  if (test_doctor()) return 1;
  std::cout << "[Test] All check tests passed\n";
  return 0;
}
