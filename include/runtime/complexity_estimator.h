#ifndef COMPLEXITY_ESTIMATOR_H
#define COMPLEXITY_ESTIMATOR_H

#include "common/trace_model.h"
#include <string>

struct ComplexityHint {
  std::string big_o;         // e.g. "O(n²)"
  std::string reasoning;     // short human-readable note
};

// `primary_var`: the structure whose size counts as n ("" = the most written one).
ComplexityHint estimate_complexity(const ExecutionTrace &trace, const std::string &primary_var = "");

#endif // COMPLEXITY_ESTIMATOR_H
