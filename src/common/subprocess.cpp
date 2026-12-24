#include "common/subprocess.h"

#include <fcntl.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <signal.h>
#include <sstream>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace crix {

namespace {

// Leaders of the groups under way, for the signal handler; 0 = free.
std::atomic<pid_t> g_groups[8];
static_assert(std::atomic<pid_t>::is_always_lock_free);

void replace_group(pid_t from, pid_t to) {
  for (auto &slot : g_groups) {
    pid_t expected = from;
    if (slot.compare_exchange_strong(expected, to)) return;
  }
}

// Both ends of a pipe, for this process only: another child that holds our end
// open would keep the first one waiting.
struct Pipe {
  UniqueFd read_end, write_end;

  bool open() {
    int fds[2];
    if (pipe(fds) != 0) return false;
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
    for (const int fd : fds) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return true;
  }
};

// The child's side of fork(): never returns.
[[noreturn]] void exec_child(const std::vector<std::string> &argv, const Pipe &to_child, const Pipe &from_child,
                             bool silence_stderr, const std::string &cwd, bool group, pid_t parent) {
  if (group) setpgid(0, 0);
  signal(SIGPIPE, SIG_DFL);   // an ignored signal stays ignored across exec
#ifdef __linux__
  // Die with crix: a killed or crashed crix must not leave a debug adapter or
  // language server running (one orphaned lldb-dap grew to 12 GB).
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  if (getppid() != parent) _exit(127);   // crix died before prctl
#endif
  dup2(to_child.read_end.get(), STDIN_FILENO);
  dup2(from_child.write_end.get(), STDOUT_FILENO);
  if (silence_stderr) {
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
  }
  if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(127);

  std::vector<const char *> cargv;
  cargv.reserve(argv.size() + 1);
  for (const auto &a : argv) cargv.push_back(a.c_str());
  cargv.push_back(nullptr);
  execvp(cargv[0], const_cast<char *const *>(cargv.data()));
  _exit(127);
}

}  // namespace

Subprocess::Subprocess(Subprocess &&o) noexcept
    : m_pid(std::exchange(o.m_pid, -1)), m_group(o.m_group), m_stdin(std::move(o.m_stdin)), m_stdout(std::move(o.m_stdout)) {}

Subprocess &Subprocess::operator=(Subprocess &&o) noexcept {
  if (this == &o) return *this;
  kill();
  m_pid = std::exchange(o.m_pid, -1);
  m_group = o.m_group;
  m_stdin = std::move(o.m_stdin);
  m_stdout = std::move(o.m_stdout);
  return *this;
}

Subprocess Subprocess::spawn(const std::vector<std::string> &argv, bool silence_stderr, const std::string &cwd) {
  return start(argv, silence_stderr, cwd, false);
}

Subprocess Subprocess::spawn_shell(const std::string &command) {
  return start({"sh", "-c", "exec 2>&1; " + command}, false, "", true);
}

Subprocess Subprocess::start(const std::vector<std::string> &argv, bool silence_stderr, const std::string &cwd, bool group) {
  Subprocess child;
  if (argv.empty()) return child;

  // A child that dies (an LSP server timing out, a crashed adapter) must turn our next write
  // into an EPIPE error, not a SIGPIPE that kills crix.
  signal(SIGPIPE, SIG_IGN);

  Pipe to_child, from_child;
  if (!to_child.open() || !from_child.open()) return child;
  const pid_t parent = getpid();
  const pid_t pid = fork();
  if (pid < 0) return child;
  if (pid == 0) exec_child(argv, to_child, from_child, silence_stderr, cwd, group, parent);

  child.m_pid = pid;
  child.m_group = group;
  if (group) {
    setpgid(pid, pid);   // here too: whichever of the two comes first
    replace_group(0, pid);
  }
  child.m_stdin = std::move(to_child.write_end);
  child.m_stdout = std::move(from_child.read_end);
  return child;
}

std::string Subprocess::read_all() {
  std::string out;
  char buf[4096];
  while (m_stdout) {
    const ssize_t n = read(m_stdout.get(), buf, sizeof buf);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    out.append(buf, static_cast<size_t>(n));
  }
  return out;
}

std::optional<int> Subprocess::wait_for_exit(std::chrono::milliseconds grace) {
  const auto deadline = std::chrono::steady_clock::now() + grace;
  while (ok()) {
    int status = 0;
    if (waitpid(m_pid, &status, WNOHANG) == m_pid) {
      reaped();
      return status;
    }
    if (std::chrono::steady_clock::now() >= deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return std::nullopt;
}

int Subprocess::wait() {
  if (!ok()) return -1;
  int status = -1;
  while (waitpid(m_pid, &status, 0) < 0 && errno == EINTR) {}
  reaped();
  return status;
}

void Subprocess::reaped() {
  if (m_group) replace_group(m_pid, 0);
  m_pid = -1;
}

void Subprocess::terminate(std::chrono::milliseconds grace) {
  if (ok()) {
    ::kill(m_pid, SIGTERM);
    wait_for_exit(grace);
  }
  kill();
}

void Subprocess::kill() {
  m_stdin.reset();
  m_stdout.reset();
  if (!ok()) return;
  ::kill(m_group ? -m_pid : m_pid, SIGKILL);
  wait();
}

void kill_all_groups() {
  for (auto &slot : g_groups) {
    const pid_t leader = slot.load();
    if (leader <= 0) continue;
    ::kill(-leader, SIGKILL);
    waitpid(leader, nullptr, 0);
    // Its other members are not our children: give them a moment to be gone.
    const timespec moment = {0, 1000000};
    for (int i = 0; i < 100 && ::kill(-leader, 0) == 0; ++i) nanosleep(&moment, nullptr);
  }
}

bool program_exists(const std::string &cmd) {
  const std::string prog = cmd.substr(0, cmd.find(' '));
  auto runs = [](const std::string &path) {   // folders are "executable" too
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(path.c_str(), X_OK) == 0;
  };
  if (prog.empty()) return false;
  if (prog.find('/') != std::string::npos) return runs(prog);
  const char *path = std::getenv("PATH");
  std::istringstream dirs(path ? path : "");
  for (std::string dir; std::getline(dirs, dir, ':');)
    if (!dir.empty() && runs(dir + "/" + prog)) return true;
  return false;
}

} // namespace crix
