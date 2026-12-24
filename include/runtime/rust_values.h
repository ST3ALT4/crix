#ifndef CRIX_RUST_VALUES_H
#define CRIX_RUST_VALUES_H

#include "common/trace_model.h"

#include <string>

// The debugger goes on showing a Rust variable after its value was moved away or
// dropped: by then it reads freed memory. Such variables keep the last value they
// had, and those not readable yet get their first. For the display only: the
// render-plan model reads the trace as recorded.
void settle_rust_values(ExecutionTrace &trace, const std::string &source);

#endif // CRIX_RUST_VALUES_H
