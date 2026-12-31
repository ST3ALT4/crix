#ifndef CRIX_DEBUG_SESSION_H
#define CRIX_DEBUG_SESSION_H

// One program under a debug adapter, from launching it to ending it.

#include "common/language.h"
#include "common/subprocess.h"
#include "runtime/dap_request.h"
#include "runtime/debug_adapter.h"

#include <dap/io.h>
#include <dap/session.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// The program being traced and how its language and adapter differ.
struct DebugTarget {
  std::string binary, source, adapter;
  crix::SourceLanguage lang;
  std::string stdin_path;   // "" = it reads nothing

  bool python() const { return lang == crix::SourceLanguage::PYTHON || adapter.find("debugpy") != std::string::npos; }
  bool go() const { return lang == crix::SourceLanguage::GO; }
  bool rust() const { return lang == crix::SourceLanguage::RUST; }
  // Its debugger lists locals before they are initialized.
  bool shows_uninitialized() const {
    return lang == crix::SourceLanguage::C || lang == crix::SourceLanguage::CPP || rust();
  }
  // The function to stop at first, "" = the first line.
  std::string entry() const;
  // Lines to stop at besides: a C++ lambda called by library code (std::function)
  // is not stepped into, as the debugger steps over the library.
  std::vector<int> stops() const;
  // Return types of the program's functions, where they are needed to read a register.
  std::map<std::string, std::string> return_types() const;
};

// Owns the adapter process, its watchdog, the connection and cppdap's session.
// However a trace ends, the destructor takes them down in the order they need.
// To be used and destroyed on the thread that made it.
class DebugSession {
public:
  explicit DebugSession(DebugTarget target);
  ~DebugSession();
  DebugSession(const DebugSession &) = delete;
  DebugSession &operator=(const DebugSession &) = delete;

  // Starts the adapter and the program. "" on success, else what went wrong.
  std::string start();

  struct Stop {
    enum Kind { STOPPED, CRASHED, ENDED, STALLED } kind;
    int64_t thread = 0;   // of STOPPED and CRASHED
    std::string output;   // printed since the last stop
    std::string reason;   // of a crash. A program that ended by itself (ENDED) may have crashed too
  };
  // Until the program stops or ends, or its adapter dies or no longer answers.
  Stop wait_for_stop(std::chrono::seconds patience);

  // Lets a stopped thread go on: NextRequest, StepInRequest or StepOutRequest.
  template <typename Request> void advance(int64_t thread) {
    Request req;
    req.threadId = thread;
    m_session->send(req);
  }

  // Ends the program and the adapter, politely at first. What went wrong with
  // the adapter while it ran, "" if nothing did.
  std::string finish();

  const DebugTarget &target() const { return m_target; }
  dap::Session *dap() const { return m_session.get(); }

private:
  // What the adapter told, written by the session's threads.
  struct Events {
    std::mutex mtx;
    std::condition_variable cv;
    bool is_stopped = false;
    bool is_terminated = false;
    int64_t stopped_tid = 0;
    std::string accumulated_stdout;
    std::string recent;              // the end of all output: lldb-dap does not tell stderr apart
    std::string fault;               // why it stopped, if not for a step or breakpoint
    std::optional<int64_t> exit_code;
  };

  void register_event_handlers();
  std::string handshake();
  void shut_down(std::chrono::milliseconds grace);

  // Destroyed from the bottom up: each one uses those above it.
  const DebugTarget m_target;
  const std::string m_entry;
  std::optional<PythonHook> m_hook;
  crix::Subprocess m_process;
  std::optional<AdapterWatchdog> m_watchdog;
  std::atomic<int> m_dropped{0};
  std::optional<AdapterStateScope> m_adapter_state;
  Events m_events;
  std::shared_ptr<dap::ReaderWriter> m_stream;
  std::unique_ptr<dap::Session> m_session;
};

#endif // CRIX_DEBUG_SESSION_H
