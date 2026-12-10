#include "common/subprocess.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace crix {

PipedChild spawn_piped(const std::vector<std::string> &argv, bool silence_stderr) {
  PipedChild child;
  if (argv.empty()) return child;

  int to_child[2] = {-1, -1};
  int from_child[2] = {-1, -1};
  if (pipe(to_child) != 0) return child;
  if (pipe(from_child) != 0) {
    close(to_child[0]);
    close(to_child[1]);
    return child;
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(to_child[0]);
    close(to_child[1]);
    close(from_child[0]);
    close(from_child[1]);
    return child;
  }

  if (pid == 0) {
    close(to_child[1]);
    close(from_child[0]);
    dup2(to_child[0], STDIN_FILENO);
    dup2(from_child[1], STDOUT_FILENO);
    if (silence_stderr) {
      int devnull = open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
        dup2(devnull, STDERR_FILENO);
        close(devnull);
      }
    }
    close(to_child[0]);
    close(from_child[1]);

    std::vector<const char *> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto &a : argv) cargv.push_back(a.c_str());
    cargv.push_back(nullptr);
    execvp(cargv[0], const_cast<char *const *>(cargv.data()));
    _exit(127);
  }

  close(to_child[0]);
  close(from_child[1]);
  child.pid = pid;
  child.stdin_fd = to_child[1];
  child.stdout_fd = from_child[0];
  return child;
}

void kill_and_reap(PipedChild &child) {
  if (child.stdin_fd >= 0) close(child.stdin_fd);
  if (child.stdout_fd >= 0) close(child.stdout_fd);
  child.stdin_fd = child.stdout_fd = -1;
  if (child.pid > 0) {
    kill(child.pid, SIGKILL);
    waitpid(child.pid, nullptr, 0);
  }
  child.pid = -1;
}

} // namespace crix
