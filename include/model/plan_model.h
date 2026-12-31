#ifndef CRIX_PLAN_MODEL_H
#define CRIX_PLAN_MODEL_H

// The render-plan model (model/plan/), run with ONNX Runtime. There is no
// rule-based fallback: without a model, CRIX refuses to visualize.
//
// A model directory holds plan.json and function.onnx (model/plan/export_onnx.py).
// The model reads the trace and the facts, never the code or a name.

#include "common/trace_model.h"
#include "model/plan_features.h"
#include "model/render_plan.h"
#include "static/fact_extractor.h"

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

// Corrects layouts that contradict the variable's type: a std::map is no array, and a node
// that holds a list of nodes no binary tree. The model sees a type only as hashed words.
// What is drawn, and which markers point where, stays as the model decided.
void settle_layouts(const ExecutionTrace &trace, std::vector<FunctionPlan> &functions);

// One plan per trace step: every variable as its declaring function decided.
std::vector<RenderPlan> step_plans(const ExecutionTrace &trace, const std::vector<FunctionPlan> &functions);

class PlanModel {
public:
  PlanModel();
  ~PlanModel();
  PlanModel(const PlanModel &) = delete;
  PlanModel &operator=(const PlanModel &) = delete;

  // Loads <dir>/plan.json and function.onnx (dir "" = default_dir()). False with `error` set if
  // anything is missing or does not match this build's feature version.
  bool load(const std::string &dir, std::string &error);
  bool loaded() const;

  // Default model directory: $CRIX_MODEL_DIR, else models/plan next to the
  // executable's parent (<exe>/../models/plan), else ./models/plan.
  static std::string default_dir();

  // One plan per function that runs in the trace.
  std::vector<FunctionPlan> plan_functions(const ExecutionTrace &trace,
                                           const std::vector<facts::StepFacts> &step_facts) const;

  PlanLogits run_function(const plan::FunctionInput &f) const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_;
};

#endif  // CRIX_PLAN_MODEL_H
