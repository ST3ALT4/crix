#include "runtime/complexity_estimator.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

static std::string toLowerStr(const std::string &s) {
  std::string r = s;
  for (char &c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return r;
}

ComplexityHint ComplexityEstimator::estimate(const ExecutionTrace &trace,
                                             const std::string &primaryVarName) {
  ComplexityHint hint;
  hint.total_steps = static_cast<int>(trace.steps.size());
  if (trace.steps.empty()) {
    hint.big_o = "O(1)";
    hint.reasoning = "empty trace";
    return hint;
  }

  // ── 1. Detect DSA Patterns from Variable Signals ────────────────────────
  bool hasBinarySearchPointers = false;
  int midUpdates = 0;
  bool hasNestedLoops = false;
  int jResets = 0;
  int64_t lastJ = -1;
  int maxRecursionDepth = 0;
  std::unordered_map<std::string, int> funcCallCounts;
  std::unordered_set<std::string> pointerAddrs;

  for (const auto &step : trace.steps) {
    if (!step.function_name.empty()) {
      funcCallCounts[step.function_name]++;
    }
    int depth = static_cast<int>(step.call_stack.size());
    if (depth > maxRecursionDepth) maxRecursionDepth = depth;

    bool hasLeft = false, hasRight = false, hasMid = false;
    int64_t curJ = -1;

    for (const auto &v : step.variables) {
      std::string lo = toLowerStr(v.first);
      if (lo == "left" || lo == "low" || lo == "lo") hasLeft = true;
      if (lo == "right" || lo == "high" || lo == "hi") hasRight = true;
      if (lo == "mid" || lo == "middle") {
        hasMid = true;
        midUpdates++;
      }
      if (lo == "j") {
        try { curJ = std::stoll(v.second.raw_value); } catch (...) {}
      }
      if (v.second.kind == ValueKind::POINTER && !v.second.raw_value.empty() &&
          v.second.raw_value != "0x0" && v.second.raw_value != "NULL") {
        pointerAddrs.insert(v.second.raw_value);
      }
    }

    if (hasLeft && hasRight && hasMid) {
      hasBinarySearchPointers = true;
    }

    if (curJ != -1) {
      if (lastJ != -1 && curJ < lastJ) {
        jResets++; // j was reset to a lower value -> inner loop re-run
      }
      lastJ = curJ;
    }
  }

  if (jResets >= 2) {
    hasNestedLoops = true;
  }

  // ── 2. Determine Primary Variable & Input Size n ─────────────────────────
  std::unordered_map<std::string, int> mutCount;
  std::unordered_map<std::string, int> maxElemCount;

  for (const auto &step : trace.steps) {
    for (const auto &am : step.delta.array_mutations) {
      mutCount[am.variable_name]++;
    }
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::ARRAY) {
        int ec = static_cast<int>(v.second.elements.size());
        auto it = maxElemCount.find(v.first);
        if (it == maxElemCount.end() || ec > it->second)
          maxElemCount[v.first] = ec;
      }
    }
  }

  std::string target = primaryVarName;
  if (target.empty()) {
    int best = 0;
    for (const auto &kv : mutCount) {
      if (kv.second > best) { best = kv.second; target = kv.first; }
    }
  }

  int n = 0;
  if (!target.empty()) {
    auto it = maxElemCount.find(target);
    if (it != maxElemCount.end()) n = it->second;
  }
  if (n == 0) {
    for (const auto &kv : maxElemCount) n = std::max(n, kv.second);
  }
  // If no array, check number of pointer nodes visited
  if (n == 0 && !pointerAddrs.empty()) {
    n = static_cast<int>(pointerAddrs.size());
  }

  hint.input_size = n;

  int M = 0; // mutations
  int V = 0; // variable modifications
  for (const auto &step : trace.steps) {
    for (const auto &am : step.delta.array_mutations) {
      if (target.empty() || am.variable_name == target) M++;
    }
    V += static_cast<int>(step.delta.modified_vars.size());
  }
  hint.total_ops = M + V;

  // ── 3. Classify Based on Algorithmic Fingerprints ─────────────────────────
  std::string cls;

  // Case A: Binary search pattern (converging window with mid updates)
  if (hasBinarySearchPointers && midUpdates >= 2) {
    cls = "O(log n)";
    hint.reasoning = "converging search window (left, right, mid)";
  }
  // Case B: Quicksort / Divide & Conquer (deep recursion with partitioning)
  else if (maxRecursionDepth > 4 && (funcCallCounts.count("quicksort") ||
                                      funcCallCounts.count("partition") ||
                                      funcCallCounts.count("merge") ||
                                      funcCallCounts.count("mergesort"))) {
    cls = "O(n log n)";
    hint.reasoning = "divide-and-conquer recursive partitioning";
  }
  // Case C: Nested loops (e.g. bubble sort, selection sort, O(n^2))
  else if (hasNestedLoops) {
    cls = "O(n\xc2\xb2)"; // O(n²)
    hint.reasoning = "nested iteration loops (re-initialized inner index)";
  }
  // Case D: Recursive call stack (e.g. factorial, DFS, tree traversal)
  else if (maxRecursionDepth > 3) {
    cls = "O(n)";
    hint.reasoning = "recursive invocation tree (max depth " + std::to_string(maxRecursionDepth) + ")";
  }
  // Case E: Array mutations / sorting heuristics
  else if (n > 1) {
    double ratio = static_cast<double>(M) / static_cast<double>(n);
    if (ratio > 2.5) {
      cls = "O(n\xc2\xb2)";
      hint.reasoning = "high swap/mutation density (ratio=" + std::to_string(static_cast<int>(ratio)) + ")";
    } else if (ratio >= 1.0 || maxRecursionDepth > 3) {
      cls = "O(n log n)";
      hint.reasoning = "log-linear mutation density";
    } else if (ratio > 0.0) {
      cls = "O(n)";
      hint.reasoning = "linear mutation rate";
    } else {
      cls = "O(n)";
      hint.reasoning = "linear traversal / scan";
    }
  }
  // Case F: Pointer traversal (linked list)
  else if (!pointerAddrs.empty()) {
    cls = "O(n)";
    hint.reasoning = "pointer chain traversal (" + std::to_string(pointerAddrs.size()) + " nodes)";
  }
  // Default: Constant
  else {
    cls = "O(1)";
    hint.reasoning = "constant execution";
  }

  hint.big_o = cls;
  return hint;
}
