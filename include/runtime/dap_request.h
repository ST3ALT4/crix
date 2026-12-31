#ifndef CRIX_DAP_REQUEST_H
#define CRIX_DAP_REQUEST_H

// Waiting for a debug adapter's answers, also when it dies or drops one.

#include <dap/protocol.h>
#include <dap/session.h>

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

// Set while runtime_analyze_dap runs on this thread: true once the debug adapter
// is dead (exited, crashed, or killed by the memory watchdog). cppdap never
// answers a request whose adapter is gone, so every wait checks it.
inline thread_local const std::atomic<bool> *t_adapter_dead = nullptr;

// cppdap drops an error response without a "message" field (lldb-dap sends them,
// e.g. "variable not available") and never completes its future; it only reports
// this text to the session's error handler, which counts it here.
inline constexpr const char *DROPPED_RESPONSE = "Failed to deserialize message";
inline thread_local std::atomic<int> *t_dropped_responses = nullptr;

// Requests are sent one at a time, so a dropped response answers the one waited for.
template <typename T>
dap::ResponseOrError<T> await_response(dap::future<dap::ResponseOrError<T>> f) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // an adapter that hangs
  while (f.wait_for(std::chrono::milliseconds(20)) == dap::future_status::timeout) {
    if (std::chrono::steady_clock::now() > deadline) return dap::Error("the debug adapter does not answer");
    if (t_adapter_dead && t_adapter_dead->load()) return dap::Error("debug adapter stopped");
    if (t_dropped_responses && t_dropped_responses->exchange(0) > 0) {
      // It may have been for a request nobody waits for (a step): allow a late answer.
      if (f.wait_for(std::chrono::milliseconds(200)) == dap::future_status::timeout)
        return dap::Error("the debug adapter reported an error");
      break;
    }
  }
  return f.get();
}

// The variables behind a reference; none if the adapter cannot tell.
inline std::vector<dap::Variable> fetch_variables(dap::Session *session, dap::integer reference) {
  dap::VariablesRequest req;
  req.variablesReference = reference;
  auto res = await_response(session->send(req));
  return res.error ? std::vector<dap::Variable>{} : std::vector<dap::Variable>(res.response.variables);
}

// References to a frame's locals and arguments, for fetch_variables().
inline std::vector<dap::integer> local_scopes(dap::Session *session, dap::integer frame_id) {
  dap::ScopesRequest req;
  req.frameId = frame_id;
  auto res = await_response(session->send(req));
  std::vector<dap::integer> out;
  if (res.error) return out;
  for (const auto &scope : res.response.scopes)
    if (scope.name == "Locals" || scope.name == "Arguments") out.push_back(scope.variablesReference);
  return out;
}

inline dap::ResponseOrError<dap::EvaluateResponse> evaluate(dap::Session *session, dap::integer frame_id,
                                                            const std::string &expression, const char *context) {
  dap::EvaluateRequest req;
  req.expression = expression;
  req.frameId = frame_id;
  req.context = context;
  return await_response(session->send(req));
}

// Points this thread's waits at one adapter's state for as long as it lives.
class AdapterStateScope {
public:
  AdapterStateScope(const std::atomic<bool> &dead, std::atomic<int> &dropped) {
    t_adapter_dead = &dead;
    t_dropped_responses = &dropped;
  }
  ~AdapterStateScope() {
    t_adapter_dead = nullptr;
    t_dropped_responses = nullptr;
  }
  AdapterStateScope(const AdapterStateScope &) = delete;
  AdapterStateScope &operator=(const AdapterStateScope &) = delete;
};

#endif // CRIX_DAP_REQUEST_H
