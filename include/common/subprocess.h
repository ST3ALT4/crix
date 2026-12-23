#ifndef CRIX_SUBPROCESS_H
#define CRIX_SUBPROCESS_H

#include <string>
#include <sys/types.h>
#include <vector>

namespace crix {

// A child process whose stdin/stdout are connected to pipes owned by the parent.
struct PipedChild {
  pid_t pid = -1;
  int stdin_fd = -1;  // parent writes here -> child's stdin
  int stdout_fd = -1; // parent reads here  <- child's stdout

  bool ok() const { return pid > 0; }
};

// Forks and execs `argv` (argv[0] is resolved via PATH). The child's stderr is
// redirected to /dev/null when `silence_stderr` is set; the child runs in `cwd`
// when it is non-empty. On failure, returns a PipedChild with pid == -1 and no
// open descriptors.
PipedChild spawn_piped(const std::vector<std::string> &argv, bool silence_stderr = false,
                       const std::string &cwd = "");

// Closes any open pipe ends, SIGKILLs the child and reaps it.
void kill_and_reap(PipedChild &child);

// Whether a command's program can be run: a path, or a name found on $PATH.
bool program_exists(const std::string &cmd);

} // namespace crix

#endif // CRIX_SUBPROCESS_H
