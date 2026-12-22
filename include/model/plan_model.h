#ifndef CRIX_PLAN_MODEL_H
#define CRIX_PLAN_MODEL_H

// The render-plan model (model/plan/), run with ONNX Runtime. There is no
// rule-based fallback: without a model, CRIX refuses to visualize.
//
// A model directory holds plan.json, function.onnx and, for a model that
// reads the code ("kind": "bert"), program.onnx (model/plan/export_onnx.py).
// A "gcn" model reads only the trace and the fact flags / relations.

#include "common/trace_model.h"
#include "model/plan_features.h"
#include "model/render_plan.h"
#include "static/fact_extractor.h"
#include "static/program_graph.h"

#include <memory>
#include <string>
#include <vector>

// Raw model outputs for one function with V variables.
struct PlanLogits {
  std::vector<float> layout;    // [V * NUM_LAYOUTS]
  std::vector<float> display;   // [V * NUM_DISPLAYS]
  std::vector<float> target;    // [V * (V + 1)], last column = none
  std::vector<float> primary;   // [V]
};

// Logits of all functions -> valid plans: a SCALAR is never a STRUCTURE or a
// NODE_MARKER, a target is always a drawn structure, the primary is one too.
std::vector<FunctionPlan> decode_functions(const std::vector<plan::FunctionInput> &inputs,
                                           const std::vector<PlanLogits> &logits);

// One plan per trace step: every variable as its declaring function decided.
std::vector<RenderPlan> step_plans(const ExecutionTrace &trace, const std::vector<FunctionPlan> &functions);

class PlanModel {
public:
  PlanModel();
  ~PlanModel();
  PlanModel(const PlanModel &) = delete;
  PlanModel &operator=(const PlanModel &) = delete;

  // Loads <dir>/plan.json, function.onnx and, if needed, program.onnx. False with `error` set if
  // anything is missing or does not match this build's feature version.
  bool load(const std::string &dir, std::string &error);
  bool loaded() const;

  // Default model directory: $CRIX_MODEL_DIR, else models/plan next to the
  // executable's parent (<exe>/../models/plan), else ./models/plan.
  static std::string default_dir();

  // One plan per function that runs in the trace.
  std::vector<FunctionPlan> plan_functions(const ExecutionTrace &trace, const ProgramGraph &graph,
                                           const std::vector<facts::StepFacts> &step_facts) const;

  std::vector<float> encode_program(const ProgramGraph &graph, int &num_nodes) const;
  PlanLogits run_function(const plan::FunctionInput &f, const std::vector<float> &node_emb, int num_nodes) const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_;
};

// Runs the whole input side for a trace: program graph (live LSP) + facts.
struct PlanInputs {
  ProgramGraph graph;
  std::vector<facts::StepFacts> step_facts;
};
PlanInputs compute_plan_inputs(const ExecutionTrace &trace, const std::string &source_path,
                               const ProgramGraph *prebuilt_graph = nullptr);

#endif  // CRIX_PLAN_MODEL_H
