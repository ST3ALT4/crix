#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "common/value_utils.h"
#include "report/report.h"
#include "runtime/trace_pipeline.h"
#include "visualizer/visualizer_app.h"
#include "visualizer/visualizer_config.h"

namespace {

constexpr const char* CRIX_VERSION = "0.1.0";

void usage(const char* argv0, int exit_code = EXIT_FAILURE) {
  std::string p = crix::path_basename(argv0 ? argv0 : "crix");
  std::ostream& os = (exit_code == EXIT_SUCCESS) ? std::cout : std::cerr;
  os << "CRIX — Code Runtime & Input eXplorer (v" << CRIX_VERSION << ")\n\n"
     << "Usage:\n"
     << "  " << p << " [options] [answer]\n\n"
     << "  answer                A LeetCode answer (.c, .cpp, .py, .rs, .go) or a testcase .json.\n"
     << "                        Opens in the window; runs at once if it has an input.\n\n"
     << "Options:\n"
     << "  --input=<text>        Example input, as on LeetCode: \"nums = [2,7,11,15], target = 9\"\n"
     << "                        (default: the answer's \"// input: ...\" comment line)\n"
     << "  --function=<name>     Function to call (default: the one whose parameters match the input)\n"
     << "  --headless            Trace and print a summary without opening the window\n"
     << "  --format=<table|json> Headless summary format (default: table)\n"
     << "  --out=<path.json>     Export full step-by-step trace JSON\n"
     << "  --max-steps=<N>       Maximum DAP steps to record (default: 1000)\n"
     << "  --adapter=<path>      Override DAP adapter binary (default: auto)\n"
     << "  --lsp-server=<cmd>    Override LSP server command (default: auto)\n"
     << "  --model=<dir>         Render-plan model directory (default: $CRIX_MODEL_DIR,\n"
     << "                        <exe>/../models/plan, ./models/plan). Runs are refused without one.\n"
     << "  -v, --verbose         Show LSP/DAP/model diagnostic logs on stderr\n"
     << "  -V, --version         Print version and exit\n"
     << "  -h, --help            Show this help message and exit\n\n"
     << "Examples:\n"
     << "  " << p << " examples/two_sum.c\n"
     << "  " << p << " examples/two_sum.c --input=\"nums = [3,2,4], target = 6\"\n"
     << "  " << p << " --headless examples/max_depth.py\n"
     << "  " << p << " --headless --out=trace.json examples/reverse_list.cpp\n";
  std::exit(exit_code);
}

bool parse_positive_int(const std::string& val, int& out) {
  int64_t parsed = 0;
  if (!crix::parse_strict_int64(val, parsed) || parsed <= 0 || parsed > 1000000) return false;
  out = static_cast<int>(parsed);
  return true;
}

struct CliOptions {
  VisualizerConfig cfg;
  std::string file;       // the answer
  std::string input;      // --input, replaces the file's
  std::string function;   // --function
  bool headless = false;
  std::string format = "table";
};

// Parses argv into `opts`. Returns -1 to continue, otherwise the exit code.
int parse_args(int argc, char** argv, CliOptions& opts) {
  VisualizerConfig& cfg = opts.cfg;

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
    } else if (arg == "--headless") {
      opts.headless = true;
    } else if (arg == "--input" || arg.rfind("--input=", 0) == 0) {
      opts.input = take_value(i, arg, "--input");
    } else if (arg == "--function" || arg.rfind("--function=", 0) == 0) {
      opts.function = take_value(i, arg, "--function");
    } else if (arg == "--model" || arg.rfind("--model=", 0) == 0) {
      cfg.model_dir = take_value(i, arg, "--model");
    } else if (arg == "--verbose" || arg == "-v") {
      cfg.verbose = true;
    } else if (arg == "--format" || arg.rfind("--format=", 0) == 0) {
      opts.format = take_value(i, arg, "--format");
      if (opts.format != "table" && opts.format != "json") {
        std::cerr << "Error: invalid --format '" << opts.format << "' (expected 'table' or 'json').\n";
        return EXIT_FAILURE;
      }
      if (opts.format == "json") opts.headless = true;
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
    } else if (!arg.empty() && arg[0] != '-') {
      if (!opts.file.empty()) {
        std::cerr << "Error: unexpected extra argument '" << arg << "'.\n";
        return EXIT_FAILURE;
      }
      opts.file = arg;
    } else {
      std::cerr << "Error: unknown option '" << arg << "'. Run with --help for usage.\n";
      return EXIT_FAILURE;
    }
  }

  if (opts.file.empty()) {
    if (!opts.headless && opts.input.empty() && opts.function.empty()) return -1;
    std::cerr << "Error: --headless, --input and --function need an answer file.\n";
    return EXIT_FAILURE;
  }
  std::string err;
  if (!load_answer(opts.file, cfg.answer, err)) {
    std::cerr << "Error: " << err << "\n";
    return EXIT_FAILURE;
  }
  if (!opts.input.empty()) cfg.answer.inputs = parse_example_inputs(opts.input);
  if (!opts.function.empty()) cfg.answer.function_name = opts.function;
  if (opts.headless && cfg.answer.inputs.empty()) {
    std::cerr << "Error: " << opts.file << " has no example input. Add --input=\"nums = [2,7,11,15], target = 9\"\n"
              << "or a line \"// input: ...\" in the file.\n";
    return EXIT_FAILURE;
  }
  return -1;
}

// Trace the answer and print a summary (table or JSON) without opening the GUI.
int run_headless(const CliOptions& opts) {
  const VisualizerConfig& cfg = opts.cfg;

  TracePipelineConfig pcfg;
  pcfg.adapter_path   = cfg.adapter_path;
  pcfg.lsp_server_cmd = cfg.lsp_server_cmd;
  pcfg.max_steps      = static_cast<size_t>(cfg.max_steps);
  pcfg.verbose        = cfg.verbose;

  PlanModel model;
  std::string err;
  if (!model.load(cfg.model_dir.empty() ? PlanModel::default_dir() : cfg.model_dir, err)) {
    std::cerr << "Error: " << err << "\n";
    return EXIT_FAILURE;
  }
  pcfg.model = &model;

  const TracePipelineResult res = run_answer(cfg.answer, pcfg);
  if (!res.source_path.empty()) std::remove(res.source_path.c_str());
  if (!res.success()) {
    std::cerr << "Error: " << res.describe_failure() << "\n";
    return EXIT_FAILURE;
  }

  if (!cfg.out_json_path.empty()) {
    if (export_trace_json(res.trace, cfg.out_json_path) && cfg.verbose) {
      std::cerr << "[crix] Exported trace JSON to: " << cfg.out_json_path << "\n";
    }
  }

  if (opts.format == "json") {
    report_summary_json(res.trace, res.plans, opts.file);
  } else {
    report_summary_table(res.trace, res.plans, opts.file);
  }

  return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char** argv) {
  CliOptions opts;
  if (int rc = parse_args(argc, argv, opts); rc >= 0) return rc;

  if (opts.headless) return run_headless(opts);

  run_visualizer(opts.cfg);
  return EXIT_SUCCESS;
}
