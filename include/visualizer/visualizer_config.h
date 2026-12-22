#pragma once
#include <string>

struct VisualizerConfig {
  std::string  initial_file;         // source file path (empty = none pre-loaded)
  bool         verbose      = false; // enable diagnostic logs on stderr
  std::string  out_json_path;        // if set, auto-export trace JSON on run
  int          max_steps    = 1000;
  std::string  adapter_path;         // empty = auto-detect from file extension
  std::string  lsp_server_cmd;       // empty = auto-detect from file extension
  std::string  model_dir;            // render-plan model; empty = PlanModel::default_dir()
};
