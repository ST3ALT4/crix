#include "static/program_graph.h"

#include "common/language.h"
#include "common/trace_model.h"
#include "static/lsp_client.h"

#include <json/json.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {
// The command's program: a path, or a name found on $PATH.
bool program_exists(const std::string &cmd) {
  const std::string prog = cmd.substr(0, cmd.find(' '));
  if (prog.find('/') != std::string::npos) return access(prog.c_str(), X_OK) == 0;
  const char *path = std::getenv("PATH");
  std::stringstream dirs(path ? path : "");
  for (std::string dir; std::getline(dirs, dir, ':');)
    if (!dir.empty() && access((dir + "/" + prog).c_str(), X_OK) == 0) return true;
  return false;
}
}  // namespace
using crix::SourceLanguage;

namespace {

bool is_function_kind(int k) { return k == 6 || k == 9 || k == 12; }          // Method, Constructor, Function
bool is_variable_kind(int k) { return k == 13 || k == 14 || k == 18; }        // Variable, Constant, Array

std::vector<std::string> split_lines(const std::string &s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == '\n') { out.push_back(cur); cur.clear(); }
    else cur += c;
  }
  out.push_back(cur);
  return out;
}

// Byte offset in `line` of a position counted in UTF-16 code units.
int utf16_to_byte(const std::string &line, int units) {
  int u = 0;
  size_t i = 0;
  while (i < line.size() && u < units) {
    const unsigned char c = static_cast<unsigned char>(line[i]);
    const size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
    u += len == 4 ? 2 : 1;
    i += len;
  }
  return static_cast<int>(std::min(i, line.size()));
}

std::string hover_text(const Json::Value &c) {
  std::string raw;
  if (c.isString()) raw = c.asString();
  else if (c.isObject()) raw = c["value"].asString();
  else if (c.isArray()) {
    for (const auto &x : c) raw += (raw.empty() ? "" : "\n") + (x.isString() ? x.asString() : x["value"].asString());
  }
  std::string out;
  std::istringstream ss(raw);
  for (std::string line; std::getline(ss, line);) {
    while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
    if (line.rfind("```", 0) == 0 || line == "---" || line.empty()) continue;
    out += (out.empty() ? "" : "\n") + line;
  }
  if (out.size() > 400) out.resize(400);
  return out;
}

// A throwaway project for servers that analyse nothing outside one. Removed on destruction.
struct Workspace {
  std::string root;     // rootUri directory
  std::string doc;      // path of the document the server opens
  std::string tmp;      // temporary directory to remove, if any

  ~Workspace() {
    if (!tmp.empty()) {
      std::error_code ec;
      fs::remove_all(tmp, ec);
    }
  }

  bool make(const std::string &abs_path, SourceLanguage lang, const std::string &source) {
    root = fs::path(abs_path).parent_path().string();
    doc = abs_path;
    if (lang != SourceLanguage::RUST && lang != SourceLanguage::GO) return true;
    std::string tmpl = (fs::temp_directory_path() / "crix-lsp-XXXXXX").string();
    if (!mkdtemp(tmpl.data())) return false;
    tmp = root = tmpl;
    std::ofstream manifest;
    if (lang == SourceLanguage::RUST) {
      fs::create_directories(fs::path(tmp) / "src");
      manifest.open(fs::path(tmp) / "Cargo.toml");
      manifest << "[package]\nname = \"crix_snippet\"\nversion = \"0.1.0\"\nedition = \"2021\"\n";
      doc = (fs::path(tmp) / "src" / "main.rs").string();
    } else {
      manifest.open(fs::path(tmp) / "go.mod");
      manifest << "module crixsnippet\n\ngo 1.21\n";
      doc = (fs::path(tmp) / "main.go").string();
    }
    std::ofstream(doc) << source;
    return manifest.good();
  }
};

const char *TOKEN_TYPES[] = {"namespace", "type", "class", "enum", "interface", "struct", "typeParameter",
                             "parameter", "variable", "property", "enumMember", "event", "function", "method",
                             "macro", "keyword", "modifier", "comment", "string", "number", "regexp", "operator",
                             "decorator"};
const char *TOKEN_MODIFIERS[] = {"declaration", "definition", "readonly", "static", "deprecated", "abstract",
                                 "async", "modification", "documentation", "defaultLibrary"};

struct DeclToken {
  int line, col, len;  // col / len in the server's position encoding
  bool param;
};

} // namespace

// ─────────────────────────────────────────────────────────────────────────────

std::string detect_lsp_server(const std::string &filepath) {
  return crix::default_lsp_server(crix::language_from_path(filepath));
}

ProgramGraph build_program_graph(const std::string &path, const ProgramGraphConfig &cfg) {
  ProgramGraph g;
  auto fail = [&](const std::string &why) {
    if (cfg.verbose) std::cerr << "[graph] " << why << "\n";
    return ProgramGraph{};
  };

  char buf[PATH_MAX];
  const std::string abs_path = realpath(path.c_str(), buf) ? std::string(buf) : path;
  const SourceLanguage lang = crix::language_from_path(path);
  g.path = path;
  g.language = crix::lsp_language_id(lang);
  if (!crix::read_text_file(abs_path, g.source)) return fail("cannot read " + abs_path);
  const std::vector<std::string> lines = split_lines(g.source);

  Workspace ws;
  if (!ws.make(abs_path, lang, g.source)) return fail("cannot create a workspace");
  const std::string uri = crix::path_to_uri(ws.doc);

  std::string cmd = cfg.server_cmd.empty() ? detect_lsp_server(path) : cfg.server_cmd;
  // clangd writes a ~15 MB preamble to /tmp per file and leaves it behind when its session is
  // killed; one session per traced program fills /tmp. Keep preambles in memory instead.
  if (cmd.rfind("clangd", 0) == 0 && cmd.find("--pch-storage") == std::string::npos) cmd += " --pch-storage=memory";
  crix::LspClient lsp;
  if (!program_exists(cmd)) return fail("language server not found on PATH: " + cmd);
  if (!lsp.start(cmd, ws.root)) return fail("cannot start " + cmd);

  // ── initialize ────────────────────────────────────────────────────────────
  Json::Value init;
  init["processId"] = static_cast<int>(getpid());
  init["clientInfo"]["name"] = "crix";
  init["rootUri"] = crix::path_to_uri(ws.root);
  Json::Value &td = init["capabilities"]["textDocument"];
  td["documentSymbol"]["hierarchicalDocumentSymbolSupport"] = true;
  td["hover"]["contentFormat"].append("plaintext");
  td["hover"]["contentFormat"].append("markdown");
  td["semanticTokens"]["requests"]["full"] = true;
  td["semanticTokens"]["formats"].append("relative");
  for (const char *t : TOKEN_TYPES) td["semanticTokens"]["tokenTypes"].append(t);
  for (const char *m : TOKEN_MODIFIERS) td["semanticTokens"]["tokenModifiers"].append(m);
  init["capabilities"]["general"]["positionEncodings"].append("utf-8");
  init["capabilities"]["general"]["positionEncodings"].append("utf-16");
  init["capabilities"]["experimental"]["serverStatusNotification"] = true;   // rust-analyzer readiness
  if (lang == SourceLanguage::GO) init["initializationOptions"]["semanticTokens"] = true;

  Json::Value resp;
  if (!lsp.wait(lsp.send("initialize", init), resp, cfg.timeout_ms)) return fail("initialize timed out (" + cmd + ")");
  const Json::Value caps = resp["result"]["capabilities"];
  const bool utf8 = caps["positionEncoding"].asString() == "utf-8";
  auto col = [&](int line, int units) {
    if (utf8 || line < 0 || line >= static_cast<int>(lines.size())) return units;
    return utf16_to_byte(lines[static_cast<size_t>(line)], units);
  };
  lsp.notify("initialized", Json::objectValue);

  Json::Value open;
  open["textDocument"]["uri"] = uri;
  open["textDocument"]["languageId"] = g.language;
  open["textDocument"]["version"] = 1;
  open["textDocument"]["text"] = g.source;
  lsp.notify("textDocument/didOpen", open);

  if (lang == SourceLanguage::RUST) {
    const bool ready = lsp.wait_notification([](const Json::Value &m) {
      return m["method"].asString() == "experimental/serverStatus" && m["params"]["quiescent"].asBool();
    }, cfg.ready_timeout_ms);
    if (!ready && cfg.verbose) std::cerr << "[graph] rust-analyzer not ready; continuing\n";
  }

  // ── documentSymbol + semanticTokens ─────────────────────────────────────────
  Json::Value doc_params;
  doc_params["textDocument"]["uri"] = uri;
  const int ds_id = lsp.send("textDocument/documentSymbol", doc_params);
  const Json::Value &stp = caps["semanticTokensProvider"];
  const int st_id = stp.isObject() ? lsp.send("textDocument/semanticTokens/full", doc_params) : -1;

  Json::Value ds, st;
  if (!lsp.wait(ds_id, ds, cfg.timeout_ms)) return fail("documentSymbol timed out (" + cmd + ")");
  if (st_id >= 0 && !lsp.wait(st_id, st, cfg.timeout_ms) && cfg.verbose) std::cerr << "[graph] semanticTokens timed out\n";

  std::map<std::pair<int, int>, int> by_def;   // (line, byte col) -> symbol
  auto add_symbol = [&](ProgramGraph::Symbol s) {
    auto key = std::make_pair(s.def_line, s.def_col);
    auto it = by_def.find(key);
    if (it != by_def.end()) return it->second;
    g.symbols.push_back(std::move(s));
    return by_def[key] = static_cast<int>(g.symbols.size()) - 1;
  };

  // Hierarchical DocumentSymbol, or flat SymbolInformation (owner/function by containment below).
  std::function<void(const Json::Value &, int, int)> walk = [&](const Json::Value &n, int owner, int fn) {
    const bool flat = n.isMember("location");
    const Json::Value &range = flat ? n["location"]["range"] : n["range"];
    const Json::Value &sel = flat ? range : n["selectionRange"];
    ProgramGraph::Symbol s;
    s.name = n["name"].asString();
    s.kind = n["kind"].asInt();
    s.def_line = sel["start"]["line"].asInt();
    s.def_col = col(s.def_line, sel["start"]["character"].asInt());
    s.full_start = range["start"]["line"].asInt();
    s.full_end = range["end"]["line"].asInt();
    s.owner = owner;
    s.function = fn;
    const int idx = add_symbol(std::move(s));
    const int child_fn = is_function_kind(g.symbols[static_cast<size_t>(idx)].kind) ? idx : fn;
    for (const auto &c : n["children"]) walk(c, idx, child_fn);
  };
  for (const auto &n : ds["result"]) walk(n, -1, -1);

  // Variable / parameter declarations from semantic tokens.
  std::vector<DeclToken> decls;
  if (st["result"].isObject() && stp.isObject()) {
    const Json::Value &legend = stp["legend"];
    const Json::Value &data = st["result"]["data"];
    int line = 0, c = 0;
    for (Json::ArrayIndex k = 0; k + 4 < data.size(); k += 5) {
      const int dl = data[k].asInt(), dc = data[k + 1].asInt(), len = data[k + 2].asInt();
      const int type = data[k + 3].asInt(), mods = data[k + 4].asInt();
      line += dl;
      c = dl == 0 ? c + dc : dc;
      const std::string tname = legend["tokenTypes"][type].asString();
      if (tname != "variable" && tname != "parameter") continue;
      bool decl = false;
      for (Json::ArrayIndex b = 0; b < legend["tokenModifiers"].size(); ++b) {
        const std::string m = legend["tokenModifiers"][b].asString();
        if ((mods >> b & 1) && (m == "declaration" || m == "definition")) decl = true;
      }
      if (decl) decls.push_back({line, c, len, tname == "parameter"});
    }
  }
  for (const auto &d : decls) {
    if (d.line >= static_cast<int>(lines.size())) continue;
    const int b0 = col(d.line, d.col), b1 = col(d.line, d.col + d.len);
    ProgramGraph::Symbol s;
    s.name = lines[static_cast<size_t>(d.line)].substr(static_cast<size_t>(b0), static_cast<size_t>(b1 - b0));
    if (s.name.empty() || s.name == "_") continue;
    s.kind = 13;
    s.def_line = d.line;
    s.def_col = b0;
    const int idx = add_symbol(std::move(s));
    if (d.param) g.symbols[static_cast<size_t>(idx)].param = true;
  }

  // No semantic tokens (pyright): parameters from each function's signature,
  // name-first ("name", "name: T", "*args", "name=default").
  if (decls.empty() && !stp.isObject()) {
    const size_t nsym = g.symbols.size();
    for (size_t f = 0; f < nsym; ++f) {
      if (!is_function_kind(g.symbols[f].kind)) continue;
      int line = g.symbols[f].def_line;
      size_t pos = static_cast<size_t>(std::max(0, g.symbols[f].def_col));
      if (line < 0 || line >= static_cast<int>(lines.size())) continue;
      // find '(' after the name, then walk the parameter list (possibly multi-line)
      pos = lines[static_cast<size_t>(line)].find('(', pos);
      if (pos == std::string::npos) continue;
      ++pos;
      int depth = 0;
      bool at_param_start = true;
      for (; line < static_cast<int>(lines.size()); ++line, pos = 0) {
        const std::string &l = lines[static_cast<size_t>(line)];
        bool done = false;
        while (pos < l.size()) {
          const char c = l[pos];
          if (c == '(' || c == '[' || c == '{') { ++depth; ++pos; continue; }
          if (c == ')' || c == ']' || c == '}') {
            if (depth == 0) { done = true; break; }
            --depth; ++pos; continue;
          }
          if (c == ',' && depth == 0) { at_param_start = true; ++pos; continue; }
          if (at_param_start && (std::isalpha(static_cast<unsigned char>(c)) || c == '_')) {
            size_t e = pos;
            while (e < l.size() && (std::isalnum(static_cast<unsigned char>(l[e])) || l[e] == '_')) ++e;
            ProgramGraph::Symbol ps;
            ps.name = l.substr(pos, e - pos);
            ps.kind = 13;
            ps.param = true;
            ps.def_line = line;
            ps.def_col = static_cast<int>(pos);
            ps.function = static_cast<int>(f);
            ps.owner = static_cast<int>(f);
            g.symbols[static_cast<size_t>(add_symbol(std::move(ps)))].param = true;   // also when documentSymbol had it
            at_param_start = false;
            pos = e;
            continue;
          }
          if (c != ' ' && c != '\t' && c != '*' && c != '&') at_param_start = false;
          ++pos;
        }
        if (done) break;
      }
    }
  }

  // A "variable" declared after a member access (pyright: `self.val = val`) is a field.
  for (auto &sym : g.symbols) {
    if (!is_variable_kind(sym.kind) || sym.def_line < 0 || sym.def_line >= static_cast<int>(lines.size())) continue;
    const std::string &l = lines[static_cast<size_t>(sym.def_line)];
    int c = std::min(sym.def_col, static_cast<int>(l.size())) - 1;
    while (c >= 0 && (l[static_cast<size_t>(c)] == ' ' || l[static_cast<size_t>(c)] == '\t')) --c;
    if (c >= 0 && l[static_cast<size_t>(c)] == '.') sym.kind = 8;   // Field
  }

  // Enclosing function (and owner) by containment for symbols the hierarchy did not place.
  for (size_t i = 0; i < g.symbols.size(); ++i) {
    auto &s = g.symbols[i];
    if (s.function >= 0) continue;
    int best = -1, span = INT_MAX;
    for (size_t f = 0; f < g.symbols.size(); ++f) {
      const auto &fs_ = g.symbols[f];
      if (f == i || !is_function_kind(fs_.kind) || fs_.full_start < 0) continue;
      if (s.def_line < fs_.full_start || s.def_line > fs_.full_end) continue;
      if (fs_.full_end - fs_.full_start < span) { span = fs_.full_end - fs_.full_start; best = static_cast<int>(f); }
    }
    s.function = best;
    if (s.owner < 0) s.owner = best;
  }

  // ── documentHighlight + hover per symbol (pipelined) ────────────────────────
  std::vector<std::pair<int, int>> ids(g.symbols.size(), {-1, -1});
  auto provides = [&](const char *k) {
    const Json::Value &v = caps[k];
    return !v.isNull() && !(v.isBool() && !v.asBool());
  };
  const bool has_highlight = provides("documentHighlightProvider");
  const bool has_hover = provides("hoverProvider");
  auto position = [&](const ProgramGraph::Symbol &s) {
    Json::Value p;
    p["textDocument"]["uri"] = uri;
    int units = s.def_col;
    if (!utf8 && s.def_line < static_cast<int>(lines.size())) {   // byte -> UTF-16 units
      units = 0;
      const std::string &l = lines[static_cast<size_t>(s.def_line)];
      for (size_t i = 0; i < l.size() && static_cast<int>(i) < s.def_col;) {
        const unsigned char ch = static_cast<unsigned char>(l[i]);
        const size_t len = ch < 0x80 ? 1 : (ch >> 5) == 0x6 ? 2 : (ch >> 4) == 0xE ? 3 : 4;
        units += len == 4 ? 2 : 1;
        i += len;
      }
    }
    p["position"]["line"] = s.def_line;
    p["position"]["character"] = units;
    return p;
  };
  for (size_t i = 0; i < g.symbols.size(); ++i) {
    const Json::Value p = position(g.symbols[i]);
    if (has_highlight) ids[i].first = lsp.send("textDocument/documentHighlight", p);
    if (has_hover) ids[i].second = lsp.send("textDocument/hover", p);
  }

  std::map<std::pair<int, int>, size_t> occ_at;   // (line, start) -> occurrence
  auto add_occ = [&](int line, int start, int end, int sym) {
    const auto &s = g.symbols[static_cast<size_t>(sym)];
    const bool is_def = line == s.def_line && start == s.def_col;
    auto it = occ_at.find({line, start});
    if (it != occ_at.end()) {
      auto &o = g.occurrences[it->second];
      if (is_def && !o.is_def) o = {line, start, end, sym, true};   // a symbol owns its own definition
      return;
    }
    occ_at[{line, start}] = g.occurrences.size();
    g.occurrences.push_back({line, start, end, sym, is_def});
  };
  bool timed_out = false;
  for (size_t i = 0; i < g.symbols.size() && !timed_out; ++i) {
    Json::Value r;
    if (ids[i].first >= 0) {
      if (!lsp.wait(ids[i].first, r, cfg.timeout_ms)) { timed_out = true; break; }
      for (const auto &h : r["result"]) {
        const int l = h["range"]["start"]["line"].asInt();
        if (h["range"]["end"]["line"].asInt() != l) continue;
        add_occ(l, col(l, h["range"]["start"]["character"].asInt()), col(l, h["range"]["end"]["character"].asInt()),
                static_cast<int>(i));
      }
    }
    if (ids[i].second >= 0) {
      if (!lsp.wait(ids[i].second, r, cfg.timeout_ms)) { timed_out = true; break; }
      if (r["result"].isObject()) g.symbols[i].hover = hover_text(r["result"]["contents"]);
    }
  }
  if (timed_out && cfg.verbose) std::cerr << "[graph] highlight/hover timed out; graph is partial\n";
  for (size_t i = 0; i < g.symbols.size(); ++i) {   // every definition is an occurrence
    const auto &s = g.symbols[i];
    if (s.def_line >= 0 && s.def_line < static_cast<int>(lines.size()))
      add_occ(s.def_line, s.def_col, s.def_col + static_cast<int>(s.name.size()), static_cast<int>(i));
  }
  std::sort(g.occurrences.begin(), g.occurrences.end(), [](const auto &a, const auto &b) {
    return a.line != b.line ? a.line < b.line : a.start < b.start;
  });

  if (cfg.verbose) {
    std::cerr << "[graph] " << g.symbols.size() << " symbols, " << g.occurrences.size() << " occurrences ("
              << cmd << ")\n";
  }
  return g;
}

// ─────────────────────────────────────────────────────────────────────────────

namespace {

// "Solution::maxDepth(int)::Node::Node(int)" -> "Node"; "main.main" -> "main".
std::string base_function(const std::string &qualified) {
  std::string s;
  int depth = 0;
  for (char c : qualified) {   // drop parameter lists
    if (c == '(') ++depth;
    else if (c == ')') depth = std::max(0, depth - 1);
    else if (depth == 0) s += c;
  }
  for (const char *sep : {"::", "."}) {
    const size_t p = s.rfind(sep);
    if (p != std::string::npos) s = s.substr(p + std::string(sep).size());
  }
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

} // namespace

namespace {

// Variable `name` declared in function `fn` (latest declaration at or before
// the 1-based `line`, else the earliest), or with `globals` a global of that name.
int find_variable(const ProgramGraph &g, const std::string &function_name, const std::string &var_name, int line,
                  bool globals) {
  const std::string fn = base_function(function_name);
  const std::string name = var_name.substr(0, var_name.find(" @ "));
  const int line0 = line - 1;
  int best = -1;
  for (size_t i = 0; i < g.symbols.size(); ++i) {
    const auto &s = g.symbols[i];
    if (s.name != name || !is_variable_kind(s.kind)) continue;
    if (s.function < 0) {
      if (globals && best < 0) best = static_cast<int>(i);
      continue;
    }
    if (globals || g.symbols[static_cast<size_t>(s.function)].name != fn) continue;
    if (best < 0) { best = static_cast<int>(i); continue; }
    const auto &b = g.symbols[static_cast<size_t>(best)];
    const bool s_ok = line0 < 0 || s.def_line <= line0, b_ok = line0 < 0 || b.def_line <= line0;
    if ((s_ok && !b_ok) || (s_ok == b_ok && (s_ok ? s.def_line > b.def_line : s.def_line < b.def_line)))
      best = static_cast<int>(i);
  }
  return best;
}

} // namespace

int ProgramGraph::resolve(const std::string &function_name, const std::string &var_name, int line) const {
  const int r = find_variable(*this, function_name, var_name, line, false);
  return r >= 0 ? r : find_variable(*this, function_name, var_name, line, true);
}

int ProgramGraph::resolve(const StepRecord &step, const std::string &var_name) const {
  int r = find_variable(*this, step.function_name, var_name, step.line, false);
  for (size_t i = 1; r < 0 && i < step.call_stack.size(); ++i)
    r = find_variable(*this, step.call_stack[i].name, var_name, step.call_stack[i].line, false);
  return r >= 0 ? r : find_variable(*this, step.function_name, var_name, step.line, true);
}

std::string ProgramGraph::to_json() const {
  Json::Value j;
  j["path"] = path;
  j["language"] = language;
  j["source"] = source;
  j["symbols"] = Json::arrayValue;
  for (const auto &s : symbols) {
    Json::Value o;
    o["name"] = s.name;
    o["kind"] = s.kind;
    o["param"] = s.param;
    o["def"].append(s.def_line);
    o["def"].append(s.def_col);
    o["full"].append(s.full_start);
    o["full"].append(s.full_end);
    o["hover"] = s.hover;
    o["owner"] = s.owner;
    o["function"] = s.function;
    j["symbols"].append(o);
  }
  j["occurrences"] = Json::arrayValue;
  for (const auto &oc : occurrences) {
    Json::Value o;
    o.append(oc.line);
    o.append(oc.start);
    o.append(oc.end);
    o.append(oc.sym);
    o.append(oc.is_def ? 1 : 0);
    j["occurrences"].append(o);
  }
  Json::StreamWriterBuilder w;
  w["indentation"] = "";
  return Json::writeString(w, j);
}
