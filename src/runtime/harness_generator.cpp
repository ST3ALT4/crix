#include "runtime/harness_generator.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "runtime/harness_code.h"
#include "runtime/harness_emit.h"

#include <json/json.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <utility>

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

// LeetCode's C: "<x>Size", "<x>ColSize" and "return..." are filled by the harness.
bool filled_by_harness(const Param& p, L lang) {
  const std::string n = normalize_name(p.name);
  auto ends = [&](const char* with) { return n.size() > std::strlen(with) && n.compare(n.size() - std::strlen(with), std::string::npos, with) == 0; };
  return lang == L::C && (ends("size") || ends("sizes") || n.rfind("return", 0) == 0);
}

// Picks the entry function: `wanted` by name (Rust snake_case matches too), else
// the one whose parameters match the most input names. A function that another
// one calls is a helper; of equals, the last one is LeetCode's.
const FuncSig* pick_entry(const std::vector<FuncSig>& fns, const HarnessSpec& spec, const std::string& blank) {
  if (!spec.function_name.empty()) {
    const FuncSig* named = nullptr;
    for (const FuncSig& f : fns)
      if (normalize_name(f.name) == normalize_name(spec.function_name) && (!named || (f.entry && !named->entry))) named = &f;
    return named;
  }
  std::set<std::string> in_names;
  for (const auto& in : spec.inputs) in_names.insert(normalize_name(in.name));
  auto is_helper = [&](const FuncSig& f) {
    return std::any_of(fns.begin(), fns.end(), [&](const FuncSig& o) {
      return o.entry && o.name != f.name && contains_word(blank.substr(o.body, o.end - o.body), f.name);
    });
  };
  const FuncSig* best = nullptr;
  std::pair<bool, int> best_score;
  for (const FuncSig& f : fns) {
    if (!f.entry || f.name == "main" || f.name.rfind("crix_h_", 0) == 0 || f.name == "new" || f.name == "__init__" ||
        f.name == "ListNode" || f.name == "TreeNode")
      continue;
    // +2 per parameter an input fills, -1 per one nothing fills
    int score = 0;
    size_t matched = 0, open = 0;
    for (const auto& p : f.params) {
      if (in_names.count(normalize_name(p.name))) { score += 2; ++matched; }
      else if (!p.optional && !filled_by_harness(p, spec.language)) { score -= 1; ++open; }
    }
    const bool fits = matched + open <= spec.inputs.size();
    // No name in common: then the inputs are taken in order, if their number fits.
    if (!matched) score = f.params.empty() ? -1 : open == spec.inputs.size() ? 0 : -100 - static_cast<int>(open);
    const std::pair<bool, int> rank{fits && !is_helper(f), score};
    if (!best || rank >= best_score) { best_score = rank; best = &f; }
  }
  return best;
}

bool builds(const Bound& b, Base base, L lang) {
  const VType t = lang == L::C ? VType{scalar_base(b.param.type), 0} : canonical(b.param.type, lang);
  return b.input && t.base == base && t.dims == 0 && b.value.isArray();
}

// Inputs that are no parameters but say how to build one: the `pos` of a linked list's cycle.
bool bind_extra(const TestInput& in, std::vector<Bound>& out, std::string& error, L lang) {
  if (normalize_name(in.name) != "pos") return false;
  Json::Value pos;
  const auto list = std::find_if(out.begin(), out.end(), [&](const Bound& b) { return builds(b, Base::LIST, lang); });
  if (list == out.end() || !parse_value(in.value, pos) || !pos.isInt()) return false;
  if (pos.asInt() >= static_cast<int>(list->value.size())) error = "pos = " + in.value + " is outside the list";
  else if (lang == L::RUST && pos.asInt() >= 0) error = "a Box list in Rust cannot have a cycle";
  else list->cycle = pos.asInt();
  return true;
}

// "p = 5" for a TreeNode: the node of that value in the tree among the inputs.
bool bind_node(Bound& b, const std::vector<Bound>& out, std::string& error, L lang) {
  if (!b.input || !b.value.isInt() || !contains_word(b.param.type, "TreeNode")) return true;
  const auto tree = std::find_if(out.begin(), out.end(), [&](const Bound& o) { return builds(o, Base::TREE, lang); });
  if (tree == out.end()) return true;   // the type check refuses it
  if (std::none_of(tree->value.begin(), tree->value.end(), [&](const Json::Value& v) { return v == b.value; })) {
    error = "there is no node " + b.input->value + " in " + tree->param.name;
    return false;
  }
  b.node_of = tree->param.name;
  return true;
}

// Binds inputs to parameters by name, else in order when as many are left of both.
// Nothing is left out or made up: an answer that runs on other data teaches something wrong.
bool bind(const FuncSig& f, const HarnessSpec& spec, std::vector<Bound>& out, std::string& error, L lang) {
  std::vector<const TestInput*> left;
  for (const TestInput& i : spec.inputs) left.push_back(&i);
  auto fill = [&](Bound& b, size_t i) {
    b.input = left[i];
    left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
    if (parse_value(b.input->value, b.value)) return true;
    error = "cannot parse value of '" + b.input->name + "': " + b.input->value;
    return false;
  };
  for (const Param& p : f.params) {
    out.emplace_back().param = p;
    for (size_t i = 0; i < left.size(); ++i)
      if (normalize_name(left[i]->name) == normalize_name(p.name)) {
        if (!fill(out.back(), i)) return false;
        break;
      }
  }
  for (size_t i = left.size(); i-- > 0;)
    if (bind_extra(*left[i], out, error, lang)) left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
  if (!error.empty()) return false;

  auto needs = [&](const Bound& b) { return !b.input && !filled_by_harness(b.param, lang); };
  auto open = [&](bool optional) {
    return static_cast<size_t>(std::count_if(out.begin(), out.end(), [&](const Bound& b) { return needs(b) && (optional || !b.param.optional); }));
  };
  // C's sizes may have any name: there, only the inputs decide.
  if (!left.empty() && (left.size() == open(true) || left.size() == open(false) || (lang == L::C && left.size() == out.size()))) {
    const bool all = left.size() != open(false);
    for (Bound& b : out)
      if (!left.empty() && needs(b) && (all || !b.param.optional) && !fill(b, 0)) return false;
  }
  if (!left.empty()) {
    error = "the input has '" + left[0]->name + "', but " + f.name + " has no parameter for it";
    return false;
  }
  while (!out.empty() && !out.back().input && out.back().param.optional) out.pop_back();   // the default stands
  for (Bound& b : out) {
    if (!b.input && lang != L::C) {
      error = "no input for parameter '" + b.param.name + "' of " + f.name;
      return false;
    }
    if (contains_word(b.param.type, "Node")) {
      error = "'" + b.param.name + "' is a Node: problems with their own Node class (graphs, N-ary trees, random pointers) are not supported yet";
      return false;
    }
    if (!bind_node(b, out, error, lang)) return false;
  }
  return true;
}

// Why no function can be called.
std::string no_entry(const HarnessSpec& spec, const std::vector<FuncSig>& fns, const std::string& blank) {
  if (!spec.function_name.empty()) return "function '" + spec.function_name + "' not found";
  if (!fns.empty() && (contains_word(blank, "class") || contains_word(blank, "impl")))
    return "there is no function of a Solution to call. Problems where you design a class (LRUCache, Trie) are not supported yet";
  return "no function found in the code";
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
  error.clear();
  if (spec.function_body.empty()) {
    error = "function_body is empty";
    return "";
  }
  const std::string blank = blank_comments(spec.function_body, spec.language);
  const std::vector<FuncSig> fns = find_functions(spec.function_body, spec.language);
  const bool go = spec.language == HarnessLanguage::GO, rust = spec.language == HarnessLanguage::RUST;
  if ((go || rust) && std::any_of(fns.begin(), fns.end(), [](const FuncSig& f) { return f.name == "main" && f.entry; })) {
    error = "leave out your own main: crix adds one that calls your function";
    return "";
  }
  if (go && blank.compare(std::min(blank.size(), blank.find_first_not_of(" \t\r\n")), 8, "package ") == 0) {
    error = "leave out the package and import lines: crix adds them";
    return "";
  }
  const FuncSig* f = pick_entry(fns, spec, blank);
  if (!f) {
    error = no_entry(spec, fns, blank);
    return "";
  }
  function_name = f->name;
  std::vector<Bound> args;
  try {   // jsoncpp throws when a value is not what the type asks for
    if (!bind(*f, spec, args, error, spec.language)) return "";
    return emit_harness(spec, blank, *f, args, error);
  } catch (const Misfit& e) {
    error = e.what();
    return "";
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
