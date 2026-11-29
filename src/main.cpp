#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "compiler_helper.h"
#include "static/lsp_analyzer.h"
#include "report/report.h"
#include "runtime/runtime_analyze.h"
#include "runtime/topology_inferrer.h"
#include "visualizer/visualizer_app.h"
#include "visualizer/visualizer_config.h"

static void usage(const std::string& prog, int exit_code = EXIT_FAILURE) {
  std::cout
      << "Usage: " << prog
      << " [--arena] [--headless] [--json] [--format=<table|json>]\n"
      << "       [--out=<path.json>] [--max-steps=<N>] [--adapter=<path>]\n"
      << "       [--lsp-server=<cmd>] [file] [-- args...]\n\n"
      << "Modes:\n"
      << "  Explorer   Visualize a full source file end-to-end (default)\n"
      << "  Arena      LeetCode-style: paste function + test inputs\n\n"
      << "Options:\n"
      << "  --arena              Start in Arena sub-mode\n"
      << "  --headless           Run trace and export without launching GUI window\n"
      << "  --json               Headless JSON summary output to stdout\n"
      << "  --format=<table|json> Output summary format in headless mode (default: table)\n"
      << "  --out=<path.json>    Export trace JSON (Explorer, Arena, or Headless)\n"
      << "  --max-steps=<N>      Max DAP steps to record (default: 1000)\n"
      << "  --adapter=<path>     DAP adapter path (default: lldb-dap)\n"
      << "  --lsp-server=<cmd>   Language server override (auto-detected if omitted)\n\n"
      << "Examples:\n"
      << "  " << prog << " tests/binary_tree.c\n"
      << "  " << prog << " --headless --out=bt_trace.json tests/binary_tree.c\n"
      << "  " << prog << " --json tests/binary_tree.cpp\n"
      << "  " << prog << " --arena\n"
      << "  " << prog << " --arena tests/lc_two_sum.c\n";
  std::exit(exit_code);
}

int main(int argc, char** argv) {
  VisualizerConfig cfg;
  std::vector<std::string> extra;
  bool headless = false;
  std::string format = "table";

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];

    if      (arg == "--help" || arg == "-h")         { usage(argv[0], EXIT_SUCCESS); }
    else if (arg == "--arena")                       { cfg.arena_mode    = true;                     }
    else if (arg == "--headless")                    { headless          = true;                     }
    else if (arg == "--json")                        { headless = true; format = "json";             }
    else if (arg.rfind("--format=",     0) == 0)     { format = arg.substr(9); if (format == "json") headless = true; }
    else if (arg.rfind("--out=",        0) == 0)     { cfg.out_json_path = arg.substr(6);             }
    else if (arg.rfind("--max-steps=",  0) == 0)     { cfg.max_steps     = std::stoi(arg.substr(12)); }
    else if (arg.rfind("--adapter=",    0) == 0)     { cfg.adapter_path  = arg.substr(10);            }
    else if (arg.rfind("--lsp-server=", 0) == 0)     { cfg.lsp_server_cmd = arg.substr(13);           }
    else if (arg == "--") {
      for (int j = i + 1; j < argc; ++j) extra.push_back(argv[j]);
      break;
    }
    else if (arg[0] != '-') { cfg.initial_file = arg; }
    else { std::cerr << "Unknown option: " << arg << "\n"; usage(argv[0]); }
  }

  // ── LSP analysis (always attempted, non-fatal) ─────────────────────────────
  if (!cfg.initial_file.empty()) {
    LspConfig lsp_cfg;
    lsp_cfg.server_cmd = cfg.lsp_server_cmd.empty()
                         ? detect_lsp_server(cfg.initial_file)
                         : cfg.lsp_server_cmd;
    std::cerr << "[lsp] using server: " << lsp_cfg.server_cmd << "\n";
    cfg.lsp_symbols = lsp_analyze(cfg.initial_file, lsp_cfg);
    if (cfg.lsp_symbols.empty()) {
      std::cerr << "[lsp] no symbols — continuing without LSP annotations\n";
    } else {
      std::cerr << "[lsp] " << cfg.lsp_symbols.size() << " symbol(s) extracted\n";
    }
  }

  // ── Headless execution mode for debugging & automated checks ───────────────
  if (headless) {
    if (cfg.initial_file.empty()) {
      std::cerr << "Error: --headless requires an input file\n";
      return EXIT_FAILURE;
    }

    CompiledTarget target = prepare_target(cfg.initial_file);
    if (!target.success) {
      std::cerr << "Target compilation error: " << target.error_message << "\n";
      return EXIT_FAILURE;
    }

    RuntimeConfig rcfg;
    rcfg.max_steps    = static_cast<size_t>(cfg.max_steps);
    rcfg.adapter_path = cfg.adapter_path;

    RuntimeResult res = runtime_analyze_dap(
        target.binary_path, cfg.initial_file, extra, rcfg);

    if (!res.success) {
      std::cerr << "Runtime DAP analysis error: " << res.error_message << "\n";
      return EXIT_FAILURE;
    }

    if (!cfg.lsp_symbols.empty()) {
      annotate_trace(res.trace, cfg.lsp_symbols);
    }

    TopologyInferrer::init("model/infer.py");

    if (!cfg.out_json_path.empty()) {
      if (export_trace_json(res.trace, cfg.out_json_path)) {
        std::cerr << "Exported trace JSON to: " << cfg.out_json_path << "\n";
      }
    }

    if (format == "json") {
      report_summary_json(res.trace, cfg.initial_file);
    } else {
      report_summary_table(res.trace, cfg.initial_file);
    }

    TopologyInferrer::shutdown();
    return EXIT_SUCCESS;
  }

  // ── Launch visualizer (GUI) ────────────────────────────────────────────────
  run_visualizer(cfg);
  return EXIT_SUCCESS;
}
