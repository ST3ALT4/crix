#pragma once
#include "runtime/harness_generator.h"

#include <string>

struct VisualizerConfig {
  HarnessSpec  answer;               // the answer to open (no code = it comes in a message)
  bool         verbose      = false; // enable diagnostic logs on stderr
  std::string  out_json_path;        // if set, auto-export trace JSON on run
  int          max_steps    = 1000;
  std::string  adapter_path;         // empty = auto-detect from the language
  std::string  lsp_server_cmd;       // empty = auto-detect from the language
  std::string  model_dir;            // render-plan model; empty = PlanModel::default_dir()
};
