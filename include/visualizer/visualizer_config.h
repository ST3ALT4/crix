#pragma once
#include "trace_model.h"
#include "static/lsp_analyzer.h"
#include <string>

struct VisualizerConfig {
  std::string  initial_file;         // source file path (empty = none pre-loaded)
  bool         arena_mode   = false; // start in Arena tab
  bool         verbose      = false; // enable diagnostic logs on stderr
  std::string  out_json_path;        // if set, auto-export trace JSON on run
  SymbolList   lsp_symbols;          // pre-computed LSP symbols (may be empty)
  int          max_steps    = 1000;
  std::string  adapter_path;         // empty = auto-detect from file extension
  std::string  lsp_server_cmd;       // empty = auto-detect from file extension
};
