#include "static/program_graph.h"

#include "common/language.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "static/lsp_client.h"

#include <json/json.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <unistd.h>

namespace fs = std::filesystem;

using crix::SourceLanguage;

namespace {

bool is_function_kind(int k) { return k == 6 || k == 9 || k == 12; }          // Method, Constructor, Function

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

// Where the server looks at the document. rust-analyzer analyses nothing outside
// a project: it gets a throwaway one, deleted with this.
class Workspace {
public:
  Workspace(const std::string &abs_path, SourceLanguage lang, const std::string &source)
      : m_root(fs::path(abs_path).parent_path().string()), m_doc(abs_path) {
    if (lang == SourceLanguage::RUST)
      make_project("Cargo.toml", "[package]\nname = \"crix_snippet\"\nversion = \"0.1.0\"\nedition = \"2021\"\n",
                   "src/main.rs", source);
  }

  bool ok() const { return m_ok; }
  const std::string &root() const { return m_root; }   // rootUri directory
  const std::string &doc() const { return m_doc; }     // path of the document the server opens

private:
  void make_project(const char *manifest, const char *text, const char *doc, const std::string &source) {
    m_project.emplace("crix_lsp_");
    m_ok = m_project->write(manifest, text) && m_project->write(doc, source);
    m_root = m_project->path();
    m_doc = m_root + "/" + doc;
  }

  std::string m_root, m_doc;
  bool m_ok = true;
  std::optional<crix::TempDir> m_project;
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

// The graph's symbols, one per definition position.
class SymbolTable {
public:
  explicit SymbolTable(std::vector<ProgramGraph::Symbol> &symbols) : symbols(symbols) {}

  // Index of the symbol defined where `s` is: the one already there, or `s`.
  int add(ProgramGraph::Symbol s) {
    const auto key = std::make_pair(s.def_line, s.def_col);
    const auto it = m_by_def.find(key);
    if (it != m_by_def.end()) return it->second;
    symbols.push_back(std::move(s));
    return m_by_def[key] = static_cast<int>(symbols.size()) - 1;
  }

  std::vector<ProgramGraph::Symbol> &symbols;

private:
  std::map<std::pair<int, int>, int> m_by_def;   // (line, byte col) -> symbol
};

// Byte column of a position in the server's encoding.
struct Columns {
  const std::vector<std::string> &lines;
  bool utf8;

  int operator()(int line, int units) const {
    if (utf8 || line < 0 || line >= static_cast<int>(lines.size())) return units;
    return utf16_to_byte(lines[static_cast<size_t>(line)], units);
  }
};

Json::Value initialize_params(const std::string &root) {
  Json::Value init;
  init["processId"] = static_cast<int>(getpid());
  init["clientInfo"]["name"] = "crix";
  init["rootUri"] = crix::path_to_uri(root);
  Json::Value &td = init["capabilities"]["textDocument"];
  td["documentSymbol"]["hierarchicalDocumentSymbolSupport"] = true;
  td["semanticTokens"]["requests"]["full"] = true;
  td["semanticTokens"]["formats"].append("relative");
  for (const char *t : TOKEN_TYPES) td["semanticTokens"]["tokenTypes"].append(t);
  for (const char *m : TOKEN_MODIFIERS) td["semanticTokens"]["tokenModifiers"].append(m);
  init["capabilities"]["general"]["positionEncodings"].append("utf-8");
  init["capabilities"]["general"]["positionEncodings"].append("utf-16");
  init["capabilities"]["experimental"]["serverStatusNotification"] = true;   // rust-analyzer readiness
  return init;
}

// Hierarchical DocumentSymbol, or flat SymbolInformation (function by containment below).
void add_document_symbol(const Json::Value &n, int fn, const Columns &col, SymbolTable &table) {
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
  s.function = fn;
  const int idx = table.add(std::move(s));
  const int child_fn = is_function_kind(table.symbols[static_cast<size_t>(idx)].kind) ? idx : fn;
  for (const auto &c : n["children"]) add_document_symbol(c, child_fn, col, table);
}

// Variable / parameter declarations from semantic tokens.
std::vector<DeclToken> declaration_tokens(const Json::Value &legend, const Json::Value &data) {
  std::vector<DeclToken> decls;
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
  return decls;
}

void add_declarations(const std::vector<DeclToken> &decls, const std::vector<std::string> &lines, const Columns &col,
                      SymbolTable &table) {
  for (const auto &d : decls) {
    if (d.line >= static_cast<int>(lines.size())) continue;
    const int b0 = col(d.line, d.col), b1 = col(d.line, d.col + d.len);
    ProgramGraph::Symbol s;
    s.name = lines[static_cast<size_t>(d.line)].substr(static_cast<size_t>(b0), static_cast<size_t>(b1 - b0));
    if (s.name.empty() || s.name == "_") continue;
    s.kind = 13;
    s.def_line = d.line;
    s.def_col = b0;
    const int idx = table.add(std::move(s));
    if (d.param) table.symbols[static_cast<size_t>(idx)].param = true;
  }
}

// Enclosing function by containment for symbols the hierarchy did not place.
void place_in_functions(std::vector<ProgramGraph::Symbol> &symbols) {
  for (size_t i = 0; i < symbols.size(); ++i) {
    auto &s = symbols[i];
    if (s.function >= 0) continue;
    int best = -1, span = INT_MAX;
    for (size_t f = 0; f < symbols.size(); ++f) {
      const auto &fn = symbols[f];
      if (f == i || !is_function_kind(fn.kind) || fn.full_start < 0) continue;
      if (s.def_line < fn.full_start || s.def_line > fn.full_end) continue;
      if (fn.full_end - fn.full_start < span) { span = fn.full_end - fn.full_start; best = static_cast<int>(f); }
    }
    s.function = best;
  }
}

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
  if (!crix::read_text_file(abs_path, g.source)) return fail("cannot read " + abs_path);
  const std::vector<std::string> lines = split_lines(g.source);

  const Workspace ws(abs_path, lang, g.source);
  if (!ws.ok()) return fail("cannot create a workspace");
  const std::string uri = crix::path_to_uri(ws.doc());

  std::string cmd = cfg.server_cmd.empty() ? detect_lsp_server(path) : cfg.server_cmd;
  // clangd writes a ~15 MB preamble to /tmp per file and leaves it behind when its session is
  // killed; one session per traced program fills /tmp. Keep preambles in memory instead.
  if (cmd.rfind("clangd", 0) == 0 && cmd.find("--pch-storage") == std::string::npos) cmd += " --pch-storage=memory";
  crix::LspClient lsp;
  if (!crix::program_exists(cmd)) return fail("language server not found on PATH: " + cmd);
  if (!lsp.start(cmd, ws.root())) return fail("cannot start " + cmd);

  // ── initialize ────────────────────────────────────────────────────────────
  Json::Value resp;
  if (!lsp.wait(lsp.send("initialize", initialize_params(ws.root())), resp, cfg.timeout_ms)) return fail("initialize timed out (" + cmd + ")");
  const Json::Value caps = resp["result"]["capabilities"];
  const Columns col{lines, caps["positionEncoding"].asString() == "utf-8"};
  lsp.notify("initialized", Json::objectValue);

  Json::Value open;
  open["textDocument"]["uri"] = uri;
  open["textDocument"]["languageId"] = crix::lsp_language_id(lang);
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

  SymbolTable table(g.symbols);
  for (const auto &n : ds["result"]) add_document_symbol(n, -1, col, table);
  if (st["result"].isObject()) add_declarations(declaration_tokens(stp["legend"], st["result"]["data"]), lines, col, table);
  place_in_functions(g.symbols);

  if (cfg.verbose) {
    std::cerr << "[graph] " << g.symbols.size() << " symbols (" << cmd << ")\n";
  }
  return g;
}
