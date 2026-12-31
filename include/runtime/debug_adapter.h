#ifndef CRIX_DEBUG_ADAPTER_H
#define CRIX_DEBUG_ADAPTER_H

// The debug adapter as a process: starting, connecting to, watching and ending it.

#include "common/subprocess.h"
#include "common/temp_files.h"

#include <dap/io.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <sys/types.h>
#include <thread>
#include <vector>

// A Python module crix hands to the adapter, in a directory of its own.
class PythonHook {
public:
  PythonHook(const char *module, const char *source) : m_dir("crix_py_") { m_dir.write(std::string(module) + ".py", source); }
  const std::string &dir() const { return m_dir.path(); }

private:
  crix::TempDir m_dir;
};

// The hook this adapter and language need, if any.
void make_python_hook(const std::string &adapter, bool rust, std::optional<PythonHook> &hook);

// Command line used to launch a DAP adapter by its short name.
// `py_hook` is the directory of PythonHook ("" = none); `stdin_path` what the program
// reads, for the one adapter that passes on its own stdin (dlv).
std::vector<std::string> adapter_command(const std::string &adapter, const std::string &py_hook,
                                         const std::string &stdin_path = "");

// lldb commands that load the formatters for Rust's containers.
std::vector<std::string> rust_init_commands(const std::string &hook_dir);

// The stream to talk DAP over; takes over the child's pipes. Null with `error` set on failure.
std::shared_ptr<dap::ReaderWriter> connect_adapter(const std::string &adapter, crix::Subprocess &child, std::string &error);

// Kills the debug adapter and the answer it runs when their resident memory passes
// a limit. An answer may allocate without end, and one request
// (an adapter expanding a huge or uninitialized container) can take gigabytes
// before it answers, so this polls from its own thread instead of between steps.
// Limit: $CRIX_ADAPTER_MAX_MB, default 3072.
class AdapterWatchdog {
public:
  explicit AdapterWatchdog(pid_t pid);
  ~AdapterWatchdog() { stop(); }
  AdapterWatchdog(const AdapterWatchdog &) = delete;
  AdapterWatchdog &operator=(const AdapterWatchdog &) = delete;

  // Call before the process is reaped: its pid may then belong to another one.
  void stop();
  bool tripped() const { return m_tripped; }
  const std::atomic<bool> &dead() const { return m_dead; }
  std::string message() const;

private:
  void run();

  pid_t m_pid;
  long m_limit_mb = 0;
  std::atomic<bool> m_stop{false}, m_tripped{false}, m_dead{false};
  std::thread m_thread;
};

#endif // CRIX_DEBUG_ADAPTER_H
