#include "common/trace_model.h"
#include "common/display_text.h"
#include "common/value_utils.h"
#include <sstream>
#include <algorithm>

const char *ending_name(RunEnding::How how) {
  switch (how) {
    case RunEnding::FINISHED:   return "finished";
    case RunEnding::CRASHED:    return "crashed";
    case RunEnding::STALLED:    return "stalled";
    case RunEnding::STEP_LIMIT: return "step limit";
  }
  return "";
}

std::string RuntimeValue::to_string() const {
  if (kind == ValueKind::ARRAY) {
    // Summarize char arrays as strings instead of element-by-element
    // (not rows of characters, nor a list of strings: std::vector<std::basic_string<char>>)
    if (type_name.find("char") != std::string::npos && !elements.empty() && elements[0].kind == ValueKind::PRIMITIVE &&
        (elements[0].raw_value.find('"') == std::string::npos || elements[0].raw_value[0] == '\'')) {
      std::string str;
      for (const auto &e : elements) {
        const std::string &rv = e.raw_value;
        // DAP returns char values as 'x' or '\0' etc.
        if (rv.size() >= 3 && rv.front() == '\'' && rv.back() == '\'') {
          std::string inner = rv.substr(1, rv.size() - 2);
          if (inner == "\\0" || inner == "\\x00") break; // null terminator
          if (inner == "\\n") { str += '\n'; continue; }
          if (inner == "\\t") { str += '\t'; continue; }
          if (inner == "\\r") { str += '\r'; continue; }
          if (inner == "\\'") { str += '\''; continue; }
          if (inner == "\\\\") { str += '\\'; continue; }
          str += inner;
        } else if (rv == "0" || rv == "\\0") {
          break; // null terminator as integer
        } else {
          str += rv;
        }
      }
      return "\"" + str + "\"";
    }

    std::string res = "[";
    for (size_t i = 0; i < elements.size(); ++i) {
      if (i > 0) res += ", ";
      res += elements[i].to_string();
    }
    res += "]";
    return res;
  }
  if (kind == ValueKind::STRUCT) {
    std::string res = "{";
    for (size_t i = 0; i < fields.size(); ++i) {
      if (i > 0) res += ", ";
      res += fields[i].first + ": " + fields[i].second.to_string();
    }
    res += "}";
    return res;
  }
  return raw_value.empty() ? "?" : raw_value;
}

static void value_to_json(const RuntimeValue &val, std::ostringstream &ss, int indent) {
  std::string ind(indent, ' ');
  ss << "{\n";
  ss << ind << "  \"type\": \"" << crix::json_escape(val.type_name) << "\",\n";
  ss << ind << "  \"kind\": \"";
  switch (val.kind) {
  case ValueKind::PRIMITIVE: ss << "primitive"; break;
  case ValueKind::ARRAY: ss << "array"; break;
  case ValueKind::STRUCT: ss << "struct"; break;
  case ValueKind::POINTER: ss << "pointer"; break;
  default: ss << "other"; break;
  }
  ss << "\",\n";
  ss << ind << "  \"value\": \"" << crix::json_escape(val.raw_value) << "\"";

  if (val.kind == ValueKind::ARRAY) {
    ss << ",\n" << ind << "  \"length\": " << val.elements.size() << ",\n";
    ss << ind << "  \"elements\": [";
    for (size_t i = 0; i < val.elements.size(); ++i) {
      if (i > 0) ss << ", ";
      ss << "\"" << crix::json_escape(val.elements[i].to_string()) << "\"";
    }
    ss << "]";
  } else if (val.kind == ValueKind::STRUCT) {
    ss << ",\n" << ind << "  \"fields\": {\n";
    for (size_t i = 0; i < val.fields.size(); ++i) {
      ss << ind << "    \"" << crix::json_escape(val.fields[i].first) << "\": ";
      value_to_json(val.fields[i].second, ss, indent + 4);
      if (i + 1 < val.fields.size()) ss << ",";
      ss << "\n";
    }
    ss << ind << "  }";
  }
  ss << "\n" << ind << "}";
}

StepDelta compute_delta(const StepRecord &prev, const StepRecord &curr) {
  StepDelta delta;
  std::unordered_map<std::string, const RuntimeValue*> prev_map;
  for (const auto &p : prev.variables) {
    prev_map[p.first] = &p.second;
  }

  for (const auto &c : curr.variables) {
    auto it = prev_map.find(c.first);
    if (it == prev_map.end()) {
      // Newly created/initialized variable
      delta.modified_vars.push_back(c.first);
    } else {
      const RuntimeValue *pv = it->second;
      const RuntimeValue &cv = c.second;
      if (pv->to_string() != cv.to_string()) {
        delta.modified_vars.push_back(c.first);
        if (cv.kind == ValueKind::ARRAY && pv->kind == ValueKind::ARRAY) {
          size_t count = std::max(pv->elements.size(), cv.elements.size());
          for (size_t idx = 0; idx < count; ++idx) {
            std::string p_elem = (idx < pv->elements.size()) ? pv->elements[idx].to_string() : "<none>";
            std::string c_elem = (idx < cv.elements.size()) ? cv.elements[idx].to_string() : "<none>";
            if (p_elem != c_elem) {
              if (idx < pv->elements.size()) p_elem = crix::element_text(*pv, pv->elements[idx]);
              if (idx < cv.elements.size()) c_elem = crix::element_text(cv, cv.elements[idx]);
              delta.array_mutations.push_back({c.first, idx, p_elem, c_elem});
            }
          }
        }
      }
    }
  }
  return delta;
}

namespace {

// "int" of "int *" and "int[4]".
std::string element_type(const std::string &type) {
  const size_t end = type.find_first_of("*[");
  const size_t last = end == 0 ? std::string::npos : type.find_last_not_of(' ', end == std::string::npos ? end : end - 1);
  return last == std::string::npos ? "" : type.substr(0, last + 1);
}

const RuntimeValue *caller_array(const StepRecord &step, const std::string &name, const RuntimeValue &v) {
  if (step.call_stack.size() < 2 || v.fields.size() != 1 || v.fields[0].first != "*" + name) return nullptr;
  for (const auto &[n, a] : step.call_stack[1].variables)
    if (n == name && a.kind == ValueKind::ARRAY && !a.elements.empty() &&
        element_type(a.type_name) == element_type(v.type_name) &&
        a.elements[0].to_string() == v.fields[0].second.to_string())   // not moved on, as in nums++
      return &a;
  return nullptr;
}

// The items of a Python deque, as debugpy lists them: "maxlen", "0", "1", ...
bool deque_items(const RuntimeValue &v, RuntimeValue &out) {
  if (v.type_name != "deque" || v.fields.empty()) return false;
  out.kind = ValueKind::ARRAY;
  out.type_name = v.type_name;
  for (const auto &[name, item] : v.fields)
    if (!name.empty() && name.find_first_not_of("0123456789") == std::string::npos) out.elements.push_back(item);
  return true;
}

// A std::string comes as its text and its insides: only the text is of
// interest. An empty
// container comes as "size=0". Goes into lists and structs; true if anything changed.
bool keep_only_text(RuntimeValue &v) {
  const std::string &r = v.raw_value;
  if (v.kind == ValueKind::STRUCT && r.size() >= 2 && r.front() == '"' && r.back() == '"') {
    v.kind = ValueKind::PRIMITIVE;
    v.fields.clear();
    return true;
  }
  if (r == "size=0" && v.elements.empty() && v.fields.empty() && v.kind != ValueKind::ARRAY) {   // an empty container
    v.kind = ValueKind::ARRAY;
    v.raw_value.clear();
    return true;
  }
  bool any = false;
  for (auto &e : v.elements) any |= keep_only_text(e);
  for (auto &f : v.fields) any |= keep_only_text(f.second);
  return any;
}

}  // namespace

void prepare_for_display(ExecutionTrace &trace) {
  for (size_t i = 0; i < trace.steps.size(); ++i) {
    StepRecord &step = trace.steps[i];
    for (auto &frame : step.call_stack)
      for (auto &v : frame.variables) keep_only_text(v.second);
    for (auto &[name, val] : step.variables) {
      const RuntimeValue *array = caller_array(step, name, val);
      RuntimeValue shown;
      if (array) shown = *array;
      const bool rebuilt = array || deque_items(val, shown);
      if (rebuilt) val = std::move(shown);
      if (!keep_only_text(val) && !rebuilt) continue;
      StepRecord before, now;
      now.variables.push_back({name, val});
      if (i > 0)
        for (const auto &v : trace.steps[i - 1].variables)
          if (v.first == name) before.variables.push_back(v);
      const StepDelta d = compute_delta(before, now);
      auto &mods = step.delta.modified_vars;
      auto &muts = step.delta.array_mutations;
      mods.erase(std::remove(mods.begin(), mods.end(), name), mods.end());
      muts.erase(std::remove_if(muts.begin(), muts.end(), [&n = name](const ArrayMutation &m) { return m.variable_name == n; }),
                 muts.end());
      mods.insert(mods.end(), d.modified_vars.begin(), d.modified_vars.end());
      muts.insert(muts.end(), d.array_mutations.begin(), d.array_mutations.end());
    }
  }
}

std::string ExecutionTrace::to_json() const {
  std::ostringstream ss;
  ss << "{\n";
  ss << "  \"source_file\": \"" << crix::json_escape(source_file) << "\",\n";
  ss << "  \"total_steps\": " << steps.size() << ",\n";
  ss << "  \"steps\": [\n";

  for (size_t i = 0; i < steps.size(); ++i) {
    const auto &s = steps[i];
    ss << "    {\n";
    ss << "      \"step\": " << s.step_number << ",\n";
    ss << "      \"file\": \"" << crix::json_escape(s.file) << "\",\n";
    ss << "      \"line\": " << s.line << ",\n";
    ss << "      \"column\": " << s.col << ",\n";
    ss << "      \"function\": \"" << crix::json_escape(s.function_name) << "\",\n";

    // Call stack
    ss << "      \"call_stack\": [";
    for (size_t f = 0; f < s.call_stack.size(); ++f) {
      if (f > 0) ss << ", ";
      ss << "\"" << crix::json_escape(s.call_stack[f].name) << "\"";
    }
    ss << "],\n";

    // Variables
    ss << "      \"variables\": {\n";
    for (size_t v = 0; v < s.variables.size(); ++v) {
      ss << "        \"" << crix::json_escape(s.variables[v].first) << "\": ";
      value_to_json(s.variables[v].second, ss, 8);
      if (v + 1 < s.variables.size()) ss << ",";
      ss << "\n";
    }
    ss << "      },\n";

    // Deltas
    ss << "      \"delta\": {\n";
    ss << "        \"modified_vars\": [";
    for (size_t m = 0; m < s.delta.modified_vars.size(); ++m) {
      if (m > 0) ss << ", ";
      ss << "\"" << crix::json_escape(s.delta.modified_vars[m]) << "\"";
    }
    ss << "],\n";
    ss << "        \"array_mutations\": [\n";
    for (size_t a = 0; a < s.delta.array_mutations.size(); ++a) {
      const auto &mut = s.delta.array_mutations[a];
      ss << "          {\"variable\": \"" << crix::json_escape(mut.variable_name) << "\", ";
      ss << "\"index\": " << mut.index << ", ";
      ss << "\"prev\": \"" << crix::json_escape(mut.prev_value) << "\", ";
      ss << "\"curr\": \"" << crix::json_escape(mut.curr_value) << "\"}";
      if (a + 1 < s.delta.array_mutations.size()) ss << ",";
      ss << "\n";
    }
    ss << "        ]\n";
    ss << "      },\n";
    ss << "      \"stdout\": \"" << crix::json_escape(s.stdout_chunk) << "\"";

    // Declaring functions (only emitted when present)
    if (!s.var_scope_names.empty()) {
      ss << ",\n      \"lsp_scopes\": {";
      bool first = true;
      for (const auto& kv : s.var_scope_names) {
        if (!first) ss << ", ";
        ss << "\"" << crix::json_escape(kv.first) << "\": \""
           << crix::json_escape(kv.second) << "\"";
        first = false;
      }
      ss << "}";
    }
    ss << "\n";
    ss << "    }" << (i + 1 < steps.size() ? "," : "") << "\n";
  }

  ss << "  ]\n";
  ss << "}\n";
  return ss.str();
}
