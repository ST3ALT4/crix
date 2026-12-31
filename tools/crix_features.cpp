// crix-features: dev tool that traces a program with the normal crix pipeline
// and dumps, per step, what the render-plan model sees. Training and
// evaluation scripts in model/ read this output, so Python never
// re-implements a feature.
//
// Usage: crix-features [options] (<source> | --arena=SPEC.json [--harness-out=PATH])
// One JSON object per sampled step:
//   {"program", "step", "function", "vars": [{"name", ...}]}
// --values      adds the step's "line" and, per variable, the debugger's
//               "type", "value" (raw text), "len" (element count) and "shape"
//               (kind, array_dim, self_ref_fields, has_cycle), for the offline
//               labeller (model/data/autolabel.py). Never model inputs.
// --plan-inputs adds the model's exact inputs (src/model/plan_features.cpp):
//               a {"plan_program": {...}} line with their version and, after
//               the steps, one {"plan_function": {...}} line per function.
// --model=DIR   also runs the model from DIR: a {"plan": {...}} line per
//               function (per variable: layout, display, target name, primary
//               score, and the raw logits), for parity checks and evaluation.
// --arena=SPEC.json traces a LeetCode-style snippet through the LeetCode harness
//               (runtime/harness_generator.h) instead of a source file;
//               "program" is then the harness, written to --harness-out=PATH
//               when given (else a /tmp/crix_arena_* file).

#include "common/doctor.h"
#include "common/value_utils.h"
#include "model/plan_features.h"
#include "model/plan_model.h"
#include "runtime/harness_generator.h"
#include "runtime/trace_pipeline.h"

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::string q(const std::string &s) { return "\"" + crix::json_escape(s) + "\""; }

// Labeller-only value shape (never a model input): "kind:K array_dim:D self_ref_fields:N has_cycle:C".
int self_ref_fields(const std::string &bare, const std::vector<std::pair<std::string, RuntimeValue>> &fields) {
  int n = 0;
  for (const auto &f : fields) {
    const std::string fb = crix::bare_type_name(f.second.type_name);
    if (!bare.empty() && fb == bare &&
        (f.second.kind == ValueKind::POINTER || f.second.type_name.find('*') != std::string::npos ||
         f.second.raw_value.find("0x") != std::string::npos))
      ++n;
  }
  return n;
}

std::string shape(const StepRecord &step, const RuntimeValue &v) {
  const char *kind = v.type_name.find('*') != std::string::npos ? "POINTER"
                     : v.kind == ValueKind::ARRAY                ? "ARRAY"
                     : v.kind == ValueKind::STRUCT               ? "STRUCT"
                     : v.kind == ValueKind::POINTER              ? "POINTER"
                     : v.kind == ValueKind::PRIMITIVE            ? "PRIMITIVE"
                                                                 : "OTHER";
  const int dim = v.kind != ValueKind::ARRAY ? 0 : (!v.elements.empty() && v.elements[0].kind == ValueKind::ARRAY) ? 2 : 1;
  const std::string bare = crix::bare_type_name(v.type_name);
  int srf = self_ref_fields(bare, v.fields);
  if (srf == 0 && v.fields.empty() && !bare.empty() && (v.kind == ValueKind::POINTER || v.type_name.find('*') != std::string::npos))
    for (const auto &o : step.variables)
      if (crix::bare_type_name(o.second.type_name) == bare && (srf = self_ref_fields(bare, o.second.fields)) > 0) break;
  // cycle among the step's same-typed pointers (address -> field addresses)
  std::unordered_map<std::string, std::vector<std::string>> adj;
  for (const auto &o : step.variables) {
    if (bare.empty() || crix::bare_type_name(o.second.type_name) != bare) continue;
    const std::string a = crix::extract_hex_address(o.second.raw_value);
    if (a.empty() || crix::is_null_address(a)) continue;
    for (const auto &f : o.second.fields) {
      const std::string b = crix::extract_hex_address(f.second.raw_value);
      if (crix::bare_type_name(f.second.type_name) == bare && !b.empty() && !crix::is_null_address(b)) adj[a].push_back(b);
    }
  }
  std::unordered_map<std::string, int> state;   // 1 = on stack, 2 = done
  bool cycle = false;
  auto dfs = [&](auto &self, const std::string &u) -> void {
    state[u] = 1;
    for (const auto &w : adj[u]) {
      if (cycle) return;
      if (state[w] == 1) { cycle = true; return; }
      if (state[w] == 0) self(self, w);
    }
    state[u] = 2;
  };
  for (const auto &kv : adj)
    if (!cycle && state[kv.first] == 0) dfs(dfs, kv.first);
  return std::string("kind:") + kind + " array_dim:" + std::to_string(dim) + " self_ref_fields:" + std::to_string(srf) +
         " has_cycle:" + (cycle ? "1" : "0");
}

int usage() {
  std::cerr << "usage: crix-features [--max-steps=N] [--values] [--plan-inputs] [--model=DIR] "
               "(<source> | --arena=SPEC.json [--harness-out=PATH])\n";
  return 2;
}

} // namespace

int main(int argc, char **argv) {
  crix::extend_path();
  TracePipelineConfig cfg;
  cfg.skip_plan = true;
  cfg.settle = false;
  std::string model_dir, arena_spec, harness_out;
  bool values = false, plan_inputs = false;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a.rfind("--max-steps=", 0) == 0) {
      cfg.max_steps = static_cast<size_t>(std::max(1, std::atoi(a.c_str() + 12)));
    } else if (a.rfind("--model=", 0) == 0) {
      model_dir = a.substr(8);
    } else if (a == "--settle") {   // with --model: the layouts as crix draws them
      cfg.settle = true;
    } else if (a == "--values") {
      values = true;
    } else if (a == "--plan-inputs") {
      plan_inputs = true;
    } else if (a.rfind("--arena=", 0) == 0) {
      arena_spec = a.substr(8);
    } else if (a.rfind("--harness-out=", 0) == 0) {
      harness_out = a.substr(14);
    } else if (!a.empty() && a[0] != '-' && cfg.source_path.empty()) {
      cfg.source_path = a;
    } else {
      return usage();
    }
  }
  GeneratedHarness h;   // a harness in /tmp lives until the end
  if (!arena_spec.empty()) {   // a LeetCode-style snippet, wrapped exactly as crix does
    if (!cfg.source_path.empty()) return usage();
    HarnessSpec spec;
    std::string err;
    if (!load_harness_spec(arena_spec, spec, err)) {
      std::cerr << "crix-features: " << err << "\n";
      return 1;
    }
    h = generate_harness(spec, harness_out);
    if (!h.success) {
      std::cerr << "crix-features: harness: " << h.error << "\n";
      return 1;
    }
    cfg.source_path = h.source_path;
  }
  if (cfg.source_path.empty()) return usage();

  PlanModel model;
  if (!model_dir.empty()) {
    std::string err;
    if (!model.load(model_dir, err)) {
      std::cerr << "crix-features: " << err << "\n";
      return 1;
    }
    cfg.model = &model;
    cfg.skip_plan = false;
  }

  TracePipelineResult res = run_trace_pipeline(cfg);
  if (!res.success()) {
    std::cerr << "crix-features: " << res.error_message << "\n";
    return 1;
  }
  const ExecutionTrace &trace = res.trace;

  if (plan_inputs) std::cout << "{\"plan_program\": {\"version\":" << plan::VERSION << "}}\n";

  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const StepRecord &step = trace.steps[si];
    if (step.variables.empty()) continue;

    std::cout << "{\"program\": " << q(cfg.source_path) << ", \"step\": " << step.step_number << ", \"function\": " << q(step.function_name);
    if (values) std::cout << ", \"line\": " << step.line;
    std::cout << ", \"vars\": [";
    for (size_t vi = 0; vi < step.variables.size(); ++vi) {
      const std::string &name = step.variables[vi].first;
      std::cout << (vi ? ", " : "") << "{\"name\": " << q(name);
      if (values) {
        const RuntimeValue &rv = step.variables[vi].second;
        std::cout << ", \"type\": " << q(rv.type_name) << ", \"value\": " << q(rv.raw_value)
                  << ", \"len\": " << rv.elements.size() << ", \"shape\": " << q(shape(step, rv));
      }
      std::cout << "}";
    }
    std::cout << "]";
    std::cout << "}\n";
  }
  if (!plan_inputs && !model.loaded()) return 0;

  const std::vector<plan::FunctionInput> inputs = plan::function_inputs(trace, res.step_facts);
  if (plan_inputs)
    for (const auto &f : inputs) std::cout << "{\"plan_function\": " << plan::to_json(f) << "}\n";
  if (!model.loaded()) return 0;
  for (size_t k = 0; k < inputs.size() && k < res.function_plans.size(); ++k) {
    const FunctionPlan &fp = res.function_plans[k];
    const PlanLogits l = model.run_function(inputs[k]);
    std::cout << std::setprecision(9) << "{\"plan\": {\"function\": " << q(fp.function) << ", \"primary\": "
              << (fp.primary >= 0 ? q(fp.vars[static_cast<size_t>(fp.primary)].name) : "null") << ", \"vars\": [";
    for (size_t i = 0; i < fp.vars.size(); ++i) {
      const VarPlan &v = fp.vars[i];
      std::cout << (i ? ", " : "") << "{\"name\": " << q(v.name) << ", \"own\": " << (fp.own[i] ? 1 : 0)
                << ", \"layout\": " << q(layout_name(v.layout)) << ", \"display\": " << q(display_name(v.display))
                << ", \"target\": " << (v.target >= 0 ? q(fp.vars[static_cast<size_t>(v.target)].name) : "null") << "}";
    }
    std::cout << "]";
    auto floats = [](const char *key, const std::vector<float> &x) {
      std::cout << ", \"" << key << "\": [";
      for (size_t i = 0; i < x.size(); ++i) std::cout << (i ? "," : "") << x[i];
      std::cout << "]";
    };
    floats("layout", l.layout);
    floats("display", l.display);
    floats("target", l.target);
    floats("primary_score", l.primary);
    std::cout << "}}\n";
  }
  return 0;
}
