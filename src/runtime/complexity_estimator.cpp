#include "runtime/complexity_estimator.h"
#include "common/value_utils.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace {

// What the run looked like, from names and the call stack.
struct Signals {
  bool search_window = false;   // left, right and mid in one step
  int mid_updates = 0;
  int inner_restarts = 0;       // j was set back to a lower value: the inner loop ran again
  int recursion_depth = 0;
  std::unordered_set<std::string> functions;
  std::unordered_set<std::string> addresses;
};

Signals collect_signals(const ExecutionTrace &trace) {
  Signals s;
  int64_t last_j = -1;
  for (const auto &step : trace.steps) {
    if (!step.function_name.empty()) {
      s.functions.insert(step.function_name);
    }
    // How often the running function is on the stack: harness and system frames are no recursion.
    const int depth = static_cast<int>(std::count_if(step.call_stack.begin(), step.call_stack.end(),
                                                     [&](const StackFrameInfo &f) { return f.name == step.function_name; }));
    if (depth > s.recursion_depth) s.recursion_depth = depth;

    bool left = false, right = false, mid = false;
    int64_t cur_j = -1;

    for (const auto &v : step.variables) {
      std::string lo = crix::to_lower(v.first);
      if (lo == "left" || lo == "low" || lo == "lo") left = true;
      if (lo == "right" || lo == "high" || lo == "hi") right = true;
      if (lo == "mid" || lo == "middle") {
        mid = true;
        s.mid_updates++;
      }
      if (lo == "j") {
        try { cur_j = std::stoll(v.second.raw_value); } catch (...) {}
      }
      if (v.second.kind == ValueKind::POINTER && !v.second.raw_value.empty() &&
          v.second.raw_value != "0x0" && v.second.raw_value != "NULL") {
        s.addresses.insert(v.second.raw_value);
      }
    }

    if (left && right && mid) {
      s.search_window = true;
    }

    if (cur_j != -1) {
      if (last_j != -1 && cur_j < last_j) {
        s.inner_restarts++; // j was reset to a lower value -> inner loop re-run
      }
      last_j = cur_j;
    }
  }
  return s;
}

// The input size and the writes to the structure it is measured on.
struct InputSize {
  int n = 0;
  int written = 0;
  bool grid = false;
};

InputSize measure_input(const ExecutionTrace &trace, const std::string &primary_var,
                        const std::unordered_set<std::string> &addresses) {
  std::unordered_map<std::string, int> writes;
  std::unordered_map<std::string, int> elements;
  std::unordered_set<std::string> grids;

  for (const auto &step : trace.steps) {
    for (const auto &am : step.delta.array_mutations) {
      writes[am.variable_name]++;
    }
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::ARRAY) {
        int ec = static_cast<int>(v.second.elements.size());
        if (ec && v.second.elements[0].kind == ValueKind::ARRAY) grids.insert(v.first);
        auto it = elements.find(v.first);
        if (it == elements.end() || ec > it->second)
          elements[v.first] = ec;
      } else if (v.first == primary_var) {   // a string is as long as its text
        const std::string &raw = v.second.raw_value;
        const size_t open = raw.find_first_of("\"'"), close = raw.find_last_of("\"'");
        if (open != std::string::npos && close > open + 1)
          elements[v.first] = std::max(elements[v.first], static_cast<int>(close - open - 1));
      }
    }
  }

  std::string target = primary_var;
  if (target.empty()) {
    int best = 0;
    for (const auto &kv : writes) {
      if (kv.second > best) { best = kv.second; target = kv.first; }
    }
  }

  int n = 0;
  if (!target.empty()) {
    auto it = elements.find(target);
    if (it != elements.end()) n = it->second;
  }
  if (n == 0) {
    for (const auto &kv : elements) n = std::max(n, kv.second);
  }
  // If no array, check number of pointer nodes visited
  if (n == 0 && !addresses.empty()) {
    n = static_cast<int>(addresses.size());
  }

  int written = 0;
  for (const auto &step : trace.steps) {
    for (const auto &am : step.delta.array_mutations) {
      if (target.empty() || am.variable_name == target) written++;
    }
  }
  return {n, written, grids.count(target) > 0};
}

}  // namespace

ComplexityHint estimate_complexity(const ExecutionTrace &trace, const std::string &primary_var) {
  ComplexityHint hint;
  if (trace.steps.empty()) {
    hint.big_o = "O(1)";
    hint.reasoning = "empty trace";
    return hint;
  }
  const Signals s = collect_signals(trace);
  const InputSize size = measure_input(trace, primary_var, s.addresses);

  // Case A: Binary search pattern (converging window with mid updates)
  if (s.search_window && s.mid_updates >= 2) {
    hint.big_o = "O(log n)";
    hint.reasoning = "converging search window (left, right, mid)";
  }
  // Case B: Quicksort / Divide & Conquer (deep recursion with partitioning)
  else if (s.recursion_depth > 1 && (s.functions.count("quicksort") ||
                                      s.functions.count("partition") ||
                                      s.functions.count("merge") ||
                                      s.functions.count("mergesort"))) {
    hint.big_o = "O(n log n)";
    hint.reasoning = "divide-and-conquer recursive partitioning";
  }
  // Case C: Nested loops (e.g. bubble sort, selection sort, O(n^2))
  else if (s.inner_restarts >= 2) {
    hint.big_o = "O(n\xc2\xb2)"; // O(n²)
    hint.reasoning = "nested iteration loops (re-initialized inner index)";
  }
  // Case D: Recursive call stack (e.g. factorial, DFS, tree traversal)
  else if (s.recursion_depth > 1) {
    hint.big_o = "O(n)";
    hint.reasoning = "recursion (max depth " + std::to_string(s.recursion_depth) + ")";
  }
  // Case E: a grid, cell by cell
  else if (size.grid) {
    hint.big_o = "O(m\xc2\xb7n)"; // O(m·n)
    hint.reasoning = "work over the cells of a grid";
  }
  // Case F: Array mutations / sorting heuristics
  else if (size.n > 1) {
    double ratio = static_cast<double>(size.written) / static_cast<double>(size.n);
    if (ratio > 2.5) {
      hint.big_o = "O(n\xc2\xb2)";
      hint.reasoning = "high swap/mutation density (ratio=" + std::to_string(static_cast<int>(ratio)) + ")";
    } else if (ratio > 0.0) {
      hint.big_o = "O(n)";
      hint.reasoning = "linear mutation rate";
    } else {
      hint.big_o = "O(n)";
      hint.reasoning = "linear traversal / scan";
    }
  }
  // Case G: Pointer traversal (linked list)
  else if (!s.addresses.empty()) {
    hint.big_o = "O(n)";
    hint.reasoning = "pointer chain traversal (" + std::to_string(s.addresses.size()) + " nodes)";
  }
  // Default: Constant
  else {
    hint.big_o = "O(1)";
    hint.reasoning = "constant execution";
  }
  return hint;
}
