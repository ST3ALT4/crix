#include "runtime/debug_session.h"
#include "common/value_utils.h"
#include "runtime/dap_types.h"
#include "runtime/harness_code.h"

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

// What a crash means to the reader: the exception's own words, else the signal's.
std::string crash_reason(const std::string &fault, const std::string &errors) {
  auto line_after = [&](const char *mark, bool next_line) {
    size_t at = errors.rfind(mark);
    if (at != std::string::npos) at = next_line ? errors.find('\n', at) : at + std::string(mark).size();
    if (at == std::string::npos) return std::string();
    at = errors.find_first_not_of(" \r\n", at);
    return at == std::string::npos ? "" : errors.substr(at, errors.find_first_of("\r\n", at) - at);
  };
  if (const std::string what = line_after("what():", false); !what.empty()) return what;       // C++
  if (const std::string what = line_after("panicked at ", true); !what.empty()) return what;   // Rust
  static constexpr std::pair<const char *, const char *> SIGNALS[] = {
      {"SIGSEGV", "it used memory that is not its own (a null pointer, an index out of range, or endless recursion)"},
      {"SIGBUS", "it used memory that is not its own"},
      {"SIGFPE", "a division by zero, or a result too large for its type"},
      {"SIGABRT", "it was aborted"},
  };
  for (const auto &[name, meaning] : SIGNALS)
    if (fault.find(name) != std::string::npos) return meaning;
  return fault;
}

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

std::vector<int> DebugTarget::stops() const {
  std::string text;
  if (lang != crix::SourceLanguage::CPP || !crix::read_text_file(source, text)) return {};
  return crix::harness::lambda_lines(text);
}

std::map<std::string, std::string> DebugTarget::return_types() const {
  HarnessLanguage hl;
  std::string text;
  if (python() || go() || !harness_language_from_path(source, hl) ||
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
  crix::adopt_orphans();
  m_process = crix::Subprocess::spawn(adapter_command(m_target.adapter, m_hook ? m_hook->dir() : "", m_target.stdin_path));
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
  session->registerHandler([session, entry = m_entry, python = m_target.python(), source = m_target.source, stops = m_target.stops()](const dap::InitializedEvent &) {
    if (!entry.empty()) {
      // Breakpoint at entry function to start tracing from user code
      dap::SetFunctionBreakpointsRequest fbp;
      dap::FunctionBreakpoint bp;
      bp.name = entry;
      fbp.breakpoints = {bp};
      // Not waited for: this runs on the thread that would receive the answer.
      session->send(fbp);
    }
    if (!stops.empty()) {
      dap::SetBreakpointsRequest at;
      at.source.path = source;
      dap::array<dap::SourceBreakpoint> lines;
      for (const int line : stops) {
        dap::SourceBreakpoint bp;
        bp.line = line;
        lines.push_back(bp);
      }
      at.breakpoints = lines;
      session->send(at);
    }
    if (python) {
      dap::SetExceptionBreakpointsRequest uncaught;
      uncaught.filters = {"uncaught"};
      session->send(uncaught);
    }

    session->send(dap::ConfigurationDoneRequest{});
  });

  session->registerHandler([&st](const dap::StoppedEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_stopped = true;
    st.stopped_tid = ev.threadId.value(0);
    if (ev.reason == "exception" || ev.reason == "signal") {
      const std::string kind = ev.description.value(""), text = ev.text.value("");
      st.fault = kind.empty() || text.empty() || text.find(kind) != std::string::npos ? (text.empty() ? kind : text)
                                                                                      : text + ": " + kind;   // debugpy: the message, and its type as text
      if (st.fault.empty()) st.fault = ev.reason;
    }
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::OutputEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    // Only capture program stdout, not DAP adapter console messages
    std::string category = ev.category.value("");
    if (category != "stdout" && category != "stderr" && category != "") return;
    std::string text = ev.output;
    for (size_t cr = 0; (cr = text.find("\r\n", cr)) != std::string::npos;) text.erase(cr, 1);   // from a terminal
    if (category != "stderr") st.accumulated_stdout += text;
    st.recent += text;
    if (st.recent.size() > 65536) st.recent.erase(0, st.recent.size() - 4096);
  });

  session->registerHandler([&st](const dap::TerminatedEvent &) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.is_terminated = true;
    st.cv.notify_one();
  });

  session->registerHandler([&st](const dap::ExitedEvent &ev) {
    std::lock_guard<std::mutex> lk(st.mtx);
    st.exit_code = static_cast<int64_t>(ev.exitCode);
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
  if (m_target.adapter == "dlv-dap") {
    launch.mode = "exec";
    launch.showGlobalVariables = true;
    launch.outputMode = "remote";   // else what the program prints is lost
  } else if (m_target.python()) {
    if (!m_target.stdin_path.empty()) {   // its hook opens the file (DEBUGPY_SITE)
      dap::object env;
      env["CRIX_STDIN"] = dap::string(m_target.stdin_path);
      launch.env = env;
    }
  } else {
    dap::array<dap::string> cmds;
    if (m_target.rust())
      for (const std::string &c : rust_init_commands(m_hook->dir())) cmds.push_back(c);
    if (!m_target.stdin_path.empty()) cmds.push_back("settings set target.input-path \"" + m_target.stdin_path + "\"");
    if (!cmds.empty()) launch.initCommands = cmds;
  }
  if (auto res = await_response(m_session->send(launch)); res.error) return "DAP Launch failed: " + res.error.message;
  return "";
}

DebugSession::Stop DebugSession::wait_for_stop(std::chrono::seconds patience) {
  const auto deadline = std::chrono::steady_clock::now() + patience;
  Events &ev = m_events;
  std::unique_lock<std::mutex> lk(ev.mtx);
  while (!ev.is_stopped && !ev.is_terminated && !m_watchdog->dead() && std::chrono::steady_clock::now() < deadline)
    ev.cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return ev.is_stopped || ev.is_terminated; });
  Stop stop{Stop::STOPPED, 0, "", ""};
  if (ev.is_terminated) {
    // Adapters tell of the end and of the exit code in either order.
    ev.cv.wait_for(lk, std::chrono::milliseconds(500), [&] { return ev.exit_code.has_value(); });
    stop.kind = Stop::ENDED;
    if (ev.exit_code.value_or(0) != 0)
      stop.reason = crash_reason("it ended with exit code " + std::to_string(*ev.exit_code), ev.recent);
  } else if (!ev.is_stopped) {
    stop.kind = m_watchdog->dead() ? Stop::ENDED : Stop::STALLED;
  } else {
    ev.is_stopped = false;
    stop.thread = ev.stopped_tid;
    if (!ev.fault.empty()) {
      stop.kind = Stop::CRASHED;
      stop.reason = crash_reason(ev.fault, ev.recent);
    }
  }
  stop.output = std::exchange(ev.accumulated_stdout, {});
  return stop;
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
