#include "common/sandbox.h"
#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <signal.h>
#ifdef __linux__
#include <sys/prctl.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace crix {

namespace {

// Folders of the system, shown whole.
#ifdef __APPLE__
constexpr const char *SYSTEM[] = {"/usr", "/bin", "/sbin", "/System", "/Library", "/Applications", "/opt", "/private/etc", "/nix/store"};
#else
constexpr const char *SYSTEM[] = {"/usr", "/etc", "/opt", "/nix/store", "/gnu/store", "/bin", "/sbin", "/lib", "/lib32", "/lib64"};
#endif

#ifndef __APPLE__
constexpr long BESIDE_ADAPTER_MB = 1024;   // for the language server, the model and crix, on top of the debugger's limit
constexpr int MAX_TASKS = 512;             // processes and threads
constexpr const char *TMP_BYTES = "1073741824";
#endif

std::string env_or(const char *name, const std::string &otherwise) {
  const char *v = std::getenv(name);
  return v && *v ? v : otherwise;
}

bool is_below(const fs::path &path, const fs::path &folder) {
  return std::mismatch(folder.begin(), folder.end(), path.begin(), path.end()).first == folder.end();
}

// The program as $PATH finds it, links not followed; "" if it is not there.
std::string find_program(const std::string &name) {
  if (name.find('/') != std::string::npos) return fs::absolute(name).lexically_normal().string();
  std::istringstream dirs(env_or("PATH", ""));
  for (std::string dir; std::getline(dirs, dir, ':');)
    if (!dir.empty() && dir[0] == '/' && access((dir + "/" + name).c_str(), X_OK) == 0) return fs::path(dir + "/" + name).lexically_normal().string();
  return "";
}

// The folder a program needs besides itself: all of a Python environment, a
// Python or a Go; of any other only the folder it is in, because the one above
// may hold more than programs (~/.cargo has the login of crates.io).
fs::path install_root(const fs::path &program) {
  const fs::path bin = program.parent_path(), above = bin.parent_path();
  std::error_code ec;
  if (bin.filename() != "bin") return bin;
  if (fs::exists(above / "pyvenv.cfg", ec) || fs::exists(above / "pkg/tool", ec)) return above;
  for (const auto &lib : fs::directory_iterator(above / "lib", ec))
    if (fs::exists(lib.path() / "os.py", ec)) return above;
  return bin;
}

// The files and folders shown inside, besides the system's.
class Visible {
public:
  Visible() : m_home(env_or("HOME", "/home/crix")) {
    if (!m_home.is_absolute() || m_home == "/") m_home = "/home/crix";
  }

  // Shows a file or folder, read-only, where it is outside.
  void show(const fs::path &path) {
    std::error_code ec;
    const fs::path at = fs::absolute(path, ec).lexically_normal();
    const auto covers = [&](const fs::path &p) { return is_below(at, p); };
    if (!fs::exists(at, ec) || std::any_of(std::begin(SYSTEM), std::end(SYSTEM), covers) || std::any_of(m_paths.begin(), m_paths.end(), covers)) return;
    m_paths.push_back(at);
  }

  // The same for what crix worked out by itself: never the home folder or one around it.
  void show_found(const fs::path &path) {
    if (!is_below(m_home, path)) show(path);
  }

  void show_program(const std::string &name) {
    const fs::path at = find_program(name);
    std::error_code ec;
    if (at.empty()) return;
    show_found(install_root(at));
    // A link: what it leads to as well. An environment's python is found by the link's place.
    if (const fs::path real = fs::canonical(at, ec); !ec) show_found(install_root(real));
  }

  const fs::path &home() const { return m_home; }
  const std::vector<fs::path> &paths() const { return m_paths; }

private:
  fs::path m_home;
  std::vector<fs::path> m_paths;
};

// The folders of the libraries crix itself has loaded.
std::set<fs::path> library_folders() {
  std::set<fs::path> out;
#ifdef __APPLE__
  for (uint32_t i = 0; i < _dyld_image_count(); ++i) out.insert(fs::path(_dyld_get_image_name(i)).parent_path());
#else
  std::ifstream maps("/proc/self/maps");
  for (std::string line; std::getline(maps, line);)
    if (const size_t at = line.find('/'); at != std::string::npos && line.find(".so", at) != std::string::npos)
      out.insert(fs::path(line.substr(at)).parent_path());
#endif
  return out;
}

// What the crix inside gets: its environment and what it sees.
struct Inside {
  Visible files;
  std::vector<std::pair<std::string, std::string>> environment;
};

Inside inside_of(const SandboxConfig &cfg) {
  Inside in;
  Visible &v = in.files;
  std::error_code ec;
  v.show(exe_path());
  for (const fs::path &dir : library_folders()) v.show_found(dir);
  for (const std::string &venv : python_venvs()) {
    v.show(venv);
    v.show_program(venv + "/bin/python");
  }
  if (const std::string python = bundled_python(); !python.empty()) v.show(python);
  for (const char *tool : {"clang", "clang++", "clangd", "rustc", "cargo", "rust-analyzer", "go", "dlv", "python3"})
    v.show_program(tool);
  v.show_program(lldb_dap());
  for (const std::string &tool : cfg.tools) v.show_program(tool);
  const std::string rustup = env_or("RUSTUP_HOME", (v.home() / ".rustup").string());
#ifdef __APPLE__
  const std::string caches = (v.home() / "Library/Caches").string();
#else
  const std::string caches = env_or("XDG_CACHE_HOME", (v.home() / ".cache").string());
#endif
  const std::string go_cache = env_or("GOCACHE", caches + "/go-build");
  v.show_found(rustup);
  v.show_found(go_cache);   // the standard library, compiled
  for (const auto &python : fs::directory_iterator(v.home() / ".local/lib", ec))   // pip install --user
    if (python.path().filename().string().rfind("python3", 0) == 0) v.show_found(python.path() / "site-packages");
  for (const std::string &path : cfg.reads) v.show(path);

  in.environment = {{"RUSTUP_HOME", rustup}, {"GOCACHE", go_cache}, {"GOTOOLCHAIN", "local"}};   // no network to get another toolchain from
  for (const char *name : {"PATH", "LANG", "LC_ALL", "LC_CTYPE", "LD_LIBRARY_PATH", "RUSTUP_TOOLCHAIN", "GOROOT", "DEVELOPER_DIR", "SDKROOT", "CRIX_ADAPTER_MAX_MB"})
    if (const char *value = std::getenv(name)) in.environment.push_back({name, value});
  return in;
}

// What `argv` prints if it fails, "" if it does not.
std::string failure(const std::vector<std::string> &argv) {
  std::string command = "exec";
  for (const std::string &a : argv) command += " '" + a + "'";   // all of them are written in this file
  Subprocess p = Subprocess::spawn_shell(command);
  p.close_stdin();
  std::string text = p.read_all();
  while (!text.empty() && text.back() == '\n') text.pop_back();
  if (p.wait() == 0) return "";
  return text.empty() ? "it failed" : text;
}

#ifdef __APPLE__

// A path as a string of the profile language.
std::string quoted(const fs::path &path) {
  std::string out = "\"";
  for (const char c : path.string()) out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
  return out + "\"";
}

// The rules of sandbox-exec; the last one that fits counts. What is not named is
// allowed: a compiler and a debugger need much that is not documented.
std::string profile(const Visible &files, const fs::path &scratch) {
  std::string p = "(version 1)(allow default)"
                  // Debuggers and their program talk over local ports.
                  "(deny network*)(allow network-bind network-inbound (local ip \"localhost:*\"))(allow network-outbound (remote ip \"localhost:*\"))"
                  // Other processes, and services that would start a program outside.
                  "(deny signal)(allow signal (target same-sandbox))(deny mach-priv-task-port)(allow mach-priv-task-port (target same-sandbox))"
                  "(deny appleevent-send)(deny lsopen)(deny job-creation)"
                  "(deny mach-lookup (global-name \"com.apple.coreservices.launchservicesd\")(global-name \"com.apple.coreservices.appleevents\")"
                  "(global-name \"com.apple.pasteboard.1\")(global-name \"com.apple.SecurityServer\"))"
                  "(deny file-write*)(allow file-write* (literal \"/dev/null\")(literal \"/dev/zero\")(literal \"/dev/dtracehelper\")(literal \"/dev/ptmx\")(regex #\"^/dev/(fd/|ttys)\"))";
  p += "(deny file-read* (subpath \"/Users\")(subpath \"/Volumes\")(subpath \"/private/tmp\")(subpath \"/private/var/folders\")(subpath \"/Library/Keychains\")(subpath " +
       quoted(files.home()) + "))";
  const auto allow = [&](const std::string &what, const fs::path &path) {
    p += "(allow " + what + " (subpath " + quoted(path) + "))";
    for (fs::path up = path.parent_path(); up != up.parent_path(); up = up.parent_path()) p += "(allow file-read-metadata (literal " + quoted(up) + "))";
  };
  for (const fs::path &path : files.paths()) {
    allow("file-read*", path);
    std::error_code ec;   // rules are about real paths: /tmp is /private/tmp
    if (const fs::path real = fs::canonical(path, ec); !ec && real != path) allow("file-read*", real);
  }
  allow("file-read* file-write*", scratch);
  return p;
}

std::vector<std::string> box(const SandboxConfig &cfg, const std::string &scratch) {
  const Inside in = inside_of(cfg);
  std::vector<std::string> out = {"/usr/bin/env", "-i", "HOME=" + scratch, "TMPDIR=" + scratch};
  for (const auto &[name, value] : in.environment) out.push_back(name + "=" + value);
  out.insert(out.end(), {"/usr/bin/sandbox-exec", "-p", profile(in.files, scratch), exe_path(), "--no-sandbox"});   // it is in one
  out.insert(out.end(), cfg.args.begin(), cfg.args.end());
  return out;
}

#else

// systemd's limits for what follows; none when it does not run here.
std::vector<std::string> limits() {
  const long mb = adapter_max_mb() + BESIDE_ADAPTER_MB;
  const std::vector<std::string> out = {"systemd-run", "--user", "--scope", "--quiet", "--collect", "-p", "MemoryMax=" + std::to_string(mb) + "M",
                                        "-p", "MemorySwapMax=0", "-p", "TasksMax=" + std::to_string(MAX_TASKS),
                                        "-p", "OOMPolicy=continue"};   // only the program that takes too much ends
  std::vector<std::string> probe = out;
  probe.push_back("true");
  if (program_exists("systemd-run") && failure(probe).empty()) return out;
  std::cerr << "Warning: systemd-run does not work here, so an answer's memory and processes are not limited.\n";
  return {};
}

std::vector<std::string> box(const SandboxConfig &cfg, const std::string &) {
  const Inside in = inside_of(cfg);
  const std::string home = in.files.home().string();
  std::vector<std::string> out = limits();
  const auto add = [&](const std::vector<std::string> &args) { out.insert(out.end(), args.begin(), args.end()); };
  add({"bwrap", "--unshare-all", "--unshare-user", "--disable-userns", "--die-with-parent", "--new-session", "--clearenv", "--setenv", "HOME", home});
  for (const auto &[name, value] : in.environment) add({"--setenv", name, value});
  for (const std::string dir : SYSTEM) {
    std::error_code ec;
    if (fs::is_symlink(dir, ec)) add({"--symlink", fs::read_symlink(dir, ec).string(), dir});   // /bin, into /usr
    else add({"--ro-bind-try", dir, dir});
  }
  add({"--proc", "/proc", "--dev", "/dev"});
  for (const std::string &dir : {std::string("/dev/shm"), std::string("/tmp"), home}) add({"--size", TMP_BYTES, "--tmpfs", dir});
  // The same folder, but empty: relative names of the files shown still fit.
  std::error_code ec;
  if (const std::string cwd = fs::current_path(ec).string(); !ec) add({"--dir", cwd, "--chdir", cwd});
  for (const fs::path &path : in.files.paths()) add({"--ro-bind", path.string(), path.string()});
  add({"--remount-ro", "/", "--", exe_path(), "--no-sandbox"});   // it is in one
  add(cfg.args);
  return out;
}

#endif

volatile sig_atomic_t g_box = 0;
volatile sig_atomic_t g_stopped = 0;   // by this signal

void on_stop(int signal) {
  g_stopped = signal;
  if (g_box > 0) kill_tree(g_box);   // what it started is told apart by its parents, so those last
}

}  // namespace

std::string sandbox_problem() {
  const std::string advice = "\nWith --no-sandbox CRIX runs answers without one: they can then read and change all your files and\nuse the network.";
#ifdef __APPLE__
  const std::string why = failure({"/usr/bin/sandbox-exec", "-p", "(version 1)(allow default)", "/usr/bin/true"});
  return why.empty() ? "" : "sandbox-exec cannot make a sandbox here (" + why + ")." + advice;
#else
  if (!program_exists("bwrap")) return "bwrap is not installed. CRIX runs answers in a sandbox made by bubblewrap 0.8 or newer." + advice;
  const std::string why = failure({"bwrap", "--unshare-all", "--unshare-user", "--disable-userns", "--size", TMP_BYTES, "--tmpfs", "/tmp",
                                   "--ro-bind", "/usr", "/usr", "--ro-bind-try", "/lib", "/lib", "--ro-bind-try", "/lib64", "/lib64",
                                   "--proc", "/proc", "/usr/bin/true"});
  if (why.empty()) return "";
  std::string value;
  const bool ubuntu = read_text_file("/proc/sys/kernel/apparmor_restrict_unprivileged_userns", value) && value.rfind("1", 0) == 0;
  return "bwrap cannot make a sandbox here (" + why + ")." +
         (ubuntu ? "\nThis system lets only programs with an AppArmor profile do that. On Ubuntu: sudo apt install apparmor-profiles, then copy\n"
                   "/usr/share/apparmor/extra-profiles/bwrap-userns-restrict to /etc/apparmor.d/ and restart." : "") + advice;
#endif
}

int run_in_sandbox(const SandboxConfig &cfg) {
  std::string folder;   // the only place it can write to; bwrap makes its own
#ifdef __APPLE__
  const TempDir scratch("crix_box_");
  std::error_code ec;
  folder = fs::canonical(scratch.path(), ec).string();
  if (ec) {
    std::cerr << "Error: cannot create a temporary folder.\n";
    return EXIT_FAILURE;
  }
#endif
  std::vector<std::string> argv = box(cfg, folder);
  std::vector<char *> cargv;
  for (std::string &a : argv) cargv.push_back(a.data());
  cargv.push_back(nullptr);

  g_stopped = 0;
  sigset_t stops, before;
  sigemptyset(&stops);
  for (const int s : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&stops, s);
  sigprocmask(SIG_BLOCK, &stops, &before);   // until the handler knows the child
  const pid_t parent = getpid();
  const pid_t pid = fork();
  if (pid == 0) {
    sigprocmask(SIG_SETMASK, &before, nullptr);
    signal(SIGPIPE, SIG_DFL);
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    if (getppid() != parent) _exit(127);
    execvp(cargv[0], cargv.data());
    _exit(127);
  }
  g_box = pid;
  const ScopedSignals stopping({SIGINT, SIGTERM, SIGHUP}, on_stop);
  sigprocmask(SIG_SETMASK, &before, nullptr);
  int status = -1;
  if (pid > 0)
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  g_box = 0;
  if (g_stopped) return 0;
  return pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_FAILURE;
}

} // namespace crix
