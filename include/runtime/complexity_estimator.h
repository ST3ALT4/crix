#ifndef COMPLEXITY_ESTIMATOR_H
#define COMPLEXITY_ESTIMATOR_H

#include "common/trace_model.h"
#include <string>

struct ComplexityHint {
  std::string big_o;         // e.g. "O(n²)"
  std::string reasoning;     // short human-readable note
  int input_size    = 0;     // detected n (max element count of primary var)
  int total_ops     = 0;     // total array mutations + modified_vars entries
  int total_steps   = 0;
};

class ComplexityEstimator {
public:
  // Analyse the full trace and return a heuristic complexity estimate.
  // primaryVarName: the main array/collection variable name to measure n from.
  // If empty the estimator picks the variable with the most mutations.
  static ComplexityHint estimate(const ExecutionTrace &trace,
                                 const std::string &primaryVarName = "");
};

#endif // COMPLEXITY_ESTIMATOR_H
