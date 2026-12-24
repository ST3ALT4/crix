#include "runtime/debug_session.h"
#include "common/value_utils.h"
#include "runtime/dap_types.h"
#include "runtime/harness_generator.h"

#include <dap/dap.h>

#include <filesystem>
#include <utility>
#include <vector>

namespace {

// cppdap for the whole process: it may not be started again once it is ended.
struct DapLibrary {
  DapLibrary() {
    dap::initialize();
    load_dap_types();
  }
  ~DapLibrary() { dap::terminate(); }
};

bool is_harness(const std::string &source_file) {
  std::string text;
  return crix::read_text_file(source_file, text) && text.find("crix_h_env()") != std::string::npos;
}

}  // namespace

// A Python script runs from its first line; a harness from its main():
// module-level precomputation would use up the steps before the answer starts.
std::string DebugTarget::entry() const {
  if (go()) return "main.main";
  return !python() || is_harness(source) ? "main" : "";
}

std::map<std::string, std::string> DebugTarget::return_types() const {
  HarnessLanguage hl;
  std::string text;
  if (python() || go() || !harness_language_from_name(source.substr(source.rfind('.') + 1), hl) ||
      !crix::read_text_file(source, text))
    return {};
  return function_return_types(text, hl);
}

DebugSession::DebugSession(DebugTarget target) : m_target(std::move(target)), m_entry(m_target.entry()) {
  static const DapLibrary library;
}

DebugSession::~DebugSession() { shut_down(std::chrono::milliseconds(0)); }

std::string DebugSession::start() {
  make_python_hook(m_target.adapter, m_target.rust(), m_hook);
  m_process = crix::Subprocess::spawn(adapter_command(m_target.adapter, m_hook ? m_hook->dir() : ""));
  if (!m_process.ok()) return "Failed to launch DAP adapter process.";
  m_watchdog.emplace(m_process.pid());
  m_adapter_state.emplace(m_watchdog->dead(), m_dropped);

  std::string error;
  m_stream = connect_adapter(m_target.adapter, m_process, error);
  if (!m_stream) return "Failed to connect to DAP adapter (" + m_target.adapter + "): " + error;

  m_session = dap::Session::create();
  m_session->onError([this](const char *msg) {
    if (msg && std::string(msg) == DROPPED_RESPONSE) ++m_dropped;
  });
  m_session->bind(m_stream);
  register_event_handlers();
  error = handshake();
  return !error.empty() && m_watchdog->tripped() ? m_watchdog->message() : error;
}

void DebugSession::register_event_handlers() {
  dap::Session *session = m_session.get();
  Events &st = m_events;
  session->registerHandler([session, entry = m_entry](const dap::InitializedEvent &) {
    if (!entry.empty()) {
      // Breakpoint at entry function to start tracing from user code
      dap::SetFunctionBreakpointsRequest fbp;
      dap::FunctionBreakpoint bp;
      bp.name = entry;
      fbp.breakpoints = {bp};
      await_response(session->send(fbp));
    }

    session->send(dap::ConfigurationDoneRequest{});
  });

  session->registerHandler([&st](const dap::StoppedEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_stopped = true;
    st.stopped_tid = ev.threadId.value(0);
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::OutputEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    // Only capture program stdout, not DAP adapter console messages
    std::string category = ev.category.value("");
    if (category == "stdout" || category == "") {
      st.accumulated_stdout += ev.output;
    }
  });

  session->registerHandler([&st](const dap::TerminatedEvent &) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_terminated = true;
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::ExitedEvent &) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_terminated = true;
    st.cv.notify_one();
  });
}

// Initialize and launch.
std::string DebugSession::handshake() {
  dap::InitializeRequest init;
  init.clientID = "crix";
  init.adapterID = m_target.python() ? "python" : (m_target.adapter == "dlv-dap" ? "go" : "lldb");
  init.linesStartAt1 = true;
  init.columnsStartAt1 = true;
  if (auto res = await_response(m_session->send(init)); res.error)
    return m_target.adapter == "debugpy"
               ? "Python answers need debugpy, and it did not start. To install it: python3 -m pip install debugpy"
               : "DAP Initialize failed (" + m_target.adapter + "): " + res.error.message;

  dap::CrixLaunchRequest launch;
  launch.program = m_target.binary;
  // An empty "cwd" makes debugpy fail to spawn its launcher; send the real one.
  std::error_code ec;
  if (const std::filesystem::path cwd = std::filesystem::current_path(ec); !ec) launch.cwd = cwd.string();
  launch.stopOnEntry = m_entry.empty();
  if (m_target.python()) launch.showReturnValue = true;
  if (m_target.adapter == "dlv-dap") launch.mode = "exec";
  if (m_target.rust()) {
    dap::array<dap::string> cmds;
    for (const std::string &c : rust_init_commands(m_hook->dir())) cmds.push_back(c);
    launch.initCommands = cmds;
  }
  if (auto res = await_response(m_session->send(launch)); res.error) return "DAP Launch failed: " + res.error.message;
  return "";
}

DebugSession::Stop DebugSession::wait_for_stop() {
  // Long enough for a busy machine; a trace cut short here would look complete.
  constexpr auto STOP_TIMEOUT = std::chrono::seconds(60);
  const auto deadline = std::chrono::steady_clock::now() + STOP_TIMEOUT;
  Events &ev = m_events;
  std::unique_lock<std::mutex> lk(ev.mtx);
  while (!ev.is_stopped && !ev.is_terminated && !m_watchdog->dead() && std::chrono::steady_clock::now() < deadline)
    ev.cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return ev.is_stopped || ev.is_terminated; });
  if (ev.is_terminated) return {Stop::ENDED, 0, ""};
  if (!ev.is_stopped) return {m_watchdog->dead() ? Stop::ENDED : Stop::STALLED, 0, ""};
  ev.is_stopped = false;
  return {Stop::STOPPED, ev.stopped_tid, std::exchange(ev.accumulated_stdout, {})};
}

std::string DebugSession::finish() {
  bool crashed = m_watchdog->dead();
  {
    const std::lock_guard<std::mutex> lk(m_events.mtx);
    crashed = crashed && !m_events.is_terminated;
  }
  // Disconnect cleanly. Some adapters (debugpy stopped inside a callee) never
  // answer, so don't wait forever.
  dap::DisconnectRequest disc;
  disc.terminateDebuggee = true;
  m_session->send(disc).wait_for(std::chrono::seconds(5));
  shut_down(std::chrono::seconds(2));   // some (debugpy) do not leave by themselves
  if (m_watchdog->tripped()) return m_watchdog->message();
  return crashed ? "The debug adapter crashed." : "";
}

// The adapter goes first: the session's threads then have nothing left to read.
void DebugSession::shut_down(std::chrono::milliseconds grace) {
  if (m_watchdog) m_watchdog->stop();
  m_process.wait_for_exit(grace);
  m_process.kill();
  if (m_stream) m_stream->close();
  m_session.reset();
  m_stream.reset();
}
