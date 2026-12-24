#include "runtime/rust_values.h"
#include "common/value_utils.h"

#include <algorithm>
#include <map>
#include <regex>
#include <sstream>
#include <utility>
#include <vector>

namespace {

using Variables = std::vector<std::pair<std::string, RuntimeValue>>;
using Moved = std::map<std::string, RuntimeValue>;   // name -> its last value

RuntimeValue *find(Variables &vars, const std::string &name) {
  for (auto &v : vars)
    if (v.first == name) return &v.second;
  return nullptr;
}

// Types whose memory goes with the value. Pointers to nodes are not among them:
// the node lives on with its new owner.
bool owns_memory(const std::string &type) {
  return type.rfind("alloc::", 0) == 0 || type.rfind("std::collections::", 0) == 0;
}

// Whether the line gives `name` away: f(name), = name, for x in name.
bool gives_away(const std::string &line, const std::string &name) {
  if (line.find("!(") != std::string::npos) return false;   // println!("{}", name) only borrows
  return std::regex_search(line, std::regex("(^|[(,=]|\\breturn\\b|\\bin\\b)\\s*" + name + "\\s*($|[,);{}]|\\.into_iter\\(\\))"));
}

bool sets(const std::string &line, const std::string &name) {
  return std::regex_search(line, std::regex("\\b" + name + "\\s*(:[^=]*)?=[^=]"));
}

void forget_change(StepRecord &step, const std::string &name) {
  auto &mods = step.delta.modified_vars;
  mods.erase(std::remove(mods.begin(), mods.end(), name), mods.end());
  auto &muts = step.delta.array_mutations;
  muts.erase(std::remove_if(muts.begin(), muts.end(), [&](const ArrayMutation &m) { return m.variable_name == name; }), muts.end());
}

// Gives the variable this value in the frame, and in the step where it is that frame's.
void put(StepRecord &step, size_t frame, const std::string &name, const RuntimeValue &value) {
  RuntimeValue *own = frame < step.call_stack.size() ? find(step.call_stack[frame].variables, name) : nullptr;
  if (!own) return;
  *own = value;
  if (frame > 0 && find(step.call_stack[0].variables, name)) return;   // hidden by the callee's
  if (RuntimeValue *shown = find(step.variables, name)) *shown = value;
  forget_change(step, name);
}

bool same_place(const StepRecord &a, const StepRecord &b) {
  return a.line == b.line && a.function_name == b.function_name && a.call_stack.size() == b.call_stack.size();
}

}  // namespace

void settle_rust_values(ExecutionTrace &trace, const std::string &source) {
  std::vector<std::string> lines;
  std::istringstream text(source);
  for (std::string l; std::getline(text, l);) lines.push_back(l.substr(0, l.find("//")));
  auto line_of = [&](const StepRecord &s) {
    return s.line >= 1 && static_cast<size_t>(s.line) <= lines.size() ? lines[static_cast<size_t>(s.line) - 1] : std::string();
  };
  std::vector<StepRecord> &steps = trace.steps;

  // A function's first stop comes before its parameters can be read.
  for (size_t i = steps.size(); i-- > 1;) {
    if (!same_place(steps[i - 1], steps[i]) || steps[i].call_stack.empty()) continue;
    for (const auto &[name, value] : Variables(steps[i - 1].call_stack[0].variables)) {
      const RuntimeValue *next = find(steps[i].call_stack[0].variables, name);
      if (next && crix::has_dap_error(value.raw_value) && !crix::has_dap_error(next->raw_value)) {
        put(steps[i - 1], 0, name, *next);
        forget_change(steps[i], name);
      }
    }
  }

  std::vector<Moved> moved;   // by call depth, outermost first
  for (size_t i = 0; i < steps.size(); ++i) {
    StepRecord &step = steps[i];
    const size_t depth = step.call_stack.size();
    if (i > 0) {
      StepRecord &prev = steps[i - 1];
      const std::string line = line_of(prev);
      if (!prev.call_stack.empty() && prev.call_stack.size() <= moved.size()) {
        Moved &mine = moved[prev.call_stack.size() - 1];
        for (const auto &[name, value] : prev.call_stack[0].variables) {
          if (sets(line, name)) mine.erase(name);
          else if (owns_memory(value.type_name) && gives_away(line, name)) mine.emplace(name, value);
        }
      }
      // Still on a closing brace: what was dropped there is gone.
      if (same_place(prev, step) && depth > 0 && line.find_first_not_of(" \t\r") == line.find('}') && line.find('}') != std::string::npos)
        for (const auto &[name, value] : Variables(prev.call_stack[0].variables)) put(step, 0, name, value);
    }
    moved.resize(depth);
    for (size_t frame = 0; frame < std::min<size_t>(2, depth); ++frame)
      for (const auto &[name, value] : moved[depth - 1 - frame]) put(step, frame, name, value);
  }
}
