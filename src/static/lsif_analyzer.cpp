#include "static/lsif_analyzer.h"

#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <climits>
#include <unistd.h>
#include <json/json.h>

namespace {

// ── Helpers for URI and path resolution ──────────────────────────────────────

static std::string normalize_path(const std::string& p) {
  std::string s = p;
  if (s.rfind("file://", 0) == 0) {
    s = s.substr(7);
  }
  std::string clean;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '/' && !clean.empty() && clean.back() == '/') continue;
    clean += s[i];
  }
  return clean;
}

static bool path_matches(const std::string& doc_uri, const std::string& target_path) {
  std::string doc = normalize_path(doc_uri);
  std::string target = normalize_path(target_path);

  if (doc == target) return true;

  char doc_buf[PATH_MAX], target_buf[PATH_MAX];
  if (realpath(doc.c_str(), doc_buf) && realpath(target.c_str(), target_buf)) {
    if (std::string(doc_buf) == std::string(target_buf)) return true;
  }

  // Suffix matching: e.g. target="tests/bubble_sort.c", doc="/root/tests/bubble_sort.c"
  if (doc.size() > target.size()) {
    if (doc.rfind('/' + target) == doc.size() - target.size() - 1) return true;
  }
  if (target.size() > doc.size()) {
    if (target.rfind('/' + doc) == target.size() - doc.size() - 1) return true;
  }

  // Basename match as fallback
  auto doc_slash = doc.rfind('/');
  auto target_slash = target.rfind('/');
  std::string doc_base = (doc_slash == std::string::npos) ? doc : doc.substr(doc_slash + 1);
  std::string target_base = (target_slash == std::string::npos) ? target : target.substr(target_slash + 1);
  return !doc_base.empty() && doc_base == target_base;
}

static std::string id_to_string(const Json::Value& v) {
  if (v.isInt() || v.isInt64() || v.isUInt() || v.isUInt64()) {
    return std::to_string(v.asInt64());
  }
  if (v.isString()) {
    return v.asString();
  }
  return "";
}

static int parse_symbol_kind(const Json::Value& val) {
  if (val.isInt()) return val.asInt();
  if (val.isString()) {
    std::string s = val.asString();
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    if (s == "variable" || s == "var" || s == "parameter" || s == "param") return static_cast<int>(LspSymbolKind::Variable);
    if (s == "field" || s == "member")       return static_cast<int>(LspSymbolKind::Field);
    if (s == "constant" || s == "const")     return static_cast<int>(LspSymbolKind::Constant);
    if (s == "function" || s == "func" || s == "fn") return static_cast<int>(LspSymbolKind::Function);
    if (s == "method")                       return static_cast<int>(LspSymbolKind::Method);
    if (s == "class")                        return static_cast<int>(LspSymbolKind::Class);
    if (s == "struct")                       return static_cast<int>(LspSymbolKind::Struct);
    if (s == "enum")                         return static_cast<int>(LspSymbolKind::Enum);
    if (s == "enummember")                   return static_cast<int>(LspSymbolKind::EnumMember);
    if (s == "property")                     return static_cast<int>(LspSymbolKind::Property);
    if (s == "array")                        return static_cast<int>(LspSymbolKind::Array);
  }
  return static_cast<int>(LspSymbolKind::Variable);
}

static bool is_variable_kind(int k) {
  return k == static_cast<int>(LspSymbolKind::Variable)    // 13
      || k == static_cast<int>(LspSymbolKind::Field)        // 8
      || k == static_cast<int>(LspSymbolKind::Constant)     // 14
      || k == static_cast<int>(LspSymbolKind::EnumMember)   // 22
      || k == static_cast<int>(LspSymbolKind::Property)     // 7
      || k == static_cast<int>(LspSymbolKind::Array);       // 18
}

static bool is_scope_kind(int k) {
  return k == static_cast<int>(LspSymbolKind::Function)    // 12
      || k == static_cast<int>(LspSymbolKind::Method)       // 6
      || k == static_cast<int>(LspSymbolKind::Constructor)  // 9
      || k == static_cast<int>(LspSymbolKind::Class)        // 5
      || k == static_cast<int>(LspSymbolKind::Struct)       // 23
      || k == static_cast<int>(LspSymbolKind::Enum)         // 10
      || k == static_cast<int>(LspSymbolKind::Namespace)    // 3
      || k == static_cast<int>(LspSymbolKind::Module);      // 2
}

struct RangeData {
  int start_line = 0;
  int start_col  = 0;
  int end_line   = 0;
  int end_col    = 0;
  std::string name;
  int kind = 0;
  std::string detail;
  std::string tag_type;
};

struct ScopeSpan {
  std::string name;
  int start_line;
  int end_line;
};

// Recursively collect symbols from DocumentSymbol hierarchy
static void collect_hierarchical_symbols(const Json::Value& sym,
                                         const std::string& parent_scope,
                                         SymbolList& result) {
  if (!sym.isObject()) return;

  const int kind         = parse_symbol_kind(sym.get("kind", 0));
  const std::string name = sym.get("name", "").asString();

  int line = 0, col = 0;
  if (sym.isMember("range") && sym["range"].isMember("start")) {
    line = sym["range"]["start"].get("line", 0).asInt();
    col  = sym["range"]["start"].get("character", 0).asInt();
  } else if (sym.isMember("selectionRange") && sym["selectionRange"].isMember("start")) {
    line = sym["selectionRange"]["start"].get("line", 0).asInt();
    col  = sym["selectionRange"]["start"].get("character", 0).asInt();
  }

  if (is_variable_kind(kind) && !name.empty()) {
    LspSymbolInfo info;
    info.name       = name;
    info.kind       = static_cast<LspSymbolKind>(kind);
    info.scope_name = parent_scope;
    info.line       = line;
    info.col        = col;
    info.detail     = sym.get("detail", "").asString();
    result.push_back(std::move(info));
  }

  const std::string child_scope = is_scope_kind(kind) ? name : parent_scope;

  const Json::Value& children = sym["children"];
  if (children.isArray()) {
    for (const auto& child : children) {
      collect_hierarchical_symbols(child, child_scope, result);
    }
  }
}

// Extract string contents from hoverResult
static std::string extract_hover_text(const Json::Value& hover_res) {
  if (!hover_res.isObject()) return "";
  const Json::Value& res = hover_res.isMember("result") ? hover_res["result"] : hover_res;
  if (res.isNull()) return "";

  if (res.isString()) return res.asString();

  if (res.isMember("contents")) {
    const Json::Value& contents = res["contents"];
    if (contents.isString()) return contents.asString();
    if (contents.isObject() && contents.isMember("value") && contents["value"].isString()) {
      return contents["value"].asString();
    }
    if (contents.isArray() && !contents.empty()) {
      std::string all;
      for (const auto& item : contents) {
        if (item.isString()) {
          all += item.asString() + "\n";
        } else if (item.isObject() && item.isMember("value") && item["value"].isString()) {
          all += item["value"].asString() + "\n";
        }
      }
      return all;
    }
  }
  return "";
}

// Clean declaration type detail from hover text (e.g. "int *arr\n..." -> "int *arr")
static std::string clean_detail(const std::string& hover_text) {
  std::istringstream ss(hover_text);
  std::string first_line;
  while (std::getline(ss, first_line)) {
    // trim leading/trailing whitespace and markdown code block markers
    while (!first_line.empty() && (first_line.front() == ' ' || first_line.front() == '`')) {
      first_line.erase(first_line.begin());
    }
    while (!first_line.empty() && (first_line.back() == ' ' || first_line.back() == '`' || first_line.back() == '\r')) {
      first_line.pop_back();
    }
    if (!first_line.empty() && first_line.rfind("```", 0) != 0) {
      return first_line;
    }
  }
  return "";
}

} // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────────
// Public API
// ─────────────────────────────────────────────────────────────────────────────

std::string detect_lsif_file(const std::string& filepath) {
  std::vector<std::string> candidates;

  // 1. <filepath>.lsif (e.g. tests/bubble_sort.c.lsif)
  candidates.push_back(filepath + ".lsif");

  // 2. <stem>.lsif (e.g. tests/bubble_sort.lsif)
  auto dot = filepath.rfind('.');
  if (dot != std::string::npos) {
    candidates.push_back(filepath.substr(0, dot) + ".lsif");
  }

  // 3. <dir>/dump.lsif
  auto slash = filepath.rfind('/');
  if (slash != std::string::npos) {
    candidates.push_back(filepath.substr(0, slash + 1) + "dump.lsif");
  }

  // 4. ./dump.lsif in current directory
  candidates.push_back("dump.lsif");

  for (const auto& cand : candidates) {
    if (access(cand.c_str(), R_OK) == 0) {
      return cand;
    }
  }

  return "";
}

SymbolList lsif_analyze(const std::string& filepath, const std::string& lsif_path) {
  SymbolList result;

  std::ifstream infile(lsif_path);
  if (!infile.is_open()) {
    std::cerr << "[lsif] Error: Cannot open LSIF file: " << lsif_path << "\n";
    return result;
  }

  Json::Reader reader;
  std::string line;

  std::unordered_set<std::string> target_doc_ids;
  std::unordered_set<std::string> doc_range_ids;
  std::unordered_map<std::string, RangeData> ranges;
  std::vector<ScopeSpan> scopes;

  // Graph links
  std::unordered_map<std::string, std::string> next_edges;           // range_id -> resultSet_id
  std::unordered_map<std::string, std::string> hover_edges;          // (range/resultSet)_id -> hoverResult_id
  std::unordered_map<std::string, std::string> hover_texts;          // hoverResult_id -> hover string
  std::unordered_map<std::string, std::string> doc_to_symbols_id;    // doc_id -> documentSymbolResult_id
  std::unordered_map<std::string, Json::Value> doc_symbol_results;   // documentSymbolResult_id -> result payload

  while (std::getline(infile, line)) {
    if (line.empty() || line[0] == '/') continue;

    Json::Value entry;
    if (!reader.parse(line, entry) || !entry.isObject()) continue;

    const std::string id    = id_to_string(entry.get("id", Json::Value()));
    const std::string type  = entry.get("type", "").asString();
    const std::string label = entry.get("label", "").asString();

    if (type == "vertex") {
      if (label == "document") {
        std::string uri = entry.get("uri", "").asString();
        if (path_matches(uri, filepath)) {
          target_doc_ids.insert(id);
        }
      }
      else if (label == "range") {
        RangeData rd;
        if (entry.isMember("start")) {
          rd.start_line = entry["start"].get("line", 0).asInt();
          rd.start_col  = entry["start"].get("character", 0).asInt();
        }
        if (entry.isMember("end")) {
          rd.end_line = entry["end"].get("line", 0).asInt();
          rd.end_col  = entry["end"].get("character", 0).asInt();
        }

        if (entry.isMember("tag")) {
          const Json::Value& tag = entry["tag"];
          rd.tag_type = tag.get("type", "").asString();
          if (tag.isMember("text")) rd.name = tag["text"].asString();
          else if (tag.isMember("name")) rd.name = tag["name"].asString();

          if (tag.isMember("kind")) rd.kind = parse_symbol_kind(tag["kind"]);
          if (tag.isMember("detail")) rd.detail = tag["detail"].asString();

          if (is_scope_kind(rd.kind) && !rd.name.empty()) {
            scopes.push_back({rd.name, rd.start_line, rd.end_line});
          }
        }
        ranges[id] = std::move(rd);
      }
      else if (label == "hoverResult") {
        hover_texts[id] = extract_hover_text(entry);
      }
      else if (label == "documentSymbolResult") {
        if (entry.isMember("result")) {
          doc_symbol_results[id] = entry["result"];
        }
      }
    }
    else if (type == "edge") {
      if (label == "contains") {
        std::string outV = id_to_string(entry.get("outV", Json::Value()));
        if (target_doc_ids.count(outV)) {
          if (entry.isMember("inVs") && entry["inVs"].isArray()) {
            for (const auto& inV_elem : entry["inVs"]) {
              doc_range_ids.insert(id_to_string(inV_elem));
            }
          } else if (entry.isMember("inV")) {
            doc_range_ids.insert(id_to_string(entry["inV"]));
          }
        }
      }
      else if (label == "next") {
        std::string outV = id_to_string(entry.get("outV", Json::Value()));
        std::string inV  = id_to_string(entry.get("inV", Json::Value()));
        if (!outV.empty() && !inV.empty()) {
          next_edges[outV] = inV;
        }
      }
      else if (label == "textDocument/hover") {
        std::string outV = id_to_string(entry.get("outV", Json::Value()));
        std::string inV  = id_to_string(entry.get("inV", Json::Value()));
        if (!outV.empty() && !inV.empty()) {
          hover_edges[outV] = inV;
        }
      }
      else if (label == "textDocument/documentSymbol") {
        std::string outV = id_to_string(entry.get("outV", Json::Value()));
        std::string inV  = id_to_string(entry.get("inV", Json::Value()));
        if (!outV.empty() && !inV.empty()) {
          doc_to_symbols_id[outV] = inV;
        }
      }
    }
  }

  // ── Strategy A: Process documentSymbolResult if present for matching doc ──
  for (const auto& doc_id : target_doc_ids) {
    auto it = doc_to_symbols_id.find(doc_id);
    if (it != doc_to_symbols_id.end()) {
      const std::string& res_id = it->second;
      auto sym_it = doc_symbol_results.find(res_id);
      if (sym_it != doc_symbol_results.end()) {
        const Json::Value& payload = sym_it->second;
        if (payload.isArray()) {
          for (const auto& item : payload) {
            // Check if it's full DocumentSymbol or range reference
            if (item.isMember("name")) {
              collect_hierarchical_symbols(item, "<global>", result);
            } else if (item.isMember("id")) {
              // Range-based reference
              std::string rid = id_to_string(item["id"]);
              doc_range_ids.insert(rid);
            }
          }
        }
      }
    }
  }

  if (!result.empty()) {
    return result;
  }

  // ── Strategy B: Graph Range / ResultSet / Hover traversal ──────────────────
  // If target_doc_ids is empty, or doc_range_ids is empty, fallback to inspecting all ranges
  const bool filter_by_doc = !doc_range_ids.empty();

  // Helper to find scope for a given line
  auto find_scope = [&](int line) -> std::string {
    int best_span = INT_MAX;
    std::string best_scope = "<global>";
    for (const auto& sc : scopes) {
      if (line >= sc.start_line && line <= sc.end_line) {
        int span = sc.end_line - sc.start_line;
        if (span < best_span) {
          best_span = span;
          best_scope = sc.name;
        }
      }
    }
    return best_scope;
  };

  for (const auto& pair : ranges) {
    const std::string& rid = pair.first;
    const RangeData& rd    = pair.second;

    if (filter_by_doc && !doc_range_ids.count(rid)) continue;

    // Check if range has declaration/definition or symbol information
    if (!rd.name.empty() && is_variable_kind(rd.kind)) {
      LspSymbolInfo info;
      info.name       = rd.name;
      info.kind       = static_cast<LspSymbolKind>(rd.kind);
      info.scope_name = find_scope(rd.start_line);
      info.line       = rd.start_line;
      info.col        = rd.start_col;
      info.detail     = rd.detail;

      // If detail is empty, inspect hover
      if (info.detail.empty()) {
        std::string hover_id;
        auto hIt = hover_edges.find(rid);
        if (hIt != hover_edges.end()) {
          hover_id = hIt->second;
        } else {
          auto nIt = next_edges.find(rid);
          if (nIt != next_edges.end()) {
            auto hIt2 = hover_edges.find(nIt->second);
            if (hIt2 != hover_edges.end()) hover_id = hIt2->second;
          }
        }
        if (!hover_id.empty()) {
          auto tIt = hover_texts.find(hover_id);
          if (tIt != hover_texts.end()) {
            info.detail = clean_detail(tIt->second);
          }
        }
      }
      result.push_back(std::move(info));
    }
  }

  return result;
}
