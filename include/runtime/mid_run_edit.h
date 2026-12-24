#ifndef CRIX_MID_RUN_EDIT_H
#define CRIX_MID_RUN_EDIT_H

// Changing a value of the running program (MidRunOverride, runtime_analyze.h).

#include "common/trace_model.h"
#include "runtime/runtime_analyze.h"

#include <dap/session.h>

#include <cstdint>
#include <string>

// The value of `path` ("x", "grid[0][1]") as recorded; "" if the step does not show it.
std::string recorded_value(const StepRecord &record, const std::string &path);

// Writes one value into the stopped program. setVariable goes through the
// debugger's own view of a container; elements behind a plain C pointer are not
// in that view, so those are assigned with an expression.
bool write_value(dap::Session *session, int64_t frame_id, const MidRunOverride &ov);

#endif // CRIX_MID_RUN_EDIT_H
