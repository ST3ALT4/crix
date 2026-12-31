#include "common/subprocess.h"

#include <fcntl.h>
#ifdef __linux__
#include <dirent.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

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

#ifdef __linux__
// The parent of a process, -1 if it is gone. For signal handlers too: no allocation.
pid_t parent_of(const char *pid) {
  char path[32] = "/proc/";
  if (std::strlen(pid) > 12) return -1;
  std::strcat(std::strcat(path, pid), "/stat");
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return -1;
  char text[256];
  const ssize_t n = read(fd, text, sizeof text - 1);
  close(fd);
  if (n <= 0) return -1;
  text[n] = 0;
  const char *at = std::strrchr(text, ')');   // "pid (name) state parent": the name may hold anything
  if (!at || std::strlen(at) < 5) return -1;
  pid_t parent = 0;
  for (at += 4; *at >= '0' && *at <= '9'; ++at) parent = parent * 10 + (*at - '0');
  return parent;
}
#endif

// The processes started below `root`. Each is stopped as it is found, so that it
// starts no more of them meanwhile. For signal handlers too: no allocation.
struct Descendants {
  pid_t pids[256];
  size_t count = 0;

#ifdef __linux__
  explicit Descendants(pid_t root) {
    const int proc = open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (proc < 0) return;
    for (size_t before = count + 1; before != count;) {   // until a pass finds nothing new
      before = count;
      lseek(proc, 0, SEEK_SET);
      alignas(dirent64) char buf[4096];
      for (long n; (n = syscall(SYS_getdents64, proc, buf, sizeof buf)) > 0;)   // readdir() allocates
        for (long at = 0; at < n;) {
          const auto *entry = reinterpret_cast<const dirent64 *>(buf + at);
          at += entry->d_reclen;
          if (entry->d_name[0] < '1' || entry->d_name[0] > '9') continue;
          pid_t pid = 0;
          for (const char *c = entry->d_name; *c; ++c) pid = pid * 10 + (*c - '0');
          if (pid == root || has(pid)) continue;
          const pid_t parent = parent_of(entry->d_name);
          if ((parent != root && !has(parent)) || count == std::size(pids)) continue;
          pids[count++] = pid;
          ::kill(pid, SIGSTOP);
        }
    }
    close(proc);
  }
#elif defined(__APPLE__)
  explicit Descendants(pid_t root) {
    for (size_t before = count + 1; before != count;) {
      before = count;
      for (size_t i = 0; i <= count; ++i) {
        pid_t below[256];
        const int bytes = proc_listpids(PROC_PPID_ONLY, static_cast<uint32_t>(i == 0 ? root : pids[i - 1]), below, sizeof below);
        for (size_t k = 0; bytes > 0 && k < static_cast<size_t>(bytes) / sizeof(pid_t); ++k) {
          if (below[k] <= 0 || below[k] == root || has(below[k]) || count == std::size(pids)) continue;
          pids[count++] = below[k];
          ::kill(below[k], SIGSTOP);
        }
      }
    }
  }
#else
  explicit Descendants(pid_t) {}
#endif

  bool has(pid_t pid) const {
    for (size_t i = 0; i < count; ++i)
      if (pids[i] == pid) return true;
    return false;
  }
  void kill() const {
    for (size_t i = 0; i < count; ++i) ::kill(pids[i], SIGKILL);
  }
  // Once their parents are gone too. Those that are not ours go to init: a moment for each.
  void reap() const {
    const timespec moment = {0, 1000000};
    for (size_t p = 0; p < count; ++p)
      for (int i = 0; i < 100 && waitpid(pids[p], nullptr, WNOHANG) <= 0 && ::kill(pids[p], 0) == 0; ++i)
        nanosleep(&moment, nullptr);
  }
};

// Both ends of a pipe, for this process only: another child that holds our end
// open would keep the first one waiting.
struct Pipe {
  UniqueFd read_end, write_end;

  bool open() {
    int fds[2];
#ifdef __linux__
    if (pipe2(fds, O_CLOEXEC) != 0) return false;   // at once: another thread may fork in between
#else
    if (pipe(fds) != 0) return false;
    for (const int fd : fds) fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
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

bool Subprocess::read_all(std::string &out, std::chrono::milliseconds limit) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  char buf[4096];
  while (m_stdout) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0) return false;
    pollfd p = {m_stdout.get(), POLLIN, 0};
    if (poll(&p, 1, static_cast<int>(left)) <= 0) continue;
    const ssize_t n = read(m_stdout.get(), buf, sizeof buf);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    out.append(buf, static_cast<size_t>(n));
  }
  return true;
}

std::optional<int> Subprocess::wait_for_exit(std::chrono::milliseconds grace) {
  const auto deadline = std::chrono::steady_clock::now() + grace;
  std::chrono::microseconds pause(250);   // most programs end at once
  while (ok()) {
    int status = 0;
    if (waitpid(m_pid, &status, WNOHANG) == m_pid) {
      reaped();
      return status;
    }
    if (std::chrono::steady_clock::now() >= deadline) break;
    std::this_thread::sleep_for(pause);
    pause = std::min(pause * 2, std::chrono::microseconds(5000));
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
  kill_tree(m_pid);
  if (m_group) ::kill(-m_pid, SIGKILL);
  wait();
}

void kill_tree(pid_t pid) {
  ::kill(pid, SIGSTOP);
  const Descendants below(pid);
  below.kill();
  ::kill(pid, SIGKILL);
  below.reap();
}

void adopt_orphans() {
#ifdef __linux__
  prctl(PR_SET_CHILD_SUBREAPER, 1);
#endif
}

void kill_all_children() {
  const Descendants below(getpid());
  below.kill();
  for (auto &slot : g_groups) {
    const pid_t leader = slot.load();
    if (leader <= 0) continue;
    ::kill(-leader, SIGKILL);
    waitpid(leader, nullptr, 0);
    // Its other members are not our children: give them a moment to be gone.
    const timespec moment = {0, 1000000};
    for (int i = 0; i < 100 && ::kill(-leader, 0) == 0; ++i) nanosleep(&moment, nullptr);
  }
  below.reap();
}

bool process_runs(pid_t pid) {
#ifdef __APPLE__
  proc_bsdinfo info;
  return proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof info) == static_cast<int>(sizeof info) && info.pbi_status != 5;   // SZOMB
#else
  std::ifstream f("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  if (!std::getline(f, line)) return false;
  const size_t paren = line.rfind(')');
  return paren != std::string::npos && paren + 2 < line.size() && line[paren + 2] != 'Z' && line[paren + 2] != 'X';
#endif
}

long memory_mb(pid_t pid) {
#ifdef __APPLE__
  long long bytes = 0;
  std::vector<pid_t> tree = {pid};
  for (size_t i = 0; i < tree.size() && i < 512; ++i) {
    rusage_info_v2 use;
    if (proc_pid_rusage(tree[i], RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t *>(&use)) == 0) bytes += static_cast<long long>(use.ri_phys_footprint);
    pid_t below[256];
    const int got = proc_listpids(PROC_PPID_ONLY, static_cast<uint32_t>(tree[i]), below, sizeof below);
    for (size_t k = 0; got > 0 && k < static_cast<size_t>(got) / sizeof(pid_t); ++k)
      if (below[k] > 0) tree.push_back(below[k]);
  }
  return static_cast<long>(bytes >> 20);
#else
  std::vector<std::pair<pid_t, pid_t>> all;   // each process and its parent
  std::error_code ec;
  for (std::filesystem::directory_iterator at("/proc", ec), end; !ec && at != end; at.increment(ec)) {
    const std::string name = at->path().filename().string();
    if (name[0] >= '1' && name[0] <= '9') all.push_back({std::atoi(name.c_str()), parent_of(name.c_str())});
  }
  long pages = 0;
  std::vector<pid_t> tree = {pid};
  for (size_t i = 0; i < tree.size(); ++i) {
    std::ifstream f("/proc/" + std::to_string(tree[i]) + "/statm");
    long size = 0, resident = 0;
    if (f >> size >> resident) pages += resident;
    for (const auto &[child, parent] : all)
      if (parent == tree[i] && std::find(tree.begin(), tree.end(), child) == tree.end()) tree.push_back(child);
  }
  return pages * sysconf(_SC_PAGESIZE) / (1024 * 1024);
#endif
}

long adapter_max_mb() {
  const char *env = std::getenv("CRIX_ADAPTER_MAX_MB");
  return env ? std::max(64L, std::atol(env)) : 3072;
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
