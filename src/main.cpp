#include <cstdlib>
#include <filesystem>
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

namespace {

constexpr const char* CRIX_VERSION = "0.1.0";

std::string prog_name(const char* argv0) {
  std::string s = argv0 ? argv0 : "crix";
  size_t pos = s.find_last_of("/\\");
  return (pos == std::string::npos) ? s : s.substr(pos + 1);
}

void usage(const char* argv0, int exit_code = EXIT_FAILURE) {
  std::string p = prog_name(argv0);
  std::ostream& os = (exit_code == EXIT_SUCCESS) ? std::cout : std::cerr;
  os << "CRIX — Code Runtime & Input eXplorer (v" << CRIX_VERSION << ")\n\n"
     << "Usage:\n"
     << "  " << p << " [options] [file] [-- args...]\n\n"
     << "Modes:\n"
     << "  Explorer              Visualize a source file end-to-end (default GUI)\n"
     << "  --arena               Launch GUI in LeetCode-style Arena mode\n"
     << "  --headless            Run trace & print summary without opening GUI\n"
     << "  --json                Shorthand for --headless --format=json\n\n"
     << "Options:\n"
     << "  --format=<table|json> Headless summary format (default: table)\n"
     << "  --out=<path.json>     Export full step-by-step trace JSON\n"
     << "  --max-steps=<N>       Maximum DAP steps to record (default: 1000)\n"
     << "  --adapter=<path>      Override DAP adapter binary (default: auto)\n"
     << "  --lsp-server=<cmd>    Override LSP server command (default: auto)\n"
     << "  -v, --verbose         Show LSP/DAP/model diagnostic logs on stderr\n"
     << "  -V, --version         Print version and exit\n"
     << "  -h, --help            Show this help message and exit\n\n"
     << "Examples:\n"
     << "  " << p << " tests/binary_tree.c\n"
     << "  " << p << " --arena tests/lc_two_sum.c\n"
     << "  " << p << " --headless tests/binary_tree.c\n"
     << "  " << p << " --json tests/binary_tree.cpp\n"
     << "  " << p << " --headless --out=trace.json tests/bubble_sort.c\n";
  std::exit(exit_code);
}

bool parse_positive_int(const std::string& val, int& out) {
  if (val.empty()) return false;
  try {
    size_t pos = 0;
    long parsed = std::stol(val, &pos);
    if (pos != val.size() || parsed <= 0 || parsed > 1000000) return false;
    out = static_cast<int>(parsed);
    return true;
  } catch (...) {
    return false;
  }
}

} // namespace

int main(int argc, char** argv) {
  VisualizerConfig cfg;
  std::vector<std::string> extra;
  bool headless = false;
  std::string format = "table";

  auto take_value = [&](int& i, const std::string& arg, const std::string& prefix) -> std::string {
    if (arg.size() > prefix.size() && arg[prefix.size()] == '=') {
      return arg.substr(prefix.size() + 1);
    }
    if (i + 1 < argc) {
      return argv[++i];
    }
    std::cerr << "Error: option '" << prefix << "' requires a value.\n";
    usage(argv[0]);
    return "";
  };

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];

    if (arg == "--help" || arg == "-h") {
      usage(argv[0], EXIT_SUCCESS);
    } else if (arg == "--version" || arg == "-V") {
      std::cout << "crix " << CRIX_VERSION << "\n";
      return EXIT_SUCCESS;
    } else if (arg == "--arena") {
      cfg.arena_mode = true;
    } else if (arg == "--headless") {
      headless = true;
    } else if (arg == "--json") {
      headless = true;
      format = "json";
    } else if (arg == "--verbose" || arg == "-v") {
      cfg.verbose = true;
    } else if (arg == "--format" || arg.rfind("--format=", 0) == 0) {
      format = take_value(i, arg, "--format");
      if (format != "table" && format != "json") {
        std::cerr << "Error: invalid --format '" << format << "' (expected 'table' or 'json').\n";
        return EXIT_FAILURE;
      }
      if (format == "json") headless = true;
    } else if (arg == "--out" || arg.rfind("--out=", 0) == 0) {
      cfg.out_json_path = take_value(i, arg, "--out");
    } else if (arg == "--max-steps" || arg.rfind("--max-steps=", 0) == 0) {
      std::string raw = take_value(i, arg, "--max-steps");
      if (!parse_positive_int(raw, cfg.max_steps)) {
        std::cerr << "Error: invalid --max-steps value '" << raw << "' (expected positive integer).\n";
        return EXIT_FAILURE;
      }
    } else if (arg == "--adapter" || arg.rfind("--adapter=", 0) == 0) {
      cfg.adapter_path = take_value(i, arg, "--adapter");
    } else if (arg == "--lsp-server" || arg.rfind("--lsp-server=", 0) == 0) {
      cfg.lsp_server_cmd = take_value(i, arg, "--lsp-server");
    } else if (arg == "--") {
      for (int j = i + 1; j < argc; ++j) extra.push_back(argv[j]);
      break;
    } else if (!arg.empty() && arg[0] != '-') {
      if (!cfg.initial_file.empty()) {
        std::cerr << "Error: unexpected extra argument '" << arg << "' (use '--' before program args).\n";
        return EXIT_FAILURE;
      }
      cfg.initial_file = arg;
    } else {
      std::cerr << "Error: unknown option '" << arg << "'. Run with --help for usage.\n";
      return EXIT_FAILURE;
    }
  }

  if (headless && cfg.initial_file.empty()) {
    std::cerr << "Error: --headless/--json requires an input source file.\n";
    return EXIT_FAILURE;
  }

  if (!cfg.initial_file.empty() && !std::filesystem::exists(cfg.initial_file)) {
    std::cerr << "Error: input file not found: " << cfg.initial_file << "\n";
    return EXIT_FAILURE;
  }

  // ── LSP analysis (non-fatal) ───────────────────────────────────────────────
  if (!cfg.initial_file.empty()) {
    LspConfig lsp_cfg;
    lsp_cfg.server_cmd = cfg.lsp_server_cmd.empty()
                         ? detect_lsp_server(cfg.initial_file)
                         : cfg.lsp_server_cmd;
    if (cfg.verbose) {
      std::cerr << "[lsp] using server: " << lsp_cfg.server_cmd << "\n";
    }
    cfg.lsp_symbols = lsp_analyze(cfg.initial_file, lsp_cfg);
    if (cfg.verbose) {
      if (cfg.lsp_symbols.empty()) {
        std::cerr << "[lsp] no symbols — continuing without LSP annotations\n";
      } else {
        std::cerr << "[lsp] " << cfg.lsp_symbols.size() << " symbol(s) extracted\n";
      }
    }
  }

  // ── Headless execution mode ────────────────────────────────────────────────
  if (headless) {
    CompiledTarget target = prepare_target(cfg.initial_file);
    if (!target.success) {
      std::cerr << "Error: compilation failed:\n" << target.error_message << "\n";
      return EXIT_FAILURE;
    }

    RuntimeConfig rcfg;
    rcfg.max_steps    = static_cast<size_t>(cfg.max_steps);
    rcfg.adapter_path = cfg.adapter_path.empty()
                        ? detect_dap_adapter(cfg.initial_file)
                        : cfg.adapter_path;

    RuntimeResult res = runtime_analyze_dap(
        target.binary_path, cfg.initial_file, extra, rcfg);
    target.cleanup();

    if (!res.success) {
      std::cerr << "Error: DAP analysis failed: " << res.error_message << "\n";
      return EXIT_FAILURE;
    }

    if (!cfg.lsp_symbols.empty()) {
      annotate_trace(res.trace, cfg.lsp_symbols);
    }

    TopologyInferrer::init("model/infer.py", cfg.verbose);

    if (!cfg.out_json_path.empty()) {
      if (export_trace_json(res.trace, cfg.out_json_path) && cfg.verbose) {
        std::cerr << "[crix] Exported trace JSON to: " << cfg.out_json_path << "\n";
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
