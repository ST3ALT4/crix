#ifndef VAR_SCORER_H
#define VAR_SCORER_H

#include "trace_model.h"
#include <string>
#include <vector>

struct VarScore {
  std::string name;
  int score = 0;    // Higher = more likely to be the primary DS
  std::string reason; // debug annotation
};

class VarScorer {
public:
  // Rank every variable in `step` using trace-wide mutation history and LSP
  // metadata. Returns list sorted descending by score (best candidate first).
  static std::vector<VarScore> rank(const StepRecord &step,
                                    const ExecutionTrace &trace);

  // Convenience: return just the name of the top-ranked variable, or "" if
  // the step has no variables.
  static std::string best(const StepRecord &step, const ExecutionTrace &trace);
};

#endif // VAR_SCORER_H
