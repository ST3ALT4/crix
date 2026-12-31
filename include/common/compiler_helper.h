#ifndef COMPILER_HELPER_H
#define COMPILER_HELPER_H

#include "common/temp_files.h"

#include <memory>
#include <string>
#include <vector>

// The crate of every Rust answer: debuggers put it into type names, which must
// not change from run to run (the render-plan model reads them).
inline constexpr const char *RUST_CRATE = "crix_answer";

// A program ready to run. A compiled binary is deleted with it.
struct CompiledTarget {
  std::string binary_path;   // for Python, the source itself
  std::string source_path;
  bool success = false;
  bool sanitized = false;    // built with the checks of Build::CHECKED
  std::string error_message;
  std::unique_ptr<crix::TempDir> build;   // where the compiler works, if there is one
};

enum class Build {
  PLAIN,
  UNBUFFERED,   // C and C++: everything printed goes out at once
  // To run, not to debug: C and C++ stop at bad memory accesses and report undefined
  // arithmetic. Without these checks if clang's library for them is not installed.
  CHECKED,
};

CompiledTarget prepare_target(const std::string &input_path, Build how = Build::PLAIN);

// The Python that has debugpy, else "python3".
std::string python_program();
// The folders where it may be: crix's own .venv, and the one the doctor tells to make.
std::vector<std::string> python_venvs();
// The folder with the debugpy that a packaged crix brings along; "" if it does not.
std::string bundled_python();

std::string detect_dap_adapter(const std::string &source_path);

#endif // COMPILER_HELPER_H
