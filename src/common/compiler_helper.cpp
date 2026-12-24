#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include <cstdio>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

void CompiledTarget::cleanup() {
  if (is_temporary && !binary_path.empty()) {
    crix::remove_temp_file(binary_path);
    binary_path.clear();
  }
}

// The Python that has debugpy: a .venv where crix was started, or crix's own.
std::string python_program() {
  for (const std::string &venv : {std::string(".venv"), crix::exe_dir() + "/../.venv"}) {
    std::error_code ec;
    for (const auto &lib : std::filesystem::directory_iterator(venv + "/lib", ec))
      if (std::filesystem::exists(lib.path() / "site-packages" / "debugpy", ec)) return venv + "/bin/python";
  }
  return "python3";
}

// "" if Python can read the file, else where and why not, as compilers say it.
static std::string python_errors(const std::string &path) {
  crix::PipedChild py = crix::spawn_piped({python_program(), "-I", "-S", "-c",
      "import sys\n"
      "p = sys.argv[1]\n"
      "try: compile(open(p, 'rb').read(), p, 'exec')\n"
      "except SyntaxError as e: print(f'{p}:{e.lineno or 0}: {type(e).__name__}: {e.msg}\\n{(e.text or \"\").rstrip()}')\n"
      "except ValueError as e: print(e)\n", path}, true);
  std::string out;
  char buf[4096];
  for (ssize_t n; py.ok() && (n = read(py.stdout_fd, buf, sizeof buf)) > 0;) out.append(buf, static_cast<size_t>(n));
  crix::kill_and_reap(py);
  return out;
}

CompiledTarget prepare_target(const std::string &input_path) {
  CompiledTarget target;
  target.source_path = input_path;

  // Check if input_path exists
  struct stat st;
  if (stat(input_path.c_str(), &st) != 0) {
    target.success = false;
    target.error_message = "File does not exist: " + input_path;
    return target;
  }

  const crix::SourceLanguage lang = crix::language_from_path(input_path);

  // Python is not compiled, but a syntax error is reported here, as for the others
  if (lang == crix::SourceLanguage::PYTHON) {
    if (const std::string errors = python_errors(input_path); !errors.empty()) {
      target.error_message = "Compilation failed:\n" + errors;
      return target;
    }
    target.binary_path = input_path;
    target.is_temporary = false;
    target.success = true;
    return target;
  }

  const std::string out_bin = crix::make_temp_file("crix_bin_");
  if (out_bin.empty()) {
    target.error_message = "Failed to create temporary file for compilation.";
    return target;
  }
  std::string cmd;
  switch (lang) {
    case crix::SourceLanguage::CPP:
      cmd = "clang++ -std=c++20 -g -O0 -fno-omit-frame-pointer \"" + input_path + "\" -o \"" + out_bin + "\"";
      break;
    case crix::SourceLanguage::RUST:
      cmd = "rustc --edition 2021 -g \"" + input_path + "\" -o \"" + out_bin + "\"";
      break;
    case crix::SourceLanguage::GO:
      cmd = "go build -gcflags=\"all=-N -l\" -o \"" + out_bin + "\" \"" + input_path + "\"";
      break;
    default:
      cmd = "clang -g -O0 -fno-omit-frame-pointer \"" + input_path + "\" -o \"" + out_bin + "\" -lm";
      break;
  }
  cmd += " 2>&1";

  FILE *pipe = popen(cmd.c_str(), "r");
  if (!pipe) {
    target.success = false;
    target.error_message = "Failed to run compiler: " + cmd;
    crix::remove_temp_file(out_bin);
    return target;
  }

  char buf[256];
  std::string output;
  while (fgets(buf, sizeof(buf), pipe)) {
    output += buf;
  }
  int code = pclose(pipe);

  if (code != 0) {
    target.success = false;
    target.error_message = "Compilation failed:\n" + output;
    crix::remove_temp_file(out_bin);
    return target;
  }

  target.binary_path = out_bin;
  target.is_temporary = true;
  target.success = true;
  return target;
}

std::string detect_dap_adapter(const std::string &source_path) {
  return crix::default_dap_adapter(crix::language_from_path(source_path));
}
