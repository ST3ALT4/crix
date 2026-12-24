#include "runtime/harness_generator.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "runtime/harness_code.h"
#include "runtime/harness_emit.h"

#include <json/json.h>

#include <climits>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>

using namespace crix::harness;

const char* harness_extension(HarnessLanguage lang) {
  switch (lang) {
    case HarnessLanguage::CPP:    return ".cpp";
    case HarnessLanguage::PYTHON: return ".py";
    case HarnessLanguage::RUST:   return ".rs";
    case HarnessLanguage::GO:     return ".go";
    default:                      return ".c";
  }
}

namespace {

using L = HarnessLanguage;

bool parse_value(const std::string& text, Json::Value& out) {
  Json::CharReaderBuilder b;
  b["allowSingleQuotes"] = false;
  std::unique_ptr<Json::CharReader> r(b.newCharReader());
  std::string errs;
  const std::string t = trim(text);
  return r->parse(t.data(), t.data() + t.size(), &out, &errs);
}

// ─────────────────────────────────────────────────────────────────────────────
// Input binding
// ─────────────────────────────────────────────────────────────────────────────

// Picks the entry function: `wanted` by name (Rust snake_case matches too), else
// the function whose parameters match the most input names.
const FuncSig* pick_entry(const std::vector<FuncSig>& fns, const HarnessSpec& spec) {
  const FuncSig* best = nullptr;
  int best_score = INT_MIN;
  std::set<std::string> in_names;
  for (const auto& in : spec.inputs) in_names.insert(normalize_name(in.name));
  for (const auto& f : fns) {
    if (f.name == "main" || f.name.rfind("crix_h_", 0) == 0 || f.name == "new" || f.name == "__init__" ||
        f.name == "ListNode" || f.name == "TreeNode")
      continue;
    if (!spec.function_name.empty()) {
      if (normalize_name(f.name) == normalize_name(spec.function_name)) return &f;
      continue;
    }
    // +2 per parameter an input fills, -1 per one nothing fills (C's "<x>Size",
    // "<x>ColSize" and "return..." parameters are filled by the harness)
    int score = 0;
    size_t matched = 0, open = 0;
    for (const auto& p : f.params) {
      const std::string n = normalize_name(p.name);
      if (in_names.count(n)) { score += 2; ++matched; }
      else if (!(spec.language == L::C && (n.size() > 4 && (n.compare(n.size() - 4, 4, "size") == 0 ||
                                                              n.compare(n.size() - 5, 5, "sizes") == 0 ||
                                                              n.rfind("return", 0) == 0))))
        { score -= 1; ++open; }
    }
    // No name in common: then the inputs are taken in order, if their number fits.
    if (!matched) score = f.params.empty() ? -1 : open == spec.inputs.size() ? 0 : -100 - static_cast<int>(open);
    if (score > best_score) { best_score = score; best = &f; }
  }
  return best;
}

// Binds inputs to parameters by name, else by position when the counts match.
bool bind(const FuncSig& f, const HarnessSpec& spec, std::vector<Bound>& out, std::string& error, L lang) {
  std::vector<bool> used(spec.inputs.size(), false);
  for (const auto& p : f.params) {
    Bound b{p, nullptr, Json::Value()};
    for (size_t i = 0; i < spec.inputs.size(); ++i) {
      if (!used[i] && normalize_name(spec.inputs[i].name) == normalize_name(p.name)) {
        b.input = &spec.inputs[i];
        used[i] = true;
        break;
      }
    }
    out.push_back(b);
  }
  std::vector<size_t> free_inputs;
  for (size_t i = 0; i < spec.inputs.size(); ++i) if (!used[i]) free_inputs.push_back(i);
  size_t k = 0;
  for (auto& b : out) {
    if (b.input) continue;
    if (lang == L::C) continue;   // C size / out parameters are filled by emit_c
    if (k < free_inputs.size()) b.input = &spec.inputs[free_inputs[k++]];
  }
  for (auto& b : out) {
    if (!b.input) {
      if (lang == L::C) continue;
      error = "no input for parameter '" + b.param.name + "' of " + f.name;
      return false;
    }
    if (!parse_value(b.input->value, b.value)) {
      error = "cannot parse value of '" + b.input->name + "': " + b.input->value;
      return false;
    }
  }
  return true;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Entry points
// ─────────────────────────────────────────────────────────────────────────────

std::map<std::string, std::string> function_return_types(const std::string& code, HarnessLanguage lang) {
  std::map<std::string, std::string> out;
  for (const FuncSig& f : find_functions(code, lang)) out[f.name] = strip_type(f.ret);
  return out;
}

std::string build_harness_source(const HarnessSpec& spec, std::string& function_name, std::string& error) {
  if (spec.function_body.empty()) {
    error = "function_body is empty";
    return "";
  }
  const std::string blank = blank_comments(spec.function_body, spec.language);
  const std::vector<FuncSig> fns = find_functions(spec.function_body, spec.language);
  const FuncSig* f = pick_entry(fns, spec);
  if (!f) {
    error = spec.function_name.empty() ? "no function found in the code" : "function '" + spec.function_name + "' not found";
    return "";
  }
  function_name = f->name;
  std::vector<Bound> args;
  try {   // jsoncpp throws when a value is not what the type asks for
    if (!bind(*f, spec, args, error, spec.language)) return "";
    return emit_harness(spec, blank, *f, args, error);
  } catch (const Json::Exception&) {
    error = "an input value does not fit the type of its parameter in " + f->name;
    return "";
  }
}

GeneratedHarness generate_harness(const HarnessSpec& spec, const std::string& out_path) {
  GeneratedHarness result;
  const std::string source = build_harness_source(spec, result.function_name, result.error);
  if (source.empty()) return result;

  std::string path = out_path;
  if (path.empty()) {
    result.temp = crix::TempFile::create("crix_arena_", harness_extension(spec.language));
    path = result.temp.path();
    if (path.empty()) {
      result.error = "cannot create a file in /tmp";
      return result;
    }
  }
  std::ofstream f(path);
  if (!f) {
    result.error = "Could not open " + path + " for writing";
    return result;
  }
  f << source;
  result.success = true;
  result.source_path = path;
  return result;
}

std::vector<TestInput> parse_example_inputs(const std::string& pasted) {
  // LeetCode's "Input: " label, and one input per line, are accepted too.
  std::string text = trim(pasted);
  if (text.compare(0, 6, "Input:") == 0 || text.compare(0, 6, "input:") == 0) text = trim(text.substr(6));
  int depth = 0;
  bool quoted = false;
  for (size_t i = 0; i < text.size(); ++i) {
    char& c = text[i];
    if (quoted && c == '\\') ++i;
    else if (c == '"') quoted = !quoted;
    else if (quoted) continue;
    else if (c == '[' || c == '{') ++depth;
    else if (c == ']' || c == '}') --depth;
    else if (c == '\n') c = depth > 0 ? ' ' : ',';   // a value may go over several lines
  }
  std::vector<TestInput> out;
  for (const std::string& part : split_top(text, ',')) {
    if (part.empty()) continue;   // "a = 1,\nb = 2"
    const size_t eq = part.find('=');
    if (eq == std::string::npos) {
      if (!out.empty()) out.back().value += ", " + part;   // a comma inside an unbracketed value
      continue;
    }
    const std::string name = trim(part.substr(0, eq));
    bool ident = !name.empty();
    for (char c : name) ident = ident && is_ident_char(c);
    if (!ident) {
      if (!out.empty()) out.back().value += ", " + part;
      continue;
    }
    out.push_back({name, "", trim(part.substr(eq + 1))});
  }
  return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Answer files
// ─────────────────────────────────────────────────────────────────────────────
bool harness_language_from_name(const std::string& name, HarnessLanguage& out) {
  const std::string l = crix::to_lower(name);
  if (l == "c") out = HarnessLanguage::C;
  else if (l == "cpp" || l == "c++") out = HarnessLanguage::CPP;
  else if (l == "python" || l == "py") out = HarnessLanguage::PYTHON;
  else if (l == "rust" || l == "rs") out = HarnessLanguage::RUST;
  else if (l == "go") out = HarnessLanguage::GO;
  else return false;
  return true;
}

bool load_harness_spec(const std::string& path, HarnessSpec& spec, std::string& error) {
  std::ifstream f(path);
  if (!f.is_open()) {
    error = "could not open " + path;
    return false;
  }
  Json::CharReaderBuilder builder;
  Json::Value root;
  std::string errs;
  if (!Json::parseFromStream(builder, f, &root, &errs) || !root.isObject()) {
    error = "JSON parse error: " + errs;
    return false;
  }
  if (root["language"].isString() && !harness_language_from_name(root["language"].asString(), spec.language)) {
    error = "unknown language " + root["language"].asString();
    return false;
  }
  if (root["function_name"].isString()) spec.function_name = root["function_name"].asString();
  if (root["code"].isString()) spec.function_body = root["code"].asString();
  if (root["example"].isString()) spec.inputs = parse_example_inputs(root["example"].asString());
  if (root["inputs"].isArray()) {
    spec.inputs.clear();
    for (const auto& item : root["inputs"]) {
      spec.inputs.push_back({item["name"].asString(), item["type"].asString(), item["value"].asString()});
    }
  }
  return true;
}

std::string example_in_comment(const std::string& code) {
  std::istringstream lines(code);
  std::string line;
  while (std::getline(lines, line)) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos) continue;
    if (line.compare(i, 2, "//") == 0) i += 2;
    else if (line[i] == '#') i += 1;
    else continue;
    i = line.find_first_not_of(" \t", i);
    if (i != std::string::npos && (line.compare(i, 6, "input:") == 0 || line.compare(i, 6, "Input:") == 0))
      return trim(line.substr(i + 6));
  }
  return "";
}

bool load_answer(const std::string& path, HarnessSpec& spec, std::string& error) {
  const size_t dot = path.rfind('.');
  const std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
  if (ext == "json") {
    if (!load_harness_spec(path, spec, error)) return false;
  } else {
    const bool cpp = ext == "cc" || ext == "cxx";
    if (!harness_language_from_name(cpp ? "cpp" : ext, spec.language)) {
      error = path + ": not an answer CRIX can run (.c, .cpp, .py, .rs, .go or a testcase .json)";
      return false;
    }
    if (!crix::read_text_file(path, spec.function_body)) {
      error = "could not open " + path;
      return false;
    }
    const std::string example = example_in_comment(spec.function_body);
    if (!example.empty()) spec.inputs = parse_example_inputs(example);
  }
  if (spec.function_body.find_first_not_of(" \t\r\n") == std::string::npos) {
    error = path + ": no code";
    return false;
  }
  return true;
}
