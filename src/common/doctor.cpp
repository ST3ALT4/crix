#include "common/doctor.h"

#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/sandbox.h"
#include "common/subprocess.h"
#include "common/value_utils.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <unistd.h>
#include <vector>

namespace crix {

namespace fs = std::filesystem;

void extend_path() {
  const char *old = std::getenv("PATH");
  std::string path = old && *old ? old : "/usr/local/bin:/usr/bin:/bin";
  std::vector<std::string> more;
  if (const char *home = std::getenv("HOME"); home && *home == '/')
    for (const char *dir : {"/.cargo/bin", "/go/bin", "/.local/bin"}) more.push_back(std::string(home) + dir);
  for (const char *dir : {"/usr/local/go/bin", "/opt/homebrew/bin", "/opt/homebrew/opt/llvm/bin", "/usr/local/opt/llvm/bin"}) more.push_back(dir);
  for (int version = 30; version >= 14; --version) more.push_back("/usr/lib/llvm-" + std::to_string(version) + "/bin");   // the newest first
  std::error_code ec;
  for (const std::string &dir : more)
    if (fs::is_directory(dir, ec) && (":" + path + ":").find(":" + dir + ":") == std::string::npos) path += ":" + dir;
  setenv("PATH", path.c_str(), 1);
}

namespace {

enum class System { APT, DNF, PACMAN, BREW, OTHER };

System system_kind() {
#ifdef __APPLE__
  return System::BREW;
#else
  return program_exists("apt-get") ? System::APT : program_exists("dnf") ? System::DNF : program_exists("pacman") ? System::PACMAN : System::OTHER;
#endif
}

// A tool CRIX needs, and how to get it: a package of the system, or a command.
struct Tool {
  const char *name;
  const char *apt, *dnf, *pacman, *brew;   // "" = `command`
  const char *command = "";
};

constexpr const char *XCODE = "xcode-select --install";

constexpr Tool TOOLS[] = {
    {"bwrap", "bubblewrap", "bubblewrap", "bubblewrap", ""},
    {"clang", "clang", "clang", "clang", "", XCODE},
    {"clangd", "clangd", "clang-tools-extra", "clang", "", XCODE},
    {"lldb-dap", "lldb", "lldb", "lldb", "", XCODE},
    {"python3", "python3", "python3", "python", "", XCODE},
    {"rustc", "rustc", "rustc", "rust", "rust"},
    {"go", "golang-go", "golang", "go", "go"},
    {"debugpy", "", "", "", "", "python3 -m venv ~/.crix-python && ~/.crix-python/bin/pip install debugpy"},
    {"dlv", "delve", "delve", "delve", "delve", "go install github.com/go-delve/delve/cmd/dlv@latest"},
    {"rust-analyzer", "", "", "", "", "rustup component add rust-analyzer"},
};

const Tool &tool_named(const std::string &name) {
  return *std::find_if(std::begin(TOOLS), std::end(TOOLS), [&](const Tool &t) { return t.name == name; });
}

// Ubuntu's debuggers have their version in the name, and Rust needs 20 or newer.
std::string newest_lldb() {
  const std::string found = Subprocess::spawn({"apt-cache", "search", "--names-only", "^lldb-(18|19|20|21)$"}, true).read_all();
  for (const char *name : {"lldb-21", "lldb-20", "lldb-19", "lldb-18"})
    if (found.find(name) != std::string::npos) return name;
  std::string system;   // a new system has no list of packages yet
  return read_text_file("/etc/os-release", system) && system.find("VERSION_ID=\"24.04\"") != std::string::npos ? "lldb-20" : "lldb";
}

// The system's Go goes with the system's debugger; for another Go, Go builds the debugger.
bool own_go() {
  return program_exists("go") && !program_exists("/usr/bin/go") && !program_exists("/opt/homebrew/bin/go") && !program_exists("/usr/local/bin/go");
}

std::string package_of(const Tool &t, System s) {
  if (t.name == std::string("dlv") && own_go()) return "";
  switch (s) {
    case System::DNF:    return t.dnf;
    case System::PACMAN: return t.pacman;
    case System::BREW:   return t.brew;
    default:             return s == System::APT && t.name == std::string("lldb-dap") ? newest_lldb() : t.apt;
  }
}

bool has_debugpy() {
  if (!bundled_python().empty()) return true;
  Subprocess p = Subprocess::spawn({python_program(), "-c", "import debugpy"}, true);
  p.close_stdin();
  p.read_all();
  return p.wait() == 0;
}

bool there(const std::string &tool) {
#ifdef __APPLE__   // without Apple's tools there are programs of these names that only offer to install them
  if (*tool_named(tool).command && tool_named(tool).command == std::string(XCODE)) {
    static const bool tools = system("xcode-select -p >/dev/null 2>&1") == 0;
    if (!tools) return false;
  }
#endif
  if (tool == "debugpy") return program_exists("python3") && has_debugpy();
  return program_exists(tool == "lldb-dap" ? lldb_dap() : tool);
}

struct Language {
  std::string id, name;
  std::vector<std::string> needs, wants;   // without the latter it runs, but less well
};

const Language LANGUAGES[] = {{"cpp", "C and C++", {"clang", "lldb-dap", "clangd"}, {}},
                              {"python", "Python", {"python3", "debugpy"}, {}},
                              {"rust", "Rust", {"rustc", "lldb-dap"}, {"rust-analyzer"}},
                              {"go", "Go", {"go", "dlv"}, {}}};

// Ubuntu lets bwrap make a sandbox only with this profile of its own, which it does not install.
constexpr const char *PROFILE = "bwrap-userns-restrict";

bool needs_profile() {
  std::string value;
  std::error_code ec;
  return system_kind() == System::APT && read_text_file("/proc/sys/kernel/apparmor_restrict_unprivileged_userns", value) && value.rfind("1", 0) == 0 &&
         !fs::exists(std::string("/etc/apparmor.d/") + PROFILE, ec);
}

void print_commands(std::ostream &out, const std::set<std::string> &missing, bool profile) {
  const System system = system_kind();
  std::set<std::string> packages, commands;
  for (const std::string &name : missing) {
    const Tool &t = tool_named(name);
    if (const std::string package = package_of(t, system); !package.empty()) packages.insert(package);
    else if (*t.command && (name != "rust-analyzer" || program_exists("rustup"))) commands.insert(t.command);
  }
  if (profile) packages.insert("apparmor-profiles");
  if (packages.empty() && commands.empty()) return;
  const std::string root = geteuid() == 0 ? "" : "sudo ";
  std::string list;
  for (const std::string &p : packages) list += " " + p;
  out << "\nTo install what is missing:\n";
  if (!list.empty()) {
    switch (system) {
      case System::APT:    out << "  $ " << root << "apt-get update\n  $ " << root << "apt-get install -y" << list << "\n"; break;
      case System::DNF:    out << "  $ " << root << "dnf install -y" << list << "\n"; break;
      case System::PACMAN: out << "  $ " << root << "pacman -S --needed" << list << "\n"; break;
      case System::BREW:   out << "  $ brew install" << list << "\n"; break;
      case System::OTHER:  out << "  these packages, or what your system calls them:" << list << "\n"; break;
    }
  }
  if (profile)
    out << "  $ " << root << "cp /usr/share/apparmor/extra-profiles/" << PROFILE << " /etc/apparmor.d/\n"
        << "  $ " << root << "apparmor_parser -r /etc/apparmor.d/" << PROFILE << "\n";
  for (const std::string &c : commands) out << "  $ " << c << "\n";
}

}  // namespace

bool print_doctor(std::ostream &out, const std::vector<Part> &parts, const std::string &language) {
  std::set<std::string> missing;
  const std::string problem = sandbox_problem();
  out << "Sandbox: " << (problem.empty() ? "ready" : problem) << "\n";
#ifndef __APPLE__
  if (!problem.empty() && !program_exists("bwrap")) missing.insert("bwrap");
#endif
  bool ready = problem.empty(), any = false;
  std::error_code ec;
  for (const Part &p : parts) {
    const bool found = fs::exists(p.path, ec);
    out << p.name << ": " << (found ? "ready" : "missing: " + p.path) << "\n";
    ready &= found;
  }
  // Those of the tools that are not there, as a list.
  const auto lacking = [&](const std::vector<std::string> &tools) {
    std::string list;
    for (const std::string &t : tools) {
      if (there(t)) continue;
      list += (list.empty() ? "" : ", ") + t;
      missing.insert(t);
    }
    return list;
  };
  for (const Language &l : LANGUAGES) {
    if (!language.empty() && l.id != (language == "c" ? "cpp" : language)) continue;
    const std::string needed = lacking(l.needs), wished = lacking(l.wants);
    out << l.name << ": " << (needed.empty() ? "ready" : "missing " + needed) << (wished.empty() ? "" : " (better with " + wished + ")") << "\n";
    any |= needed.empty();
  }
  const bool profile = !problem.empty() && needs_profile();
  if (!missing.empty() || profile) print_commands(out, missing, profile);
  return ready && any;
}

}  // namespace crix
