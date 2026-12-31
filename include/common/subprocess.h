#ifndef CRIX_SUBPROCESS_H
#define CRIX_SUBPROCESS_H

#include "common/unique_fd.h"

#include <chrono>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace crix {

// A child process and the pipes to its stdin and stdout. It ends with its
// owner: the destructor closes the pipes, SIGKILLs the child and what it started
// (a debug adapter's program, in a group of its own), and reaps it.
class Subprocess {
public:
  Subprocess() = default;   // no process
  ~Subprocess() { kill(); }
  Subprocess(Subprocess &&o) noexcept;
  Subprocess &operator=(Subprocess &&o) noexcept;   // ends the one it held
  Subprocess(const Subprocess &) = delete;
  Subprocess &operator=(const Subprocess &) = delete;

  // Forks and execs `argv` (argv[0] is resolved via PATH). The child's stderr is
  // redirected to /dev/null when `silence_stderr` is set; the child runs in `cwd`
  // when it is non-empty. Not ok() on failure.
  static Subprocess spawn(const std::vector<std::string> &argv, bool silence_stderr = false,
                          const std::string &cwd = "");

  // The same for a command line that starts programs of its own (a compiler and
  // its linker): they form a group, and end together. stderr goes to stdout.
  static Subprocess spawn_shell(const std::string &command);

  bool ok() const { return m_pid > 0; }   // started and not reaped yet
  pid_t pid() const { return m_pid; }

  int stdin_fd() const { return m_stdin.get(); }     // write here; -1 once closed or taken
  int stdout_fd() const { return m_stdout.get(); }   // read here
  void close_stdin() { m_stdin.reset(); }
  UniqueFd take_stdin() { return std::move(m_stdin); }
  UniqueFd take_stdout() { return std::move(m_stdout); }

  // What the child prints until it closes its stdout.
  std::string read_all();
  // The same into `out`, for at most `limit`: false if the child is not done by then.
  bool read_all(std::string &out, std::chrono::milliseconds limit);

  // Reaps the child if it ends by itself within `grace`: its status as from
  // waitpid(). Nothing if it is still running.
  std::optional<int> wait_for_exit(std::chrono::milliseconds grace);
  // Waits as long as it takes; -1 if there is no process.
  int wait();
  // Asks the child to end (SIGTERM), and kills it if it has not after `grace`.
  void terminate(std::chrono::milliseconds grace);
  // Ends it now. Harmless when there is no process.
  void kill();

private:
  static Subprocess start(const std::vector<std::string> &argv, bool silence_stderr, const std::string &cwd, bool group);
  void reaped();

  pid_t m_pid = -1;
  bool m_group = false;   // it leads a process group
  UniqueFd m_stdin, m_stdout;
};

// SIGKILLs a process and everything started below it.
void kill_tree(pid_t pid);

// From now on a process whose parent ends becomes a child of crix, not of init. A
// closed terminal ends debugpy's launcher too, and the program it ran would be lost.
void adopt_orphans();

// Ends all that crix started, before the files they write are deleted. Safe in a signal handler, and only for one that exits.
void kill_all_children();

// Running or sleeping; a zombie or a missing process is not.
bool process_runs(pid_t pid);
// Memory it and all it started use now.
long memory_mb(pid_t pid);

// Memory a debug adapter and the answer it runs may use, in MB: $CRIX_ADAPTER_MAX_MB, or 3072.
long adapter_max_mb();

// Whether a command's program can be run: a path, or a name found on $PATH.
bool program_exists(const std::string &cmd);

} // namespace crix

#endif // CRIX_SUBPROCESS_H
