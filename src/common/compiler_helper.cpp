#include "common/compiler_helper.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

static bool is_elf_file(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f.is_open())
    return false;
  char magic[4] = {0};
  f.read(magic, 4);
  return (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' &&
          magic[3] == 'F');
}

static bool ends_with(const std::string &str, const std::string &suffix) {
  if (str.length() < suffix.length())
    return false;
  return str.compare(str.length() - suffix.length(), suffix.length(), suffix) ==
         0;
}

void CompiledTarget::cleanup() {
  if (is_temporary && !binary_path.empty()) {
    unlink(binary_path.c_str());
    binary_path.clear();
  }
}

CompiledTarget
prepare_target(const std::string &input_path,
               const std::vector<std::string> &extra_compile_flags) {
  CompiledTarget target;
  target.source_path = input_path;

  // Check if input_path exists
  struct stat st;
  if (stat(input_path.c_str(), &st) != 0) {
    target.success = false;
    target.error_message = "File does not exist: " + input_path;
    return target;
  }

  // If already an ELF binary
  if (is_elf_file(input_path)) {
    target.binary_path = input_path;
    target.is_temporary = false;
    target.success = true;
    return target;
  }

  // Interpreted scripts (Python) do not require compilation
  if (ends_with(input_path, ".py")) {
    target.binary_path = input_path;
    target.is_temporary = false;
    target.success = true;
    return target;
  }

  char temp_template[] = "/tmp/crix_bin_XXXXXX";
  int fd = mkstemp(temp_template);
  if (fd < 0) {
    target.success = false;
    target.error_message = "Failed to create temporary file for compilation.";
    return target;
  }
  close(fd);

  std::string out_bin = temp_template;
  std::string cmd;
  if (ends_with(input_path, ".c")) {
    cmd = "clang -g -O0 -fno-omit-frame-pointer \"" + input_path + "\" -o \"" + out_bin + "\"";
  } else if (ends_with(input_path, ".cpp") || ends_with(input_path, ".cc") ||
             ends_with(input_path, ".cxx")) {
    cmd = "clang++ -g -O0 -fno-omit-frame-pointer \"" + input_path + "\" -o \"" + out_bin + "\"";
  } else if (ends_with(input_path, ".rs")) {
    cmd = "rustc -g \"" + input_path + "\" -o \"" + out_bin + "\"";
  } else if (ends_with(input_path, ".go")) {
    cmd = "go build -gcflags=\"all=-N -l\" -o \"" + out_bin + "\" \"" + input_path + "\"";
  } else if (ends_with(input_path, ".java")) {
    std::string class_dir = out_bin + "_classes";
    std::string mkdir_cmd = "mkdir -p \"" + class_dir + "\"";
    (void)system(mkdir_cmd.c_str());
    cmd = "javac -g -d \"" + class_dir + "\" \"" + input_path + "\"";
    out_bin = class_dir;
  } else {
    cmd = "clang -g -O0 -fno-omit-frame-pointer \"" + input_path + "\" -o \"" + out_bin + "\"";
  }
  for (const auto &flag : extra_compile_flags) {
    cmd += " " + flag;
  }
  cmd += " 2>&1";

  FILE *pipe = popen(cmd.c_str(), "r");
  if (!pipe) {
    target.success = false;
    target.error_message = "Failed to run compiler: " + cmd;
    unlink(out_bin.c_str());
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
    unlink(out_bin.c_str());
    return target;
  }

  target.binary_path = out_bin;
  target.is_temporary = true;
  target.success = true;
  return target;
}

static bool command_exists(const char *cmd) {
  std::string probe = std::string("command -v ") + cmd + " >/dev/null 2>&1";
  return system(probe.c_str()) == 0;
}

std::string detect_dap_adapter(const std::string &source_path) {
  if (ends_with(source_path, ".py")) {
    return "debugpy";
  }
  if (ends_with(source_path, ".go")) {
    if (command_exists("dlv")) return "dlv-dap";
    return "lldb-dap";
  }
  if (ends_with(source_path, ".java")) {
    return "java-debug";
  }
  return "lldb-dap";
}
