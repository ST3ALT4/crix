#ifndef CRIX_PLAN_FEATURES_H
#define CRIX_PLAN_FEATURES_H

// Inputs of the render-plan model, computed once here and used both by the
// runtime (PlanModel) and, dumped by crix-features, by training: Python never
// re-implements a feature, so training and inference see identical numbers.
//
// Function input (once per function, over every step where it runs), one row
// per variable: the function's own, then those of its callers shown with it.
//   own      declared by this function (else by a caller)
//   flags    fact_extractor flag bits
//   type     hashed lexemes of the debugger's type name
//   snapshots  distinct states of the variables during the run: categorical
//            runtime-shape and fact features (CAT_SIZES), and whether the
//            variable was visible
//   rels     {relation, from, to, weight}: the fact_extractor relations and
//            POINTS_INTO, weighted by the share of steps where they hold, and
//            NODE_OF, which looks at the whole trace

#include "common/trace_model.h"
#include "static/fact_extractor.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace plan {

constexpr int VERSION = 2;

constexpr int LEX_VOCAB = 4096;     // hashed lexemes of type names; ids < LEX_SPECIAL are reserved
constexpr int LEX_PAD = 0, LEX_NUM0 = 1, LEX_NUM1 = 2, LEX_NUM_SMALL = 3, LEX_NUM_BIG = 4, LEX_STR = 5,
              LEX_CHAR = 6, LEX_SPECIAL = 8;

constexpr int MAX_VARS = 64;
constexpr int MAX_SNAPSHOTS = 64;   // kept per function
constexpr int RUN_SNAPSHOTS = 16;   // read by the model
constexpr int TYPE_LEN = 8;         // hashed lexemes of a variable's type name
constexpr int NUM_FLAGS = facts::NUM_FLAGS;
constexpr int REL_POINTS_INTO = facts::NUM_RELATIONS;   // from's pointer / object is a node of to's structure now
// Share of from's nodes that are part of to's structure at any step of the
// trace. A node built in a helper is linked into its structure only later.
constexpr int REL_NODE_OF = facts::NUM_RELATIONS + 1;
constexpr int NUM_RELATIONS = facts::NUM_RELATIONS + 2;

// Categorical snapshot features, in this order; values are in [0, size).
enum Cat {
  CAT_KIND,          // ValueKind
  CAT_NULL,          // null pointer / None / nil
  CAT_DIMS,          // array nesting 0..3
  CAT_LEN,           // element count bucket
  CAT_ELEM_KIND,     // first element's ValueKind + 1 (0 = none)
  CAT_FIELDS,        // struct field count bucket
  CAT_SELF_FIELDS,   // fields of the struct's own type (links), bucket
  CAT_CHILD_LIST,    // a field that is a list of same-typed nodes
  CAT_REACH,         // nodes reachable through self-typed links, bucket
  CAT_CHANGED,       // value changed since the previous step
  CAT_ELEM_WRITE,    // an element was written this step
  CAT_INNER,         // list of int lists: n/a, not indices of the outer list, indices, symmetric indices
  CAT_RECT,          // list of lists: n/a, rows differ in length, rows are equally long
  CAT_INT_VALUE,     // integer value bucket (negative / 0 / 1 / small / large / not an integer)
  CAT_WRITES,        // facts: writes bucket 0..3
  CAT_DELTA,         // facts: sign of change + 1
  CAT_TREND,         // facts: trend + 1
  CAT_IN_BOUNDS,     // facts: in_bounds + 1
  CAT_DEPTH,         // call-stack depth bucket
  NUM_CAT
};
extern const int CAT_SIZES[NUM_CAT];

struct Rel {
  int32_t rel, from, to;
  float weight;
};

struct FunctionInput {
  std::string function;             // bare name (not a model input)
  std::vector<std::string> names;   // [V]   (not a model input)
  std::vector<std::string> var_function;   // [V] declaring function (not a model input)
  int V = 0, S = 0;
  std::vector<int32_t> var_own;     // [V]
  std::vector<int32_t> var_flags;   // [V]
  std::vector<int32_t> var_type;    // [V * TYPE_LEN]
  std::vector<int32_t> snap_cat;    // [S * V * NUM_CAT]
  std::vector<int32_t> snap_seen;   // [S * V]
  std::vector<Rel> rels;
};

// One input per function that runs in the trace, in order of first appearance.
std::vector<FunctionInput> function_inputs(const ExecutionTrace &trace,
                                           const std::vector<facts::StepFacts> &step_facts);

// The snapshots the model reads: up to RUN_SNAPSHOTS of S, evenly spaced.
std::vector<int> run_snapshots(int S);

// Debugger internals shown as variables ("(Return Value)"): never planned.
bool is_pseudo_variable(const std::string &name);

std::string to_json(const FunctionInput &f);

}  // namespace plan

#endif  // CRIX_PLAN_FEATURES_H
