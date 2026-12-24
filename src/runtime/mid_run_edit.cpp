#include "runtime/mid_run_edit.h"
#include "runtime/dap_request.h"

#include <algorithm>
#include <cstdlib>
#include <regex>
#include <vector>

namespace {

// "grid[0][1]" -> "grid", {0, 1}
std::string split_path(const std::string &path, std::vector<std::string> &indexes) {
  size_t i = path.find('[');
  const std::string name = path.substr(0, i);
  while (i != std::string::npos && i < path.size()) {
    const size_t e = path.find(']', i);
    if (e == std::string::npos) break;
    indexes.push_back(path.substr(i + 1, e - i - 1));
    i = path.find('[', e);
  }
  return name;
}

}  // namespace

std::string recorded_value(const StepRecord &record, const std::string &path) {
  std::vector<std::string> indexes;
  const std::string name = split_path(path, indexes);
  if (record.call_stack.empty()) return "";
  for (const auto &[n, value] : record.call_stack[0].variables) {
    if (n != name) continue;
    const RuntimeValue *v = &value;
    for (const std::string &i : indexes) {
      const size_t k = std::strtoull(i.c_str(), nullptr, 10);
      if (k >= v->elements.size()) return "";
      v = &v->elements[k];
    }
    return v->to_string();
  }
  return "";
}

bool write_value(dap::Session *session, int64_t frame_id, const MidRunOverride &ov) {
  std::vector<std::string> indexes;
  const std::string name = split_path(ov.var_name, indexes);
  auto children = [&](dap::integer ref) {
    dap::VariablesRequest vr;
    vr.variablesReference = ref;
    auto res = await_response(session->send(vr));
    return res.error ? std::vector<dap::Variable>{} : std::vector<dap::Variable>(res.response.variables);
  };
  dap::ScopesRequest sc_req;
  sc_req.frameId = frame_id;
  auto scopes = await_response(session->send(sc_req));
  if (scopes.error) return false;
  for (const auto &scope : scopes.response.scopes) {
    if (scope.name != "Locals" && scope.name != "Arguments") continue;
    dap::integer holder = scope.variablesReference;
    std::string leaf = name;
    bool found = false;
    for (size_t depth = 0;; ++depth) {
      const auto vars = children(holder);
      const auto it = std::find_if(vars.begin(), vars.end(), [&](const dap::Variable &v) {
        return v.name == leaf || (depth > 0 && v.name == "[" + leaf + "]");
      });
      if (it == vars.end()) break;
      leaf = it->name;
      if (depth == indexes.size()) {
        found = true;
        break;
      }
      holder = it->variablesReference;
      if (holder <= 0) break;
      leaf = indexes[depth];
    }
    if (!found) continue;
    dap::SetVariableRequest set;
    set.variablesReference = holder;
    set.name = leaf;
    set.value = ov.new_value;
    if (!await_response(session->send(set)).error) return true;
  }
  dap::EvaluateRequest eval;
  eval.expression = ov.var_name + " = " + ov.new_value;
  eval.frameId = frame_id;
  eval.context = "watch";
  return !await_response(session->send(eval)).error;
}

bool valid_mid_run_edit(const MidRunOverride &edit) {
  static const std::regex name(R"([A-Za-z_]\w*(\[\d{1,9}\])*)");
  static const std::regex value(R"(-?\d{1,20}(\.\d{1,20})?|true|false|True|False|None|'([^'\\\n]|\\.)*'|"([^"\\\n]|\\.)*")");
  return edit.var_name.size() <= 100 && edit.new_value.size() <= 200 && std::regex_match(edit.var_name, name) &&
         std::regex_match(edit.new_value, value);
}
