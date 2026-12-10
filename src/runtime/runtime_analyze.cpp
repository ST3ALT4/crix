#include "runtime/runtime_analyze.h"
#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/subprocess.h"
#include "common/trace_model.h"
#include "common/value_utils.h"

#include <dap/dap.h>
#include <dap/io.h>
#include <dap/protocol.h>
#include <dap/session.h>
#include <dap/typeof.h>

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <iostream>
#include <memory>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <unordered_set>
#include <chrono>

namespace dap {
struct CrixLaunchRequest : public LaunchRequest {
  string program;
  array<string> args;
  string cwd;
  boolean stopOnEntry = false;
};

DAP_DECLARE_STRUCT_TYPEINFO(CrixLaunchRequest);
DAP_IMPLEMENT_STRUCT_TYPEINFO_EXT(
    CrixLaunchRequest,
    LaunchRequest,
    "launch",
    DAP_FIELD(program, "program"),
    DAP_FIELD(args, "args"),
    DAP_FIELD(cwd, "cwd"),
    DAP_FIELD(stopOnEntry, "stopOnEntry")
);
} // namespace dap

static RuntimeValue parse_variable(
    dap::Session *session,
    const dap::Variable &var,
    std::unordered_set<int64_t> &visited_refs,
    int &nodes_budget,
    int depth = 0,
    const std::string &parent_type = "") {
  RuntimeValue rv;
  rv.type_name = var.type.value("");
  rv.raw_value = var.value;

  if ((crix::is_null_address(rv.raw_value) || crix::has_dap_error(rv.raw_value)) &&
      rv.type_name.find('*') != std::string::npos) {
    rv.kind = ValueKind::POINTER;
    return rv;
  }

  // Dynamic Structure-Aware Expansion:
  // 1. Regular scope variables expand up to depth 2.
  // 2. Self-referential or pointer-connected structures (trees, lists) dynamically
  //    continue expanding as long as nodes_budget > 0 and unvisited.
  bool same_type_chain = (!parent_type.empty() && !rv.type_name.empty() &&
                          (rv.type_name == parent_type ||
                           rv.type_name.find(parent_type) != std::string::npos ||
                           parent_type.find(rv.type_name) != std::string::npos));
  bool can_expand = (depth < 2) || (same_type_chain && nodes_budget > 0);

  if (var.variablesReference > 0 && can_expand &&
      visited_refs.find(var.variablesReference) == visited_refs.end()) {
    visited_refs.insert(var.variablesReference);
    nodes_budget--;

    dap::VariablesRequest child_req;
    child_req.variablesReference = var.variablesReference;
    auto child_future = session->send(child_req);
    auto child_res = child_future.get();

    if (!child_res.error && !child_res.response.variables.empty()) {
      bool is_array = false;
      if (rv.type_name.find('[') != std::string::npos ||
          (!child_res.response.variables.empty() && child_res.response.variables[0].name.rfind("[", 0) == 0)) {
        is_array = true;
      }

      std::string current_base_type = rv.type_name;
      size_t star = current_base_type.find('*');
      if (star != std::string::npos) current_base_type = current_base_type.substr(0, star);
      while (!current_base_type.empty() && (current_base_type.back() == ' ' || current_base_type.back() == '*'))
        current_base_type.pop_back();

      if (is_array) {
        rv.kind = ValueKind::ARRAY;
        for (const auto &c : child_res.response.variables) {
          rv.elements.push_back(parse_variable(session, c, visited_refs, nodes_budget, depth + 1, current_base_type));
        }
      } else {
        rv.kind = ValueKind::STRUCT;
        for (const auto &c : child_res.response.variables) {
          rv.fields.push_back({c.name, parse_variable(session, c, visited_refs, nodes_budget, depth + 1, current_base_type)});
        }
      }
      return rv;
    }
  }

  if (rv.type_name.find('*') != std::string::npos) {
    rv.kind = ValueKind::POINTER;
  } else {
    rv.kind = ValueKind::PRIMITIVE;
  }
  return rv;
}

// Command line used to launch a DAP adapter by its short name.
static std::vector<std::string> adapter_command(const std::string &adapter) {
  if (adapter == "debugpy") {
    const char *py = (access(".venv/bin/python", X_OK) == 0) ? ".venv/bin/python" : "python3";
    return {py, "-m", "debugpy.adapter"};
  }
  if (adapter == "dlv-dap") return {"dlv", "dap"};
  return {adapter};
}

// Debuggee state shared between DAP event handlers and the stepping loop.
struct DapEventState {
  std::mutex mtx;
  std::condition_variable cv;
  bool is_stopped = false;
  bool is_terminated = false;
  int64_t stopped_tid = 0;
  std::string accumulated_stdout;
};

static void register_event_handlers(dap::Session *session, DapEventState &st,
                                    bool is_python, bool is_go) {
  session->registerHandler([session, is_python, is_go](const dap::InitializedEvent &) {
    if (!is_python) {
      // Breakpoint at entry function to start tracing from user code
      dap::SetFunctionBreakpointsRequest fbp;
      dap::FunctionBreakpoint bp;
      bp.name = is_go ? "main.main" : "main";
      fbp.breakpoints = {bp};
      session->send(fbp).get();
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

// True when a stack frame belongs to the traced source file (or, with no
// source file, to any non-system file).
static bool is_user_source(const std::string &frame_file, const std::string &frame_path,
                           const std::string &src_basename) {
  if (!src_basename.empty()) {
    return frame_file == src_basename || crix::path_basename(frame_path) == src_basename;
  }
  return !frame_file.empty() && frame_path.find("/usr/") == std::string::npos;
}

// Fills record.call_stack and record.variables from the stopped thread's frames.
// Variables are only fetched for the two innermost user frames.
static void capture_frames(dap::Session *session,
                           const std::vector<dap::StackFrame> &frames,
                           const std::string &src_basename,
                           StepRecord &record) {
  std::unordered_set<std::string> seen_vars;

  for (size_t frame_idx = 0; frame_idx < frames.size(); ++frame_idx) {
    const auto &sf = frames[frame_idx];
    StackFrameInfo sfi;
    sfi.id = sf.id;
    sfi.name = sf.name;
    sfi.file = sf.source.value({}).name.value("");
    sfi.line = static_cast<int>(sf.line);
    sfi.col = static_cast<int>(sf.column);

    std::string sf_path = sf.source.value({}).path.value("");

    // Only query variables for user frames within direct call chain
    bool is_user_frame = sf.source.has_value() && !sfi.file.empty() &&
                         (sfi.file == src_basename || sf_path.find("/usr/") == std::string::npos);

    if (is_user_frame && frame_idx < 2) {
      dap::ScopesRequest sc_req;
      sc_req.frameId = sf.id;
      auto sc_res = session->send(sc_req).get();
      if (!sc_res.error) {
        for (const auto &scope : sc_res.response.scopes) {
          if (scope.name != "Locals" && scope.name != "Arguments") continue;
          dap::VariablesRequest vr;
          vr.variablesReference = scope.variablesReference;
          auto vr_res = session->send(vr).get();
          if (vr_res.error) continue;
          for (const auto &v : vr_res.response.variables) {
            std::unordered_set<int64_t> visited_refs;
            int nodes_budget = 128;
            RuntimeValue rv = parse_variable(session, v, visited_refs, nodes_budget, 0, "");
            sfi.variables.push_back({v.name, rv});

            // Include in record.variables (top frame takes precedence)
            if (frame_idx == 0 || seen_vars.find(v.name) == seen_vars.end()) {
              record.variables.push_back({v.name, rv});
              seen_vars.insert(v.name);
            }
          }
        }
      }
    }
    record.call_stack.push_back(sfi);
  }
}

// Applies mid-run overrides scheduled for `step_index` in the debuggee and
// mirrors successful writes into the recorded values.
static void apply_mid_run_overrides(dap::Session *session,
                                    const std::vector<MidRunOverride> &overrides,
                                    size_t step_index, int64_t frame_id,
                                    StepRecord &record) {
  for (const auto &ov : overrides) {
    if (ov.step_index != step_index || ov.var_name.empty() || ov.new_value.empty()) {
      continue;
    }
    dap::EvaluateRequest eval_req;
    eval_req.expression = ov.var_name + " = " + ov.new_value;
    eval_req.frameId = frame_id;
    eval_req.context = "repl";
    auto eval_res = session->send(eval_req).get();
    if (eval_res.error) continue;
    for (auto &vp : record.variables) {
      if (vp.first == ov.var_name) vp.second.raw_value = ov.new_value;
    }
    if (!record.call_stack.empty()) {
      for (auto &vp : record.call_stack[0].variables) {
        if (vp.first == ov.var_name) vp.second.raw_value = ov.new_value;
      }
    }
  }
}

RuntimeResult runtime_analyze_dap(
    const std::string &binary_path,
    const std::string &source_file,
    const std::vector<std::string> &prog_args,
    const RuntimeConfig &config) {
  RuntimeResult result;
  result.trace.source_file = source_file.empty() ? binary_path : source_file;

  dap::initialize();

  std::string adapter = config.adapter_path.empty()
                            ? detect_dap_adapter(source_file)
                            : config.adapter_path;
  const crix::SourceLanguage lang = crix::language_from_path(source_file);
  bool is_python = lang == crix::SourceLanguage::PYTHON ||
                   adapter.find("debugpy") != std::string::npos;
  bool is_go = lang == crix::SourceLanguage::GO;

  crix::PipedChild child = crix::spawn_piped(adapter_command(adapter));
  if (!child.ok()) {
    result.error_message = "Failed to launch DAP adapter process.";
    return result;
  }
  const pid_t pid = child.pid;

  FILE *in_fp = fdopen(child.stdout_fd, "r");
  FILE *out_fp = fdopen(child.stdin_fd, "w");
  if (!in_fp || !out_fp) {
    result.error_message = "Failed to open stream file descriptors for DAP.";
    if (in_fp) fclose(in_fp); else close(child.stdout_fd);
    if (out_fp) fclose(out_fp); else close(child.stdin_fd);
    child.stdin_fd = child.stdout_fd = -1;
    crix::kill_and_reap(child);
    return result;
  }

  auto rw = dap::ReaderWriter::create(
      dap::file(in_fp, true),
      dap::file(out_fp, true)
  );

  auto session = dap::Session::create();
  session->bind(rw);

  DapEventState ev;
  register_event_handlers(session.get(), ev, is_python, is_go);

  // Initialize
  dap::InitializeRequest init_req;
  init_req.clientID = "crix";
  init_req.adapterID = is_python ? "python" : (adapter == "dlv-dap" ? "go" : "lldb");
  init_req.linesStartAt1 = true;
  init_req.columnsStartAt1 = true;
  auto init_res = session->send(init_req).get();
  if (init_res.error) {
    result.error_message = "DAP Initialize failed (" + adapter + "): " + init_res.error.message;
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return result;
  }

  // Launch
  dap::CrixLaunchRequest launch_req;
  launch_req.program = binary_path;
  launch_req.args = prog_args;
  launch_req.stopOnEntry = is_python;
  auto launch_res = session->send(launch_req).get();
  if (launch_res.error) {
    result.error_message = "DAP Launch failed: " + launch_res.error.message;
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return result;
  }

  std::string src_basename = crix::path_basename(source_file);

  size_t step_count = 0;
  int consecutive_non_user_steps = 0;

  while (step_count < config.max_steps) {
    std::unique_lock<std::mutex> lk(ev.mtx);
    int wait_secs = (step_count == 0) ? 10 : 4;
    ev.cv.wait_for(lk, std::chrono::seconds(wait_secs), [&] { return ev.is_stopped || ev.is_terminated; });

    if (ev.is_terminated || !ev.is_stopped) {
      break; // program finished, or timed out waiting for a stop
    }

    ev.is_stopped = false;
    int64_t tid = ev.stopped_tid;
    std::string step_stdout = std::move(ev.accumulated_stdout);
    ev.accumulated_stdout.clear();
    lk.unlock();

    // Query stack trace
    dap::StackTraceRequest st_req;
    st_req.threadId = tid;
    auto st_res = session->send(st_req).get();
    if (st_res.error || st_res.response.stackFrames.empty()) {
      // Step over and continue
      dap::NextRequest nr;
      nr.threadId = tid;
      session->send(nr);
      continue;
    }

    const auto &top = st_res.response.stackFrames[0];
    std::string frame_file = top.source.value({}).name.value("");
    std::string frame_path = top.source.value({}).path.value("");

    if (!is_user_source(frame_file, frame_path, src_basename)) {
      consecutive_non_user_steps++;
      if (consecutive_non_user_steps > 30) {
        // Prevent getting lost in runtime startup/shutdown
        break;
      }
      dap::StepOutRequest so;
      so.threadId = tid;
      session->send(so);
      continue;
    }

    consecutive_non_user_steps = 0;
    step_count++;

    StepRecord record;
    record.step_number = static_cast<int>(step_count);
    record.file = frame_file.empty() ? src_basename : frame_file;
    record.line = static_cast<int>(top.line);
    record.col = static_cast<int>(top.column);
    record.function_name = top.name;
    record.stdout_chunk = step_stdout;

    capture_frames(session.get(), st_res.response.stackFrames, src_basename, record);
    apply_mid_run_overrides(session.get(), config.mid_run_overrides,
                            result.trace.steps.size(), top.id, record);

    // Compute deltas from previous step
    if (!result.trace.steps.empty()) {
      record.delta = compute_delta(result.trace.steps.back(), record);
    } else {
      for (const auto &p : record.variables) {
        record.delta.modified_vars.push_back(p.first);
      }
    }

    result.trace.steps.push_back(record);

    // Advance execution
    if (config.step_into_user_functions) {
      dap::StepInRequest step_in;
      step_in.threadId = tid;
      session->send(step_in);
    } else {
      dap::NextRequest step_next;
      step_next.threadId = tid;
      session->send(step_next);
    }
  }

  // Disconnect cleanly
  dap::DisconnectRequest disc;
  disc.terminateDebuggee = true;
  session->send(disc).get();

  // Tear down in correct order: close transport, destroy session, then terminate DAP
  rw->close();
  session.reset();
  waitpid(pid, nullptr, 0);
  dap::terminate();

  result.success = true;
  return result;
}
