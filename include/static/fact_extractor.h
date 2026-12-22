#ifndef CRIX_FACT_EXTRACTOR_H
#define CRIX_FACT_EXTRACTOR_H

// Program facts for the detection models: what the source does with each
// variable (static, from a language-agnostic lexical pass scoped by the
// trace's functions) and how its value moves (dynamic, from the trace).
// Facts are name-free: the models see flag bits and relations between the
// variables of a step, never identifiers. Same idea as typed program-graph
// edges (Allamanis et al. 2018) used as attention biases (GREAT, Hellendoorn
// et al. 2020).

#include "common/language.h"
#include "common/trace_model.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace facts {

// Static per-(function, variable) flags.
enum Flag : uint32_t {
  SUBSCRIPTED   = 1u << 0,   // x[...]
  SUBSCRIPT     = 1u << 1,   // used inside someone's [...]
  ACCUMULATED   = 1u << 2,   // x += expr, x = x op y, x = max(x, ..)
  INCREMENTED   = 1u << 3,   // x++, x += 1, x -= 1
  COMPARED      = 1u << 4,   // operand of < > <= >= == !=
  PRINTED       = 1u << 5,   // argument of a print call / output stream
  RETURNED      = 1u << 6,   // in a return statement
  LOOP_HEADER   = 1u << 7,   // in a for/while header
  FIELD_STEP    = 1u << 8,   // x = y.f / y->f (walks a linked structure)
  ALLOCATES     = 1u << 9,   // x = new / malloc / make / Type(...) / Type{...}
  ELEM_WRITTEN  = 1u << 10,  // x[...] = ...
  FIELD_WRITTEN = 1u << 11,  // x.f = ... / x->f = ...
  ARG_TO_FN     = 1u << 12,  // passed to a function of the program
  PUSHED        = 1u << 13,  // x.push / append / push_back / add / offer / heappush(x
  POPPED_BACK   = 1u << 14,  // x.pop() / pop_back / removeLast
  POPPED_FRONT  = 1u << 15,  // popleft / pop_front / poll / pop(0) / x = x[1:]
  HEAP_OP       = 1u << 16,  // heapq.* / heap.Push / priority-queue ops
  ITERATED      = 1u << 17,  // for v in x / range over x
  PARAM         = 1u << 18,  // declared in the function's header
  NUM_FLAGS     = 19,
};

// Relations between two variables of the same function (from -> to).
enum Relation : int {
  INDEXES = 0,         // from appears inside to[...]
  COMPARED_WITH = 1,   // from and to are compared (both directions emitted)
  ASSIGNED_FROM = 2,   // from = ... to ...
  FIELD_STEP_OF = 3,   // from = to.f / to->f
  ITERATES = 4,        // for from in to
  CO_ARG = 5,          // passed together to the same call (both directions)
  ALIAS = 6,           // dynamic: same pointer/address value in this step
  NUM_RELATIONS = 7,
};

struct VarFacts {
  uint32_t flags = 0;
  int writes = 0;  // assignments seen in the source
};

struct ProgramFacts {
  // key: (function base name, variable name)
  std::map<std::pair<std::string, std::string>, VarFacts> vars;
  // (relation, function base name, from, to)
  std::vector<std::tuple<int, std::string, std::string, std::string>> rels;
};

// Per step: one entry per step.variables (same order) and step relations as
// indices into step.variables.
struct StepFacts {
  struct Var {
    uint32_t flags = 0;
    int writes = 0;     // bucketed: 0, 1, 2 (2-3), 3 (4+)
    int delta = 0;      // sign of the numeric change since this variable's last value: -1/0/1
    int trend = 0;      // sign of (#increases - #decreases) so far in this frame
    int in_bounds = -1; // value is within [0, len] of an INDEXES partner in the step: 1/0, -1 = n/a
  };
  std::vector<Var> vars;
  std::vector<std::array<int, 3>> rels;  // {relation, from, to}
};

std::string base_function_name(const std::string &fn);

ProgramFacts extract_static(const std::string &source_text, crix::SourceLanguage lang, const ExecutionTrace &trace);
std::vector<StepFacts> compute_step_facts(const ProgramFacts &pf, const ExecutionTrace &trace);

}  // namespace facts

#endif  // CRIX_FACT_EXTRACTOR_H
