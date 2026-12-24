#include "report/report.h"
#include "common/trace_model.h"
#include "common/value_utils.h"
#include "visualizer/structure_graph.h"

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdio>

// ─────────────────────────────────────────────────────────────────────────────
// Internal helpers
// ─────────────────────────────────────────────────────────────────────────────

static void json_str(const std::string& s) {
  std::putchar('"');
  std::fputs(crix::json_escape(s).c_str(), stdout);
  std::putchar('"');
}

bool export_trace_json(const ExecutionTrace& trace, const std::string& output_path) {
  std::ofstream out(output_path);
  if (!out.is_open()) {
    std::cerr << "Failed to open " << output_path << " for writing trace JSON.\n";
    return false;
  }
  out << trace.to_json();
  out.close();
  if (!out) std::cerr << "Failed to write " << output_path << ".\n";
  return !out.fail();
}

// ─────────────────────────────────────────────────────────────────────────────
// Output B: Final-state variable summary
// ─────────────────────────────────────────────────────────────────────────────

static std::string truncate_value(const std::string& s, size_t max_len = 56) {
  if (s.size() <= max_len) return s;
  size_t end = max_len - 3;
  while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;   // not inside a character
  return s.substr(0, end) + "...";
}

static std::vector<std::pair<std::string, RuntimeValue>>
final_variable_snapshot(const ExecutionTrace& trace) {
  std::vector<std::pair<std::string, RuntimeValue>> snap;
  std::unordered_map<std::string, size_t> index_by_name;

  for (int i = static_cast<int>(trace.steps.size()) - 1; i >= 0; --i) {
    for (const auto& p : trace.steps[i].variables) {
      auto it = index_by_name.find(p.first);
      if (it == index_by_name.end()) {
        index_by_name[p.first] = snap.size();
        snap.push_back(p);
      } else if (crix::has_dap_error(snap[it->second].second.to_string()) &&
                 !crix::has_dap_error(p.second.to_string())) {
        snap[it->second].second = p.second;
      }
    }
  }
  return snap;
}

static int count_live_subtree_nodes(const RuntimeValue& rv, int depth = 0) {
  if (depth > 32) return 0;
  std::string raw = rv.raw_value;
  if (crix::has_dap_error(raw)) {
    return -20; // heavily penalize corrupted / freed pointers
  }
  int count = 0;
  if (rv.kind == ValueKind::ARRAY) {
    count += static_cast<int>(rv.elements.size());
    for (const auto& el : rv.elements) {
      if (el.kind == ValueKind::ARRAY || el.kind == ValueKind::STRUCT || el.kind == ValueKind::POINTER) {
        count += count_live_subtree_nodes(el, depth + 1);
      }
    }
  } else if (rv.kind == ValueKind::STRUCT || rv.kind == ValueKind::POINTER) {
    if (!rv.fields.empty()) {
      count += 1;
      for (const auto& f : rv.fields) {
        if (f.second.kind == ValueKind::STRUCT || f.second.kind == ValueKind::POINTER ||
            f.second.kind == ValueKind::ARRAY) {
          count += count_live_subtree_nodes(f.second, depth + 1);
        } else if (f.second.to_string().find("error:") != std::string::npos) {
          return -20;
        }
      }
    }
  }
  return count;
}

// Select the latest step with the richest live, uncorrupted primary data structure
// (avoids post-free dangling memory reads or teardown loops at the end of main).
static size_t select_peak_plan_step(const ExecutionTrace& trace) {
  if (trace.steps.empty()) return 0;

  int best_idx = static_cast<int>(trace.steps.size()) - 1;
  int best_score = -1000000;

  for (size_t i = 0; i < trace.steps.size(); ++i) {
    const auto& step = trace.steps[i];
    if (step.variables.empty()) continue;

    int best_var_nodes = 0;
    int error_penalty  = 0;
    int var_count      = static_cast<int>(step.variables.size());

    for (const auto& v : step.variables) {
      std::string s = v.second.to_string();
      if (crix::has_dap_error(s)) {
        error_penalty += 5000;
      } else if (v.second.kind == ValueKind::ARRAY && !v.second.elements.empty()) {
        int n = count_live_subtree_nodes(v.second);
        if (n < 0) error_penalty += 5000;
        else best_var_nodes = std::max(best_var_nodes, 20 + n);
      } else if ((v.second.kind == ValueKind::POINTER || v.second.kind == ValueKind::STRUCT) &&
                 !v.second.fields.empty()) {
        int n = count_live_subtree_nodes(v.second);
        if (n < 0) error_penalty += 5000;
        else best_var_nodes = std::max(best_var_nodes, 30 + n * 10);
      }
    }

    int score = best_var_nodes * 10 + var_count - error_penalty;

    // Break ties in favor of the latest execution progress
    if (score >= best_score) {
      best_score = score;
      best_idx = static_cast<int>(i);
    }
  }
  return static_cast<size_t>(best_idx);
}

// The main structure, as it was at the trace's richest step.
struct TraceHeadline {
  RenderPlan plan;
  std::string primary_var;
  StructureGraph graph;
};

static TraceHeadline analyze_headline(const ExecutionTrace& trace, const std::vector<RenderPlan>& plans) {
  TraceHeadline h;
  const size_t peak = select_peak_plan_step(trace);
  const auto& peak_step = trace.steps[peak];
  if (peak < plans.size()) h.plan = plans[peak];
  if (h.plan.primary >= 0) {
    h.primary_var = h.plan.vars[static_cast<size_t>(h.plan.primary)].name;
    h.graph       = build_structure_graph(peak_step, h.plan, h.plan.primary);
  }
  return h;
}

void report_summary_table(const ExecutionTrace& trace, const std::vector<RenderPlan>& plans,
                          const std::string& filepath) {
  if (trace.steps.empty()) {
    std::printf("\n[crix] No execution steps recorded for %s\n", filepath.c_str());
    return;
  }

  const auto  snap  = final_variable_snapshot(trace);
  const auto& last  = trace.steps.back();
  const bool  has_scope = !last.var_scope_names.empty();

  // Column widths (capped so wide nested values don't blow up terminal width)
  constexpr int kMaxValWidth = 56;
  int w_name = 12, w_type = 20, w_scope = 16, w_val = 16;
  for (const auto& p : snap) {
    int n;
    if ((n = (int)p.first.size())              > w_name)  w_name  = n;
    if ((n = (int)p.second.type_name.size())   > w_type)  w_type  = n;
    int val_w = std::min<int>(kMaxValWidth, (int)p.second.to_string().size());
    if (val_w > w_val) w_val = val_w;
    if (has_scope) {
      auto it = last.var_scope_names.find(p.first);
      if (it != last.var_scope_names.end() && (n = (int)it->second.size()) > w_scope)
        w_scope = n;
    }
  }

  const TraceHeadline head = analyze_headline(trace, plans);
  const StructureGraph& g  = head.graph;

  std::printf("\nCRIX Summary — %s (%zu steps, %zu vars)\n",
              filepath.c_str(), trace.steps.size(), snap.size());
  if (trace.ending.how != RunEnding::FINISHED)
    std::printf("  Ended      : %s%s%s\n", ending_name(trace.ending.how), trace.ending.reason.empty() ? "" : ": ", trace.ending.reason.c_str());
  if (!g.description.empty()) {
    std::printf("  Structure  : %s\n", g.description.c_str());
  }
  std::putchar('\n');

  if (has_scope) {
    std::printf("%-*s  %-*s  %-*s  %-*s\n",
        w_name, "NAME", w_type, "TYPE", w_scope, "SCOPE", w_val, "VALUE");
  } else {
    std::printf("%-*s  %-*s  %-*s\n",
        w_name, "NAME", w_type, "TYPE", w_val, "VALUE");
  }

  int sep = w_name + w_type + w_val + 4 + (has_scope ? w_scope + 2 : 0);
  for (int i = 0; i < sep; ++i) std::putchar('-');
  std::putchar('\n');

  for (const auto& p : snap) {
    std::string scope;
    if (has_scope) {
      auto it = last.var_scope_names.find(p.first);
      if (it != last.var_scope_names.end()) scope = it->second;
    }
    std::string val_disp = truncate_value(p.second.to_string(), kMaxValWidth);
    if (has_scope) {
      std::printf("%-*s  %-*s  %-*s  %-*s\n",
          w_name, p.first.c_str(),
          w_type, p.second.type_name.c_str(),
          w_scope, scope.c_str(),
          w_val,  val_disp.c_str());
    } else {
      std::printf("%-*s  %-*s  %-*s\n",
          w_name, p.first.c_str(),
          w_type, p.second.type_name.c_str(),
          w_val,  val_disp.c_str());
    }
  }
  std::putchar('\n');
}

void report_summary_json(const ExecutionTrace& trace, const std::vector<RenderPlan>& plans,
                         const std::string& filepath) {
  if (trace.steps.empty()) {
    std::printf("{\"file\":");
    json_str(filepath);
    std::printf(",\"variables\":[]}\n");
    return;
  }

  const auto  snap = final_variable_snapshot(trace);
  const auto& last = trace.steps.back();
  const TraceHeadline head = analyze_headline(trace, plans);
  const RenderPlan&     plan    = head.plan;
  const std::string&    bestVar = head.primary_var;
  const StructureGraph& g       = head.graph;

  std::printf("{\n  \"file\": ");
  json_str(filepath);
  std::printf(",\n  \"mode\": \"trace-summary\",\n");
  std::printf("  \"total_steps\": %zu,\n", trace.steps.size());
  std::printf("  \"ended\": "); json_str(ending_name(trace.ending.how)); std::printf(",\n");
  if (!trace.ending.reason.empty()) { std::printf("  \"ended_reason\": "); json_str(trace.ending.reason); std::printf(",\n"); }
  std::printf("  \"primary_var\": "); json_str(bestVar); std::printf(",\n");
  std::printf("  \"primary_structure\": "); json_str(g.description); std::printf(",\n");
  std::printf("  \"plan\": [\n");
  for (size_t ti = 0; ti < plan.vars.size(); ++ti) {
    const VarPlan& tv = plan.vars[ti];
    std::printf("    {\"name\": "); json_str(tv.name);
    std::printf(", \"layout\": "); json_str(layout_name(tv.layout));
    std::printf(", \"display\": "); json_str(display_name(tv.display));
    if (tv.target >= 0) { std::printf(", \"target\": "); json_str(plan.vars[static_cast<size_t>(tv.target)].name); }
    std::printf(", \"confidence\": %.4f}%s\n", tv.confidence, (ti + 1 < plan.vars.size()) ? "," : "");
  }
  std::printf("  ],\n");
  std::printf("  \"variable_count\": %zu,\n", snap.size());
  std::printf("  \"variables\": [\n");

  for (size_t i = 0; i < snap.size(); ++i) {
    const auto& [name, val] = snap[i];
    std::printf("    {\n");
    std::printf("      \"name\": "); json_str(name); std::printf(",\n");
    std::printf("      \"type\": "); json_str(val.type_name); std::printf(",\n");
    std::printf("      \"value\": "); json_str(val.to_string());

    // LSP annotations if present
    auto sc_it = last.var_scope_names.find(name);
    if (sc_it != last.var_scope_names.end()) {
      std::printf(",\n      \"scope\": "); json_str(sc_it->second);
    }

    std::printf("\n    }%s\n", i + 1 < snap.size() ? "," : "");
  }
  std::printf("  ],\n");

  std::printf("  \"structure_graph\": {\n");
  std::printf("    \"window_start\": %lld,\n", static_cast<long long>(g.window_start));
  std::printf("    \"window_end\": %lld,\n", static_cast<long long>(g.window_end));
  std::printf("    \"focus_index\": %lld,\n", static_cast<long long>(g.focus_index));
  std::printf("    \"compare_a\": %lld,\n", static_cast<long long>(g.compare_a));
  std::printf("    \"compare_b\": %lld,\n", static_cast<long long>(g.compare_b));
  std::printf("    \"nodes\": [\n");
  for (size_t ni = 0; ni < g.nodes.size(); ++ni) {
    const auto& n = g.nodes[ni];
    std::printf("      {\"id\": "); json_str(n.id);
    std::printf(", \"label\": "); json_str(n.label);
    std::printf(", \"type\": "); json_str(n.type);
    if (!n.pointer_labels.empty()) {
      std::printf(", \"pointer_labels\": [");
      for (size_t pi = 0; pi < n.pointer_labels.size(); ++pi) {
        if (pi > 0) std::printf(", ");
        json_str(n.pointer_labels[pi]);
      }
      std::printf("]");
    }
    std::printf("}%s\n", (ni + 1 < g.nodes.size()) ? "," : "");
  }
  std::printf("    ],\n    \"edges\": [\n");
  for (size_t ei = 0; ei < g.edges.size(); ++ei) {
    const auto& e = g.edges[ei];
    std::printf("      {\"from\": "); json_str(e.from_id);
    std::printf(", \"to\": "); json_str(e.to_id);
    std::printf(", \"label\": "); json_str(e.label);
    std::printf("}%s\n", (ei + 1 < g.edges.size()) ? "," : "");
  }
  std::printf("    ]\n  }\n}\n");
}
