#include "server/engine.h"
#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/unique_fd.h"
#include "common/value_utils.h"
#include "visualizer/trace_visual_adapter.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <regex>
#include <signal.h>
#include <sstream>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace {

void on_terminate(int) {
  crix::kill_all_children();   // they write there
  crix::remove_all_temp_files();
  _exit(0);
}

const char *language_name(HarnessLanguage l) {
  switch (l) {
    case HarnessLanguage::C:      return "c";
    case HarnessLanguage::CPP:    return "cpp";
    case HarnessLanguage::PYTHON: return "python";
    case HarnessLanguage::RUST:   return "rust";
    case HarnessLanguage::GO:     return "go";
  }
  return "";
}

const char *stage_name(TracePipelineStage s) {
  switch (s) {
    case TracePipelineStage::HARNESS: return "harness";
    case TracePipelineStage::LSP:     return "lsp";
    case TracePipelineStage::COMPILE: return "compile";
    case TracePipelineStage::TRACE:   return "trace";
    case TracePipelineStage::PLAN:    return "plan";
  }
  return "";
}

const char *failure_stage(TracePipelineResult::Failure f) {
  switch (f) {
    case TracePipelineResult::Failure::NONE:    return "";
    case TracePipelineResult::Failure::HARNESS: return "harness";
    case TracePipelineResult::Failure::MODEL:   return "model";
    case TracePipelineResult::Failure::COMPILE: return "compile";
    case TracePipelineResult::Failure::TRACE:   return "trace";
  }
  return "";
}

std::vector<std::string> trimmed_lines(const std::string &text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const size_t a = line.find_first_not_of(" \t\r");
    out.push_back(a == std::string::npos ? "" : line.substr(a, line.find_last_not_of(" \t\r") - a + 1));
  }
  return out;
}

int answer_line(int harness_line, int offset, int answer_lines) {
  const int l = harness_line - offset;
  return offset >= 0 && l >= 1 && l <= answer_lines ? l : 0;
}

// Compiler messages name the harness file; the user knows only their answer.
std::string in_answer_terms(std::string text, const std::string &path, int offset, int answer_lines) {
  size_t at = 0;
  while (!path.empty() && (at = text.find(path, at)) != std::string::npos) {
    size_t end = at + path.size();
    std::string with = "harness";
    if (end < text.size() && text[end] == ':') {
      size_t d = end + 1;
      while (d < text.size() && isdigit(static_cast<unsigned char>(text[d]))) ++d;
      if (d > end + 1 && d - end < 9) {
        const int l = answer_line(std::atoi(text.c_str() + end + 1), offset, answer_lines);
        if (l > 0) {
          with = "line " + std::to_string(l);
          end = d;
        }
      }
    }
    text.replace(at, end - at, with);
    at += with.size();
  }
  return text;
}

// The line numbers clang and rustc print beside the code: "   54 |     return best".
std::string gutter_in_answer_terms(const std::string &text, int offset, int answer_lines) {
  std::string out;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) {
    const size_t d = line.find_first_not_of(' ');
    const size_t end = d == std::string::npos ? d : line.find_first_not_of("0123456789", d);
    if (end != std::string::npos && end > d && end - d < 9 && line.compare(end, 2, " |") == 0) {
      const int l = answer_line(std::atoi(line.c_str() + d), offset, answer_lines);
      const std::string number = l > 0 ? std::to_string(l) : "";   // the harness's own lines get none
      if (number.size() <= end) line.replace(0, end, std::string(end - number.size(), ' ') + number);
    }
    out += line + "\n";
  }
  if (!out.empty() && (text.empty() || text.back() != '\n')) out.pop_back();
  return out;
}

// "Solution::climb(int)" -> "climb".
std::string short_function(const std::string &name) {
  if (name.find("operator()") != std::string::npos) return "operator()";   // the page finds the lambda's name
  const std::string head = name.substr(0, name.find('('));
  const size_t colon = head.rfind("::");
  const std::string last = colon == std::string::npos ? head : head.substr(colon + 2);
  return last.empty() ? name : last;
}

bool is_linked(Layout l) {
  return l == Layout::LINKED_LIST || l == Layout::BINARY_TREE || l == Layout::NARY_TREE || l == Layout::GRAPH;
}

// lldb shows a Rust char as "U+0029 U+0029 U')'": only the ')' is of interest.
std::string readable(const std::string &value) {
  std::string out;
  size_t at = 0;
  for (;;) {
    const size_t u = value.find("U+", at);
    const size_t q = u == std::string::npos ? u : value.find("U'", u);
    if (q == std::string::npos || value.find_first_not_of("U+0123456789ABCDEFabcdefx ", u) != q + 1)
      return at == 0 ? value : out + value.substr(at);
    out += value.substr(at, u - at);
    at = q + 1;
  }
}

// The calls under way, when there is no structure to draw: innermost first.
Json::Value calls_json(const StepRecord &s, size_t depth) {
  Json::Value j;
  j["title"] = "Calls";
  j["type"] = "";
  j["layout"] = "RECURSION";
  j["pointers"] = Json::arrayValue;
  for (size_t i = 0; i < depth; ++i) {
    const StackFrameInfo &f = s.call_stack[i];
    Json::Value c;
    c["label"] = short_function(f.name);
    std::string vars;
    for (const auto &[name, val] : f.variables)
      if (name != "this" && name != "self") vars += (vars.empty() ? "" : ", ") + name + " = " + readable(val.to_string());
    c["value"] = vars;
    j["cells"].append(c);
  }
  return j;
}

// Whether the code reads or writes grid[row..][col..], or grid[row..] when `col` is empty.
bool indexes_grid(const std::string &code, const std::string &grid, const std::string &row, const std::string &col) {
  static std::map<std::string, bool> known;   // the same few questions at every step
  static std::string known_code;
  if (known_code != code) {
    known.clear();
    known_code = code;
  }
  const std::string pattern = "\\b" + grid + "\\s*\\[\\s*" + row + "\\b" +
                              (col.empty() ? "" : "[^\\]]*\\]\\s*\\[\\s*" + col + "\\b");
  auto it = known.find(pattern);
  if (it == known.end()) it = known.emplace(pattern, std::regex_search(code, std::regex(pattern))).first;
  return it->second;
}

// `lows`: which variable is the lower bound of each structure's window. Once the
// two have crossed, as when a search is over, there is no window left.
Json::Value scene_json(const VisualScene &s, const std::string &code, std::map<std::string, std::string> &lows, const StepRecord &step) {
  Json::Value j;
  j["title"] = s.title;
  j["type"] = s.type_name;
  j["layout"] = layout_name(s.graph.layout);
  const StructureGraph &g = s.graph;
  const bool crossed = !g.window_low.empty() && lows.emplace(s.title, g.window_low).first->second != g.window_low;
  if (g.window_start >= 0 && g.window_end >= 0 && !crossed) {
    j["window"].append(Json::Int64(g.window_start));
    j["window"].append(Json::Int64(g.window_end));
  }
  if (g.focus_index >= 0) j["focus"] = Json::Int64(g.focus_index);
  if (g.compare_a >= 0 && g.compare_b >= 0 && g.compare_a != g.compare_b) {
    j["compare"].append(Json::Int64(g.compare_a));
    j["compare"].append(Json::Int64(g.compare_b));
  }
  if (g.grid_rows > 0) {
    // Which markers are its row and column shows in the code: there may be more of them.
    for (const auto &[row, r] : g.grid_markers)
      for (const auto &[col, c] : g.grid_markers) {
        if (row == col || j.isMember("focusRow") || !indexes_grid(code, s.title, row, col)) continue;
        j["focusRow"] = Json::Int64(r);
        j["focusCol"] = Json::Int64(c);
        j["focusNames"].append(row);
        j["focusNames"].append(col);
      }
    // Indexes, but not of one cell (a neighbour list: "for v in graph[u]").
    for (const auto &[row, r] : g.grid_markers) {
      if (g.grid_markers.size() < 2 || j.isMember("focusRow") || !indexes_grid(code, s.title, row, "")) continue;
      j["focusRow"] = Json::Int64(r);
      j["focusNames"].append(row);
    }
    // Every row the code points at; past the last row there is nothing to mark.
    for (const auto &[row, r] : g.grid_markers) {
      if (r < 0 || r >= g.grid_rows || !indexes_grid(code, s.title, row, "")) continue;
      Json::Value m;
      m["label"] = row;
      m["at"] = Json::Int64(r);
      j["rowMarkers"].append(m);
    }
  }
  // A null pointer comes as one node with the variable's name for id and label.
  if (is_linked(g.layout) && g.edges.empty() && !g.nodes.empty() && g.nodes[0].id == s.title && g.nodes[0].label == s.title)
    j["null"] = true;
  for (const auto &[name, value] : step.variables)
    if (name == s.title && value.total > value.elements.size()) j["total"] = Json::UInt64(value.total);
  const bool grid = g.layout == Layout::GRID;
  if (grid) {   // its values row by row, all rows of one length: "" where one has no cell
    j["rows"] = Json::arrayValue;
    for (int r = 0; r < g.grid_rows; ++r) {
      Json::Value row = Json::arrayValue;
      for (int c = 0; c < g.grid_cols; ++c) row.append(readable(g.nodes[static_cast<size_t>(r * g.grid_cols + c)].label));
      j["rows"].append(row);
    }
  }
  if (!grid && !is_linked(g.layout)) j["cells"] = Json::arrayValue;   // those have rows or nodes instead
  for (const VisualNode &n : s.nodes) {
    if (!j.isMember("cells")) break;
    Json::Value c;
    c["label"] = readable(n.label);
    c["value"] = readable(n.value);
    if (n.is_mutated) c["changed"] = true;
    if (!n.prev_value.empty()) c["prev"] = readable(n.prev_value);
    for (const VisualProperty &p : n.properties) {
      Json::Value f;
      f["name"] = p.name;
      f["value"] = readable(p.value);
      c["fields"].append(f);
    }
    j["cells"].append(c);
  }
  j["pointers"] = Json::arrayValue;
  for (const VisualPointer &p : s.pointers) {
    Json::Value q;
    q["label"] = p.label;
    q["at"] = Json::Int64(p.target_index);
    j["pointers"].append(q);
  }
  // Linked structures: nodes and edges as they are; the page lays them out.
  if (is_linked(g.layout) || g.layout == Layout::HEAP) {
    j["nodes"] = Json::arrayValue;
    for (const StructureNode &n : g.nodes) {
      if (j.isMember("null") && n.id == s.title) continue;
      Json::Value m;
      m["id"] = n.id;
      m["label"] = readable(n.label);
      if (n.is_mutated) m["changed"] = true;
      if (n.marker_only) m["loose"] = true;
      for (const auto &l : n.pointer_labels) m["pointers"].append(l);
      j["nodes"].append(m);
    }
    j["edges"] = Json::arrayValue;
    for (const StructureEdge &e : g.edges) {
      Json::Value m;
      m["from"] = e.from_id;
      m["to"] = e.to_id;
      m["label"] = e.label;
      if (e.is_mutated) m["changed"] = true;
      j["edges"].append(m);
    }
  }
  return j;
}

}  // namespace

std::string json_line(const Json::Value &v) {
  Json::StreamWriterBuilder b;
  b["indentation"] = "";
  b["emitUTF8"] = true;
  return Json::writeString(b, v);
}

bool parse_message(const std::string &line, Json::Value &out) {
  Json::CharReaderBuilder b;
  b["stackLimit"] = 64;
  std::unique_ptr<Json::CharReader> r(b.newCharReader());
  std::string err;
  try {
    return r->parse(line.data(), line.data() + line.size(), &out, &err) && out.isObject();
  } catch (const Json::Exception &) {   // nested deeper than stackLimit
    return false;
  }
}

static std::string input_text(const HarnessSpec &answer) {
  std::string input;
  for (const TestInput &i : answer.inputs) input += (input.empty() ? "" : ", ") + i.name + " = " + i.value;
  return input;
}

std::vector<MidRunOverride> edits_from_message(const Json::Value &msg) {
  std::vector<MidRunOverride> out;
  if (!msg["edits"].isArray()) return out;
  for (const Json::Value &e : msg["edits"]) {
    if (!e.isObject() || !e["step"].isUInt() || !e["name"].isString() || !e["value"].isString()) continue;
    out.push_back({e["step"].asUInt(), e["name"].asString(), e["value"].asString()});
    if (out.size() == 100) break;
  }
  return out;
}

std::string run_message(const HarnessSpec &answer) {
  Json::Value m;
  m["type"] = "run";
  m["language"] = language_name(answer.language);
  m["code"] = answer.function_body;
  if (!answer.function_name.empty()) m["function"] = answer.function_name;
  m["input"] = input_text(answer);
  return json_line(m);
}

bool answer_from_message(const Json::Value &msg, HarnessSpec &answer, std::string &error) {
  auto text = [&](const char *key) { return msg[key].isString() ? msg[key].asString() : std::string(); };
  answer.function_body = text("code");
  answer.function_name = text("function");
  if (answer.function_body.find_first_not_of(" \t\r\n") == std::string::npos) {
    error = "there is no code";
    return false;
  }
  if (!harness_language_from_name(text("language"), answer.language)) {
    error = "unknown language '" + text("language") + "' (c, cpp, python, rust or go)";
    return false;
  }
  std::string input = text("input");
  if (input.empty()) input = example_in_comment(answer.function_body);
  answer.inputs = parse_example_inputs(input);
  if (answer.inputs.empty()) {
    const char *mark = answer.language == HarnessLanguage::PYTHON ? "#" : "//";
    error = std::string("no example input. Add a comment line like\n") + mark + " input: nums = [2,7,11,15], target = 9";
    return false;
  }
  return true;
}

int answer_line_offset(const std::string &harness, const std::string &answer) {
  const std::vector<std::string> h = trimmed_lines(harness), a = trimmed_lines(answer);
  const auto it = std::search(h.begin(), h.end(), a.begin(), a.end());
  return a.empty() || it == h.end() ? -1 : static_cast<int>(it - h.begin());
}

namespace {

// The answer in words a person would use: a list's values, not its structs.
std::string answer_text(const RuntimeValue &v) {
  if (v.type_name.empty() && v.raw_value.empty() && v.elements.empty()) return "";
  const RuntimeValue *node = &v;
  std::string list;
  std::map<std::string, std::string> seen;   // address -> value
  for (int i = 0; i < 200; ++i) {
    // The debugger may show a node it meets again without its fields.
    if (const auto again = seen.find(node->raw_value); again != seen.end()) {
      list += " → back to " + again->second;
      break;
    }
    const RuntimeValue *next = nullptr, *val = nullptr;
    for (const auto &[name, f] : node->fields) {
      if (name == "next") next = &f;
      if (name == "val") val = &f;
    }
    if (!next || !val) break;
    if (node->raw_value.find("0x") != std::string::npos) seen.emplace(node->raw_value, val->to_string());
    list += (list.empty() ? "" : " → ") + val->to_string();
    node = next;
  }
  if (!list.empty()) return list;
  if (v.type_name == "dict" && v.raw_value.rfind("{", 0) == 0) return v.raw_value;   // its keys look like fields
  if (!v.fields.empty() || v.raw_value.rfind("0x", 0) == 0) return "";
  const std::string text = readable(v.to_string());
  return v.total > v.elements.size() ? text + " and more: " + std::to_string(v.total) + " values" : text;
}

Json::Value edit_json(const MidRunEdit &e) {
  Json::Value j;
  j["step"] = Json::UInt64(e.request.step_index);
  j["name"] = e.request.var_name;
  j["value"] = e.request.new_value;
  j["applied"] = e.applied;
  j["before"] = readable(e.before);
  j["after"] = readable(e.after);
  return j;
}

}  // namespace

Json::Value result_message(const TracePipelineResult &res, const HarnessSpec &answer, int line_offset) {
  const int lines = static_cast<int>(trimmed_lines(answer.function_body).size());
  Json::Value m;
  m["type"] = "result";
  m["function"] = res.entry_function;
  m["language"] = language_name(answer.language);
  m["code"] = answer.function_body;
  m["input"] = input_text(answer);
  m["first"] = Json::UInt64(res.first_step);
  m["edits"] = Json::arrayValue;
  for (const MidRunEdit &e : res.edits) m["edits"].append(edit_json(e));
  if (const std::string text = answer_text(res.answer); !text.empty()) m["answer"] = text;
  const std::string harness_file = crix::path_basename(res.source_path);
  if (const RunEnding &end = res.trace.ending; end.how != RunEnding::FINISHED) {
    m["ended"]["how"] = ending_name(end.how);
    m["ended"]["line"] = res.trace.steps.empty() ? 0 : answer_line(res.trace.steps.back().line, line_offset, lines);
    if (!end.reason.empty()) m["ended"]["reason"] = end.reason;
  }
  std::map<std::string, std::string> lows;
  m["steps"] = Json::arrayValue;
  for (size_t i = 0; i < res.trace.steps.size(); ++i) {
    const StepRecord &s = res.trace.steps[i];
    const VisualScene scene = build_visual_scene(s, i < res.plans.size() ? res.plans[i] : RenderPlan{});
    size_t depth = s.call_stack.size();   // the answer's own calls, not the harness's below them
    while (depth > 0 && facts::base_function_name(s.call_stack[depth - 1].name) != res.entry_function) --depth;
    Json::Value j;
    j["line"] = answer_line(s.line, line_offset, lines);
    if (!s.return_value.empty()) j["returned"] = readable(s.return_value);
    if (!s.stdout_chunk.empty()) j["stdout"] = in_answer_terms(s.stdout_chunk, res.source_path, line_offset, lines);
    j["scenes"] = Json::arrayValue;   // the main structure first
    if (scene.recursion) {
      if (depth > 1) j["scenes"].append(calls_json(s, depth));
    } else if (!scene.is_empty) {
      j["scenes"].append(scene_json(scene, answer.function_body, lows, s));
      for (const VisualScene &c : scene.companions) j["scenes"].append(scene_json(c, answer.function_body, lows, s));
    }
    j["watches"] = Json::arrayValue;
    for (const VisualProperty &w : scene.watches) {
      Json::Value v;
      v["name"] = w.name;
      v["value"] = readable(w.value);
      if (w.is_mutated) v["changed"] = true;
      j["watches"].append(v);
    }
    j["vars"] = Json::arrayValue;
    for (const auto &[name, val] : s.variables) {
      Json::Value v;
      v["name"] = name;
      v["type"] = val.type_name;
      v["value"] = readable(val.to_string());
      const auto &mods = s.delta.modified_vars;
      if (std::find(mods.begin(), mods.end(), name) != mods.end()) v["changed"] = true;
      const auto &own = s.call_stack.empty() ? s.variables : s.call_stack[0].variables;
      if (std::none_of(own.begin(), own.end(), [&n = name](const auto &o) { return o.first == n; })) v["outer"] = true;
      j["vars"].append(v);
    }
    j["stack"] = Json::arrayValue;
    for (size_t f = 0; f < depth; ++f)   // library frames between them (std::function, sort) are left out
      if (s.call_stack[f].file.empty() || s.call_stack[f].file == harness_file) j["stack"].append(short_function(s.call_stack[f].name));
    m["steps"].append(j);
  }
  return m;
}

namespace {

// Answers `run` messages, one at a time.
class Engine {
public:
  Engine(const TracePipelineConfig &defaults, const std::string &model_dir) : m_defaults(defaults) {
    m_model.load(model_dir, m_model_error);
  }

  // Until stdin closes. False if messages cannot be received or sent.
  bool serve() {
    if (!take_over_stdio()) return false;
    try {
      std::string buf;
      char chunk[65536];
      for (;;) {
        const ssize_t n = read(m_in.get(), chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        buf.append(chunk, static_cast<size_t>(n));
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
          const std::string line = buf.substr(0, nl);
          buf.erase(0, nl + 1);
          if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
          Json::Value msg;
          m_run = Json::nullValue;
          if (!parse_message(line, msg)) fail("message", "not a JSON message");
          else if (msg["type"] == "run") run(msg);
          else fail("message", "unknown message type");
        }
      }
    } catch (const NobodyListens &) {
      return false;
    }
    return true;
  }

private:
  // Thrown out of a run, so that everything it holds is let go.
  struct NobodyListens {};

  // Messages get their own descriptors: a compiler or language server that
  // reads stdin or prints to stdout must not disturb them.
  bool take_over_stdio() {
    m_in.reset(fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3));
    m_out.reset(fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3));
    const crix::UniqueFd nothing(open("/dev/null", O_RDONLY | O_CLOEXEC));
    if (!m_in || !m_out || !nothing) return false;
    dup2(nothing.get(), STDIN_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    return true;
  }

  void send(Json::Value v) {
    if (m_run.isUInt()) v["run"] = m_run;
    const std::string line = json_line(v) + "\n";
    for (size_t at = 0; at < line.size();) {
      const ssize_t n = write(m_out.get(), line.data() + at, line.size() - at);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) throw NobodyListens();
      at += static_cast<size_t>(n);
    }
  }

  void fail(const char *stage, const std::string &text) {
    Json::Value m;
    m["type"] = "error";
    m["stage"] = stage;
    m["message"] = text;
    send(m);
  }

  void run(const Json::Value &msg) {
    m_run = msg["run"];
    HarnessSpec answer;
    std::string err;
    if (!answer_from_message(msg, answer, err)) return fail("input", err);
    if (!m_model.loaded()) return fail("model", m_model_error);
    auto on_stage = [&](TracePipelineStage s) {
      Json::Value m;
      m["type"] = "stage";
      m["stage"] = stage_name(s);
      send(m);
    };
    TracePipelineConfig cfg = m_defaults;
    cfg.model = &m_model;
    cfg.mid_run_overrides = edits_from_message(msg);
    const TracePipelineResult res = run_answer(answer, cfg, on_stage);
    const int offset = answer_line_offset(res.harness, answer.function_body);
    if (!res.success()) {
      const int lines = static_cast<int>(trimmed_lines(answer.function_body).size());
      std::string message = in_answer_terms(res.error_message, res.source_path, offset, lines);
      if (res.failure == TracePipelineResult::Failure::COMPILE) message = gutter_in_answer_terms(message, offset, lines);
      return fail(failure_stage(res.failure), message);
    }
    Json::Value m = result_message(res, answer, offset);
    // Edits whose step was never reached are reported too.
    for (const MidRunOverride &ov : cfg.mid_run_overrides)
      if (std::none_of(res.edits.begin(), res.edits.end(), [&](const MidRunEdit &e) {
            return e.request.step_index == ov.step_index && e.request.var_name == ov.var_name;
          }))
        m["edits"].append(edit_json({ov, false, "", ""}));
    send(m);
  }

  const TracePipelineConfig &m_defaults;
  PlanModel m_model;
  std::string m_model_error;
  crix::UniqueFd m_in, m_out;
  Json::Value m_run;   // the number the server gave the run under way
};

}  // namespace

int run_engine(const TracePipelineConfig &defaults, const std::string &model_dir) {
  const crix::ScopedSignals stopping({SIGTERM, SIGINT, SIGHUP}, on_terminate);
  signal(SIGPIPE, SIG_IGN);
  return Engine(defaults, model_dir).serve() ? EXIT_SUCCESS : EXIT_FAILURE;
}
