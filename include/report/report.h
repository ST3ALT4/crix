#ifndef REPORT_H
#define REPORT_H

#include "common/trace_model.h"
#include "model/render_plan.h"
#include <vector>
#include <string>

bool export_trace_json(const ExecutionTrace& trace, const std::string& output_path);

// Output B: Final-state variable summary (derived from the last trace step)
void report_summary_table(const ExecutionTrace& trace, const std::vector<RenderPlan>& plans,
                          const std::string& filepath);
void report_summary_json(const ExecutionTrace& trace, const std::vector<RenderPlan>& plans,
                         const std::string& filepath);

#endif // REPORT_H
