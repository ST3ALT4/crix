#ifndef CRIX_SANDBOX_H
#define CRIX_SANDBOX_H

// An answer is somebody's code, and compiling, reading or running it can do what
// crix can. So crix starts itself again inside a box for that: no network, none of
// the user's files or environment except the tools it needs, read-only.
//   Linux: bubblewrap, which hides other processes too, and systemd's limits on
//          memory and processes.
//   macOS: sandbox-exec. Local ports stay open, for the debuggers, and only the
//          debugger and its program have a memory limit (AdapterWatchdog).

#include <string>
#include <vector>

namespace crix {

struct SandboxConfig {
  std::vector<std::string> args;    // for the crix inside
  std::vector<std::string> tools;   // programs it may run, besides the usual ones: names or paths
  std::vector<std::string> reads;   // files and folders it may read
};

// Why there can be no box on this machine, in words for the user; "" if there can.
std::string sandbox_problem();

// Runs crix with `args` in the box, on this process's stdin and stdout, until it
// ends. Its exit status; 0 when SIGTERM or the like stopped it.
int run_in_sandbox(const SandboxConfig &cfg);

} // namespace crix

#endif // CRIX_SANDBOX_H
