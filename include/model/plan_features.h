#ifndef CRIX_PLAN_FEATURES_H
#define CRIX_PLAN_FEATURES_H

// Inputs of the render-plan model, computed once here and used both by the
// runtime (PlanModel) and, dumped by crix-features, by training: Python never
// re-implements a feature, so training and inference see identical numbers.
//
// Program input (once per program), from the live-LSP ProgramGraph:
//   tokens   the source's lexemes. A lexeme that is an occurrence of a graph
//            symbol is name-free: it carries the symbol's index (an anonymous
//            identity, randomly permuted in training) and its role (kind,
//            definition, parameter); other lexemes (keywords, operators,
//            library names like push_back / heappush) are hashed.
//   nodes    one per graph symbol: kind, parameter flag, hashed hover-text
//            lexemes (declared type), and the tokens of its occurrences.
// Function input (once per function, over every step where it runs), one row
// per variable: the function's own, then those of its callers shown with it.
//   node     the graph symbol the variable resolves to (-1 = none)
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
#include "static/program_graph.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace plan {

constexpr int VERSION = 2;

constexpr int LEX_VOCAB = 4096;     // hashed lexemes; ids < LEX_SPECIAL are reserved
constexpr int LEX_PAD = 0, LEX_NUM0 = 1, LEX_NUM1 = 2, LEX_NUM_SMALL = 3, LEX_NUM_BIG = 4, LEX_STR = 5,
              LEX_CHAR = 6, LEX_SPECIAL = 8;
constexpr int MAX_TOKENS = 2048;
constexpr int MAX_NODES = 256;
constexpr int HOVER_LEN = 16;       // hashed lexemes of a node's hover text
constexpr int TOKEN_ROLES = 1 + 5 * 2 * 2;  // 0 = not a symbol, else 1 + kclass*4 + is_def*2 + param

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

struct ProgramInput {
  int T = 0, N = 0;
  std::vector<int32_t> tok_lex;     // [T]
  std::vector<int32_t> tok_sym;     // [T] symbol index, -1 = none
  std::vector<int32_t> tok_role;    // [T]
  std::vector<int32_t> node_kind;   // [N] kind class 0..4
  std::vector<int32_t> node_param;  // [N]
  std::vector<int32_t> node_hover;  // [N * HOVER_LEN]
};

struct Rel {
  int32_t rel, from, to;
  float weight;
};

struct FunctionInput {
  std::string function;             // bare name (not a model input)
  std::vector<std::string> names;   // [V]   (not a model input)
  std::vector<std::string> var_function;   // [V] declaring function (not a model input)
  int V = 0, S = 0;
  std::vector<int32_t> var_node;    // [V]
  std::vector<int32_t> var_own;     // [V]
  std::vector<int32_t> var_flags;   // [V]
  std::vector<int32_t> var_type;    // [V * TYPE_LEN]
  std::vector<int32_t> snap_cat;    // [S * V * NUM_CAT]
  std::vector<int32_t> snap_seen;   // [S * V]
  std::vector<Rel> rels;
};

// Hash of a lexeme into [LEX_SPECIAL, LEX_VOCAB).
int32_t hash_lexeme(const std::string &lexeme);

// Language-neutral lexer: identifiers, numbers, strings, operators; comments
// dropped. Each lexeme is (line, byte column, text).
struct Lexeme {
  int line, col;
  std::string text;
};
std::vector<Lexeme> lex(const std::string &source, const std::string &language);

ProgramInput program_input(const ProgramGraph &g);

// One input per function that runs in the trace, in order of first appearance.
std::vector<FunctionInput> function_inputs(const ExecutionTrace &trace, const ProgramGraph &g,
                                           const std::vector<facts::StepFacts> &step_facts);

// The snapshots the model reads: up to RUN_SNAPSHOTS of S, evenly spaced.
std::vector<int> run_snapshots(int S);

// Debugger internals shown as variables ("(Return Value)"): never planned.
bool is_pseudo_variable(const std::string &name);

std::string to_json(const ProgramInput &p);
std::string to_json(const FunctionInput &f);

}  // namespace plan

#endif  // CRIX_PLAN_FEATURES_H
