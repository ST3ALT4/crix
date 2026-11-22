#include "var_scorer.h"
#include <algorithm>
#include <cctype>
#include <unordered_map>

// ─── helpers ──────────────────────────────────────────────────────────────────

static std::string toLowerStr(const std::string &s) {
  std::string r = s;
  for (char &c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return r;
}

// Known DSA-related name prefixes/substrings (boost score when matched)
static const char *kDsaNames[] = {
    "arr", "array", "buf", "buffer",
    "list", "node", "head", "tail",
    "tree", "root", "left", "right",
    "heap", "queue", "stack", "deque",
    "dp",   "grid", "matrix", "graph",
    "adj",  "map",  "hash",   "set",
    "vec",  "nums", "data",   nullptr
};

// Known scalar / index names (penalise)
static const char *kIndexNames[] = {
    "i", "j", "k", "l", "m",
    "idx", "pos", "cnt",
    "n", "len", "size", "count",
    "tmp", "temp", "res", "ret",
    nullptr
};

static bool containsAny(const std::string &lower,
                        const char *const *table) {
  for (int t = 0; table[t]; ++t) {
    if (lower.find(table[t]) != std::string::npos) return true;
  }
  return false;
}

// ─── VarScorer::rank ──────────────────────────────────────────────────────────

std::vector<VarScore> VarScorer::rank(const StepRecord &step,
                                      const ExecutionTrace &trace) {
  if (step.variables.empty()) return {};

  // 1. Build mutation-frequency table across the entire trace
  std::unordered_map<std::string, int> mutFreq;   // var → mutation count
  std::unordered_map<std::string, int> stepFreq;  // var → steps it appeared in
  for (const auto &s : trace.steps) {
    for (const auto &mv : s.delta.modified_vars) {
      mutFreq[mv]++;
    }
    for (const auto &am : s.delta.array_mutations) {
      mutFreq[am.variable_name]++;
    }
    for (const auto &v : s.variables) {
      stepFreq[v.first]++;
    }
  }
  int totalSteps = static_cast<int>(trace.steps.size());
  if (totalSteps == 0) totalSteps = 1;

  std::vector<VarScore> result;
  result.reserve(step.variables.size());

  for (const auto &v : step.variables) {
    const std::string &name = v.first;
    const RuntimeValue &val = v.second;
    VarScore sc;
    sc.name = name;
    std::string lo = toLowerStr(name);

    // ── Kind bonuses ───────────────────────────────────────────────────────
    if (val.kind == ValueKind::ARRAY) {
      sc.score += 40;
      sc.reason += "arr ";
      // bonus for element count (up to +20)
      int elemBonus = std::min(static_cast<int>(val.elements.size()) * 2, 20);
      sc.score += elemBonus;
      if (!val.elements.empty()) sc.reason += "elems=" + std::to_string(val.elements.size()) + " ";
    } else if (val.kind == ValueKind::STRUCT || val.kind == ValueKind::POINTER) {
      if (!val.fields.empty()) {
        sc.score += 20;
        sc.reason += "struct/ptr ";
      }
    }

    // ── Mutation this step ─────────────────────────────────────────────────
    for (const auto &mv : step.delta.modified_vars) {
      if (mv == name) { sc.score += 15; sc.reason += "mutated "; break; }
    }
    for (const auto &am : step.delta.array_mutations) {
      if (am.variable_name == name) { sc.score += 15; sc.reason += "arrmut "; break; }
    }

    // ── Trace-wide mutation frequency ──────────────────────────────────────
    auto mf = mutFreq.find(name);
    if (mf != mutFreq.end() && totalSteps > 0) {
      float ratio = static_cast<float>(mf->second) / static_cast<float>(totalSteps);
      if (ratio > 0.10f) { sc.score += 25; sc.reason += "freq-mut "; }
    }

    // ── LSP symbol kind hint ───────────────────────────────────────────────
    auto kIt = step.var_symbol_kinds.find(name);
    if (kIt != step.var_symbol_kinds.end()) {
      int lspKind = kIt->second;
      // Array=18, Object=19, Struct=23 → bonus
      if (lspKind == 18 || lspKind == 19 || lspKind == 23) {
        sc.score += 10;
        sc.reason += "lsp-kind ";
      }
    }

    // ── DSA name heuristic ─────────────────────────────────────────────────
    if (containsAny(lo, kDsaNames)) {
      sc.score += 12;
      sc.reason += "dsa-name ";
    }

    // ── Scope: prefer vars from active function ────────────────────────────
    auto scIt = step.var_scope_names.find(name);
    if (scIt != step.var_scope_names.end()) {
      if (scIt->second == step.function_name) {
        sc.score += 8;
        sc.reason += "in-scope ";
      }
    }

    // ── Penalise index / size names ────────────────────────────────────────
    if (lo == "i" || lo == "j" || lo == "k" || lo == "l" || lo == "m") {
      sc.score -= 30; sc.reason += "loop-idx ";
    } else if (containsAny(lo, kIndexNames)) {
      sc.score -= 20; sc.reason += "idx-name ";
    }

    result.push_back(sc);
  }

  std::stable_sort(result.begin(), result.end(),
                   [](const VarScore &a, const VarScore &b) {
                     return a.score > b.score;
                   });
  return result;
}

std::string VarScorer::best(const StepRecord &step,
                             const ExecutionTrace &trace) {
  auto ranked = rank(step, trace);
  if (ranked.empty()) return "";
  return ranked[0].name;
}
