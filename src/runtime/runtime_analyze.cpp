#include "runtime/runtime_analyze.h"
#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/value_utils.h"
#include "runtime/dap_request.h"
#include "runtime/debug_session.h"
#include "runtime/harness_code.h"
#include "runtime/live_locals.h"
#include "runtime/mid_run_edit.h"
#include "runtime/value_reader.h"
#include "static/fact_extractor.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <optional>
#include <unordered_set>
#include <utility>

namespace {

// True when a stack frame belongs to the traced source file (or, with no
// source file, to any non-system file).
bool is_user_source(const std::string &frame_file, const std::string &frame_path,
                    const std::string &src_basename) {
  if (!src_basename.empty()) {
    return frame_file == src_basename || crix::path_basename(frame_path) == src_basename;
  }
  return !frame_file.empty() && frame_path.find("/usr/") == std::string::npos;
}

// The program's global variables, for the functions that use them.
struct Globals {
  crix::harness::GlobalNames names;
  bool python = false;
  std::map<std::string, std::vector<size_t>> used;   // see read_global()
};

Globals globals_of(const std::string &source) {
  Globals g;
  std::string text;
  crix::SourceLanguage lang{};
  if (harness_language_from_path(source, lang) && crix::read_text_file(source, text))
    g.names = {text, lang};
  g.python = lang == crix::SourceLanguage::PYTHON;
  return g;
}

// Fills record.call_stack and record.variables from the stopped thread's frames.
// Variables are only fetched for the two innermost user frames.
void capture_frames(dap::Session *session,
                    const std::vector<dap::StackFrame> &frames,
                    const std::string &src_basename,
                    const LiveLocals &live,
                    bool rust,
                    Globals &globals,
                    StepRecord &record) {
  std::unordered_set<std::string> seen_vars;

  for (size_t frame_idx = 0; frame_idx < frames.size(); ++frame_idx) {
    const auto &sf = frames[frame_idx];
    StackFrameInfo sfi;
    sfi.name = sf.name;
    sfi.file = sf.source.value({}).name.value("");
    sfi.line = static_cast<int>(sf.line);

    std::string sf_path = sf.source.value({}).path.value("");
    if (sfi.file.empty() && !sf_path.empty()) {
      sfi.file = crix::path_basename(sf_path); // debugpy sends only `path`
    }

    // Only query variables for user frames within direct call chain; what starts main is none
    const bool starts_main = sf.name.rfind("__libc_start", 0) == 0 || sf.name == "_start" || sf.name == "start";
    bool is_user_frame = !starts_main && sf.source.has_value() && !sfi.file.empty() &&
                         (sfi.file == src_basename || sf_path.find("/usr/") == std::string::npos);

    auto evaluate = [&](const std::string &expr, const char *context = "variables") {
      dap::EvaluateRequest er;
      er.expression = expr;
      er.frameId = sf.id;
      er.context = context;
      return await_response(session->send(er));
    };
    auto variable_named = [&](const std::string &name) -> std::optional<dap::Variable> {
      const auto res = evaluate(name);
      if (res.error) return std::nullopt;
      dap::Variable v;
      v.name = name;
      v.value = res.response.result;
      v.type = res.response.type;
      v.variablesReference = res.response.variablesReference;
      return v;
    };
    auto variables_of = [&](const dap::Scope &scope) {
      dap::VariablesRequest vr;
      vr.variablesReference = scope.variablesReference;
      const auto res = await_response(session->send(vr));
      return res.error ? std::vector<dap::Variable>{} : real_variables(res.response.variables);
    };
    auto keep = [&](const dap::Variable &v) {
      RuntimeValue rv;
      const std::string type = v.type.value("");
      if (is_vla_grid(type)) {
        rv.type_name = type;
        rv.raw_value = type;
        rv.kind = ValueKind::ARRAY;
        const int first = live.first_vla_size(frame_idx, v.name);
        if (first >= 0)
          read_vla_grid(type, [&](int k) {
            auto res = evaluate("__vla_expr" + std::to_string(first + k));
            return res.error ? 0LL : std::atoll(std::string(res.response.result).c_str());
          }, [&](const std::string &command) {
            auto at = evaluate("&" + v.name);
            const std::string address = at.error ? "" : at.response.result.substr(0, at.response.result.find(' '));
            if (address.rfind("0x", 0) != 0) return std::string();
            auto res = evaluate("`" + command + " " + address, "repl");   // ` = a command, not an expression
            return res.error ? std::string() : std::string(res.response.result);
          }, rv);
      } else {
        rv = read_variable(session, v, rust);
      }
      sfi.variables.push_back({v.name, rv});

      // Include in record.variables (top frame takes precedence)
      if (frame_idx == 0 || seen_vars.find(v.name) == seen_vars.end()) {
        record.variables.push_back({v.name, rv});
        seen_vars.insert(v.name);
      }
    };
    std::vector<std::string> by_name;
    // Globals count as variables of the running function: each function that uses one plans it.
    auto keep_global = [&](dap::Variable v) {
      const size_t scope_end = v.name.find_last_of(":.");   // "::dist", "main.dist"
      if (scope_end != std::string::npos) v.name = v.name.substr(scope_end + 1);
      if (v.name.rfind("crix_h_", 0) == 0 || seen_vars.count(v.name) || !live.is_live(frame_idx, v.name) ||
          !globals.names.used_by(facts::base_function_name(sf.name), v.name)) return;
      RuntimeValue rv = read_global(session, sf.id, v, rust, globals.used[v.name]);
      sfi.variables.push_back({v.name, rv});
      record.variables.push_back({v.name, std::move(rv)});
      seen_vars.insert(v.name);
    };
    if (is_user_frame && frame_idx < 2 && live.must_read_by_name(frame_idx, by_name)) {
      for (const std::string &name : by_name) {
        if (const auto v = variable_named(name)) keep(*v);
      }
    } else if (is_user_frame && frame_idx < 2) {
      dap::ScopesRequest sc_req;
      sc_req.frameId = sf.id;
      auto sc_res = await_response(session->send(sc_req));
      if (!sc_res.error) {
        const bool top = frame_idx == 0 && sf.name != "<module>";
        // By name: a Python module holds hundreds after "from x import *".
        std::vector<dap::Variable> outside;
        if (top)
          for (const std::string &name : globals.names.set_at_top())
            if (globals.names.used_by(facts::base_function_name(sf.name), name))
              if (const auto v = variable_named(name)) outside.push_back(*v);
        for (const auto &scope : sc_res.response.scopes) {
          if (top && !rust && !globals.python && scope.name.rfind("Globals", 0) == 0) outside = variables_of(scope);
          if (scope.name != "Locals" && scope.name != "Arguments") continue;
          for (const auto &v : variables_of(scope))
            if (live.is_live(frame_idx, v.name)) keep(v);
        }
        for (const dap::Variable &v : real_variables(outside)) keep_global(v);
      }
    }
    record.call_stack.push_back(sfi);
  }
}

// Steps through the running program and records what it sees.
class Stepper {
public:
  Stepper(DebugSession &session, const RuntimeConfig &config, RuntimeResult &result)
      : m_debug(session), m_session(session.dap()), m_config(config), m_result(result),
        m_python(session.target().python()), m_rust(session.target().rust()),
        m_source(crix::path_basename(session.target().source)), m_return_types(session.target().return_types()),
        m_globals(globals_of(session.target().source)),
        m_live(session.target().shows_uninitialized() ? config.graph : nullptr, m_rust) {}

  // Until the program ends, crashes or hangs, or max_steps.
  RunEnding run() {
    const std::vector<StepRecord> &steps = m_result.trace.steps;
    int outside = 0;   // stops in a row outside the traced file
    while (steps.size() < m_config.max_steps) {
      // A slow start is the machine's; a line that takes long is the answer's.
      const Stop stop = m_debug.wait_for_stop(std::chrono::seconds(steps.empty() ? 60 : 20));
      m_output += stop.output;
      if (stop.kind != Stop::STOPPED) {
        if (stop.kind == Stop::CRASHED) record_crash(stop.thread);
        if (!steps.empty()) m_result.trace.steps.back().stdout_chunk += m_output;
        if (stop.kind == Stop::STALLED) return {RunEnding::STALLED, ""};
        return {stop.reason.empty() ? RunEnding::FINISHED : RunEnding::CRASHED, stop.reason};
      }

      dap::StackTraceRequest st_req;
      st_req.threadId = stop.thread;
      const auto st_res = await_response(m_session->send(st_req));
      if (st_res.error || st_res.response.stackFrames.empty()) {
        skip<dap::NextRequest>(stop.thread);
        continue;
      }
      const std::vector<dap::StackFrame> &frames = st_res.response.stackFrames;
      const dap::Source source = frames[0].source.value({});
      if (!is_user_source(source.name.value(""), source.path.value(""), m_source)) {
        if (++outside > 30) return {};   // lost in the runtime's startup or shutdown
        skip<dap::StepOutRequest>(stop.thread);
        continue;
      }
      // Harness helpers (crix_h_list, crix_h_tree, ...) build inputs; never record them,
      // nor what they call (node constructors): step out until no helper is on the stack.
      if (std::any_of(frames.begin(), frames.end(),
                      [](const dap::StackFrame &f) { return f.name.find("crix_h_") != std::string::npos; })) {
        skip<dap::StepOutRequest>(stop.thread);
        continue;
      }
      outside = 0;
      record(frames);
      m_direct = true;
      m_debug.advance<dap::StepInRequest>(stop.thread);
    }
    return {RunEnding::STEP_LIMIT, ""};
  }

private:
  using Stop = DebugSession::Stop;

  // Moves on without recording this stop.
  template <typename Request> void skip(int64_t thread) {
    m_direct = false;
    m_debug.advance<Request>(thread);
  }

  // The state it crashed in, seen from the answer's innermost function.
  void record_crash(int64_t thread) {
    dap::StackTraceRequest req;
    req.threadId = thread;
    const auto res = await_response(m_session->send(req));
    if (res.error) return;
    std::vector<dap::StackFrame> frames = res.response.stackFrames;
    const auto user = std::find_if(frames.begin(), frames.end(), [&](const dap::StackFrame &f) {
      const dap::Source source = f.source.value({});
      return is_user_source(source.name.value(""), source.path.value(""), m_source);
    });
    if (user == frames.end() || user->name.find("crix_h_") != std::string::npos) return;
    frames.erase(frames.begin(), user);
    m_direct = false;
    record(frames);
  }

  void record(const std::vector<dap::StackFrame> &frames) {
    std::vector<StepRecord> &steps = m_result.trace.steps;
    const dap::StackFrame &top = frames[0];
    StepRecord rec;
    rec.step_number = static_cast<int>(steps.size()) + 1;
    rec.file = top.source.value({}).name.value("");
    if (rec.file.empty()) rec.file = m_source;
    rec.line = static_cast<int>(top.line);
    rec.function_name = top.name;
    rec.stdout_chunk = std::exchange(m_output, {});

    // Return registers hold a call's value only if nothing ran since it ended:
    // not when the debugger had to go on to the caller's next line.
    if (!steps.empty() && m_direct) {
      const StepRecord &prev = steps.back();
      if (prev.call_stack.size() == frames.size() + 1 && prev.call_stack[1].name == top.name &&
          (m_python || prev.call_stack[1].line == rec.line))
        rec.return_value = read_return_value(m_session, top.id, prev.function_name, m_python, m_return_types);
    }

    m_live.enter(frames);
    capture_frames(m_session, frames, m_source, m_live, m_rust, m_globals, rec);
    apply_edits(frames, rec);

    if (!steps.empty()) {
      rec.delta = compute_delta(steps.back(), rec);
    } else {
      for (const auto &p : rec.variables) rec.delta.modified_vars.push_back(p.first);
    }
    steps.push_back(std::move(rec));
  }

  // Writes the edits asked for at this step, then reads the frames again: the
  // step shows what the program holds now, not what was asked for.
  void apply_edits(const std::vector<dap::StackFrame> &frames, StepRecord &rec) {
    const size_t step = m_result.trace.steps.size();
    bool wrote = false;
    for (const MidRunOverride &ov : m_config.mid_run_overrides) {
      if (ov.step_index != step || !valid_mid_run_edit(ov)) continue;
      MidRunEdit edit{ov, false, recorded_value(rec, ov.var_name), ""};
      edit.applied = write_value(m_session, frames[0].id, ov);
      wrote |= edit.applied;
      m_result.edits.push_back(edit);
    }
    if (!wrote) return;
    rec.variables.clear();
    rec.call_stack.clear();
    capture_frames(m_session, frames, m_source, m_live, m_rust, m_globals, rec);
    for (MidRunEdit &edit : m_result.edits)
      if (edit.request.step_index == step) edit.after = recorded_value(rec, edit.request.var_name);
  }

  DebugSession &m_debug;
  dap::Session *const m_session;
  const RuntimeConfig &m_config;
  RuntimeResult &m_result;
  const bool m_python, m_rust;
  const std::string m_source;   // base name of the traced file
  const std::map<std::string, std::string> m_return_types;
  Globals m_globals;
  LiveLocals m_live;
  std::string m_output;         // printed since the last recorded step
  bool m_direct = false;        // the last recorded step is the one just before this stop
};

}  // namespace

RuntimeResult runtime_analyze_dap(
    const std::string &binary_path,
    const std::string &source_file,
    const RuntimeConfig &config) {
  RuntimeResult result;
  result.trace.source_file = source_file.empty() ? binary_path : source_file;

  DebugSession session({binary_path, source_file,
                        config.adapter_path.empty() ? detect_dap_adapter(source_file) : config.adapter_path,
                        crix::language_from_path(source_file), config.stdin_path});
  result.error_message = session.start();
  if (!result.error_message.empty()) return result;

  result.trace.ending = Stepper(session, config, result).run();
  result.error_message = session.finish();
  if (result.error_message.empty() && result.trace.steps.empty() && result.trace.ending.how == RunEnding::STALLED)
    result.error_message = "The debug adapter stopped answering.";
  result.success = result.error_message.empty();
  return result;
}
