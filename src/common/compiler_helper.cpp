#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include <chrono>
#include <filesystem>
#include <sys/stat.h>
#include <utility>

constexpr std::chrono::seconds COMPILE_LIMIT{60};

// The Python that has debugpy: crix's own .venv, or the one on $PATH. Not a .venv
// where crix was started: that folder may be somebody else's.
std::string python_program() {
  if (!bundled_python().empty()) return "python3";
  std::error_code ec;
  for (const std::string &venv : python_venvs())
    for (const auto &lib : std::filesystem::directory_iterator(venv + "/lib", ec))
      if (std::filesystem::exists(lib.path() / "site-packages" / "debugpy", ec)) return venv + "/bin/python";
  return "python3";
}

std::vector<std::string> python_venvs() {
  const char *home = std::getenv("HOME");
  return {crix::exe_dir() + "/../.venv", std::string(home ? home : "") + "/.crix-python"};
}

std::string bundled_python() {
  std::error_code ec;
  const std::string dir = crix::exe_dir() + "/../python";
  return std::filesystem::exists(dir + "/debugpy", ec) ? dir : "";
}

// "" if Python can read the file, else where and why not, as compilers say it.
static std::string python_errors(const std::string &path) {
  crix::Subprocess py = crix::Subprocess::spawn({python_program(), "-I", "-S", "-c",
      "import sys\n"
      "p = sys.argv[1]\n"
      "try: compile(open(p, 'rb').read(), p, 'exec')\n"
      "except SyntaxError as e: print(f'{p}:{e.lineno or 0}: {type(e).__name__}: {e.msg}\\n{(e.text or \"\").rstrip()}')\n"
      "except ValueError as e: print(e)\n", path}, true);
  return py.read_all();
}

// Included before a C or C++ program, whose own lines keep their numbers.
constexpr const char *UNBUFFERED_C =
    "#include <stdio.h>\n"
    "__attribute__((constructor)) static void crix_h_unbuffered(void) { setvbuf(stdout, NULL, _IONBF, 0); }\n";
constexpr const char *UNBUFFERED_CPP =
    "#include <iostream>\n#include <cstdio>\n"
    "__attribute__((constructor)) static void crix_h_unbuffered() { setvbuf(stdout, nullptr, _IONBF, 0); }\n"
    "static const bool crix_h_cout = (std::cout << std::unitbuf, true);\n";

CompiledTarget prepare_target(const std::string &input_path, Build how) {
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
    target.success = true;
    return target;
  }

  auto build = std::make_unique<crix::TempDir>("crix_bin_");   // rustc leaves its own files next to the binary
  if (!*build) {
    target.error_message = "Failed to create temporary folder for compilation.";
    return target;
  }
  const std::string out_bin = build->path() + "/answer";
  std::string cmd, flags = "-g -O0 -fno-omit-frame-pointer";
  const bool c_like = lang != crix::SourceLanguage::RUST && lang != crix::SourceLanguage::GO;
  target.sanitized = c_like && how == Build::CHECKED;
  if (target.sanitized) flags = "-g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -D_GLIBCXX_ASSERTIONS";
  if (c_like && how == Build::UNBUFFERED) {
    const std::string header = "crix_unbuffered.h";
    build->write(header, lang == crix::SourceLanguage::CPP ? UNBUFFERED_CPP : UNBUFFERED_C);
    flags += " -include \"" + build->path() + "/" + header + "\"";
  }
  switch (lang) {
    case crix::SourceLanguage::CPP:
      cmd = "clang++ -std=c++20 " + flags + " \"" + input_path + "\" -o \"" + out_bin + "\"";
      break;
    case crix::SourceLanguage::RUST:
      cmd = std::string("rustc --crate-name ") + RUST_CRATE + " --edition 2021 -g \"" + input_path + "\" -o \"" + out_bin + "\"";
      break;
    case crix::SourceLanguage::GO:
      cmd = "go build -gcflags=\"all=-N -l\" -o \"" + out_bin + "\" \"" + input_path + "\"";
      break;
    default:
      cmd = "clang " + flags + " \"" + input_path + "\" -o \"" + out_bin + "\" -lm";
      break;
  }
  // TMPDIR: its intermediate files go into the same folder.
  crix::Subprocess compiler = crix::Subprocess::spawn_shell("TMPDIR=\"" + build->path() + "\" " + cmd);
  if (!compiler.ok()) {
    target.error_message = "Failed to run compiler: " + cmd;
    return target;
  }
  compiler.close_stdin();
  std::string output;
  if (!compiler.read_all(output, COMPILE_LIMIT)) {
    compiler.kill();
    target.error_message = "Compilation failed:\nThe compiler was stopped after " + std::to_string(COMPILE_LIMIT.count()) + " seconds.";
    return target;
  }
  const int code = compiler.wait();

  if (code != 0 && target.sanitized && output.find("libclang_rt") != std::string::npos) return prepare_target(input_path);
  if (code != 0) {
    target.sanitized = false;
    target.success = false;
    target.error_message = "Compilation failed:\n" + output;
    return target;
  }

  target.binary_path = out_bin;
  target.build = std::move(build);
  target.success = true;
  return target;
}

std::string detect_dap_adapter(const std::string &source_path) {
  return crix::default_dap_adapter(crix::language_from_path(source_path));
}
