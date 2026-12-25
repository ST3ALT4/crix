#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "report/report.h"
#include "runtime/trace_pipeline.h"
#include "server/engine.h"
#include "server/server.h"

namespace {

constexpr const char* CRIX_VERSION = "0.1.0";

void usage(const char* argv0, int exit_code = EXIT_FAILURE) {
  std::string p = crix::path_basename(argv0 ? argv0 : "crix");
  std::ostream& os = (exit_code == EXIT_SUCCESS) ? std::cout : std::cerr;
  os << "CRIX — Code Runtime & Input eXplorer (v" << CRIX_VERSION << ")\n\n"
     << "Usage:\n"
     << "  " << p << " [options] [answer]\n\n"
     << "  answer                A LeetCode answer (.c, .cpp, .py, .rs, .go) or a testcase .json.\n"
     << "                        Runs it and opens the step-by-step page in the browser.\n"
     << "                        Without one, the page opens empty: paste the code there.\n\n"
     << "Options:\n"
     << "  --input=<text>        Example input, as on LeetCode: \"nums = [2,7,11,15], target = 9\"\n"
     << "                        (default: the answer's \"// input: ...\" comment line)\n"
     << "  --function=<name>     Function to call (default: the one whose parameters match the input)\n"
     << "  --headless            Trace and print a summary, without the page\n"
     << "  --serve               Print the page's localhost address instead of opening it\n"
     << "  --stdio               For editors: JSON messages on stdin/stdout (docs/PROTOCOL.md);\n"
     << "                        with --serve, the editor drives the page\n"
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
     << "  " << p << "\n"
     << "  " << p << " examples/two_sum.c\n"
     << "  " << p << " examples/two_sum.c --input=\"nums = [3,2,4], target = 6\"\n"
     << "  " << p << " --headless examples/max_depth.py\n"
     << "  " << p << " --headless --out=trace.json examples/reverse_list.cpp\n";
  std::exit(exit_code);
}

bool parse_positive_int(const std::string& val, size_t& out) {
  int64_t parsed = 0;
  if (!crix::parse_strict_int64(val, parsed) || parsed <= 0 || parsed > 1000000) return false;
  out = static_cast<size_t>(parsed);
  return true;
}

struct CliOptions {
  TracePipelineConfig trace;
  std::string model_dir;  // "" = PlanModel::default_dir()
  HarnessSpec answer;     // read from `file`
  std::string file;
  std::string input;      // --input, replaces the file's
  std::string function;   // --function
  bool headless = false;
  bool serve = false;     // the web page, unless --headless or --stdio alone
  bool open = false;      // no --serve: open the page too
  bool stdio = false;     // --stdio: messages on stdin/stdout
  std::string format = "table";
  std::string trace_json; // --out: write the whole trace there
};

// Parses argv into `opts`. Returns -1 to continue, otherwise the exit code.
int parse_args(int argc, char** argv, CliOptions& opts) {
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
    } else if (arg == "--serve") {
      opts.serve = true;
    } else if (arg == "--stdio") {
      opts.stdio = true;
    } else if (arg == "--input" || arg.rfind("--input=", 0) == 0) {
      opts.input = take_value(i, arg, "--input");
    } else if (arg == "--function" || arg.rfind("--function=", 0) == 0) {
      opts.function = take_value(i, arg, "--function");
    } else if (arg == "--model" || arg.rfind("--model=", 0) == 0) {
      opts.model_dir = take_value(i, arg, "--model");
    } else if (arg == "--verbose" || arg == "-v") {
      opts.trace.verbose = true;
    } else if (arg == "--format" || arg.rfind("--format=", 0) == 0) {
      opts.format = take_value(i, arg, "--format");
      if (opts.format != "table" && opts.format != "json") {
        std::cerr << "Error: invalid --format '" << opts.format << "' (expected 'table' or 'json').\n";
        return EXIT_FAILURE;
      }
      if (opts.format == "json") opts.headless = true;
    } else if (arg == "--out" || arg.rfind("--out=", 0) == 0) {
      opts.trace_json = take_value(i, arg, "--out");
    } else if (arg == "--max-steps" || arg.rfind("--max-steps=", 0) == 0) {
      std::string raw = take_value(i, arg, "--max-steps");
      if (!parse_positive_int(raw, opts.trace.max_steps)) {
        std::cerr << "Error: invalid --max-steps value '" << raw << "' (expected positive integer).\n";
        return EXIT_FAILURE;
      }
    } else if (arg == "--adapter" || arg.rfind("--adapter=", 0) == 0) {
      opts.trace.adapter_path = take_value(i, arg, "--adapter");
    } else if (arg == "--lsp-server" || arg.rfind("--lsp-server=", 0) == 0) {
      opts.trace.lsp_server_cmd = take_value(i, arg, "--lsp-server");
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

  if (opts.stdio && !(opts.file.empty() && opts.input.empty() && opts.function.empty())) {
    std::cerr << "Error: with --stdio the answer, its input and its function come in a message, not as options.\n";
    return EXIT_FAILURE;
  }
  if (opts.stdio) return -1;
  if (!opts.trace_json.empty()) opts.headless = true;
  if (opts.file.empty() && (opts.headless || !opts.input.empty() || !opts.function.empty())) {
    std::cerr << "Error: no answer file. Run with --help for usage.\n";
    return EXIT_FAILURE;
  }
  if (opts.headless && opts.serve) {
    std::cerr << "Error: --headless, --format=json and --out do not go with --serve.\n";
    return EXIT_FAILURE;
  }
  opts.open = !opts.serve;
  opts.serve = !opts.headless;
  if (opts.file.empty()) return -1;   // the code comes from the page
  std::string err;
  if (!load_answer(opts.file, opts.answer, err)) {
    std::cerr << "Error: " << err << "\n";
    return EXIT_FAILURE;
  }
  if (!opts.input.empty()) opts.answer.inputs = parse_example_inputs(opts.input);
  if (!opts.function.empty()) opts.answer.function_name = opts.function;
  if (opts.answer.inputs.empty()) {
    if (!opts.input.empty()) {
      std::cerr << "Error: cannot read the input '" << opts.input << "'. Write it like this: nums = [2,7,11,15], target = 9\n";
      return EXIT_FAILURE;
    }
    std::cerr << "Error: " << opts.file << " has no example input. Add --input=\"nums = [2,7,11,15], target = 9\"\n"
              << "or a line \"// input: ...\" in the file.\n";
    return EXIT_FAILURE;
  }
  return -1;
}

void on_stop(int signal) {
  crix::kill_all_children();   // they write there
  crix::remove_all_temp_files();
  _exit(128 + signal);
}

// Trace the answer and print a summary (table or JSON), without the page.
int run_headless(const CliOptions& opts) {
  const crix::ScopedSignals stopping({SIGINT, SIGTERM, SIGHUP}, on_stop);
  PlanModel model;
  std::string err;
  if (!model.load(opts.model_dir, err)) {
    std::cerr << "Error: " << err << "\n";
    return EXIT_FAILURE;
  }
  TracePipelineConfig cfg = opts.trace;
  cfg.model = &model;

  const TracePipelineResult res = run_answer(opts.answer, cfg);
  if (!res.success()) {
    std::cerr << "Error: " << res.describe_failure() << "\n";
    return EXIT_FAILURE;
  }

  if (!opts.trace_json.empty()) {
    if (!export_trace_json(res.trace, opts.trace_json)) return EXIT_FAILURE;
    if (cfg.verbose) std::cerr << "[crix] Exported trace JSON to: " << opts.trace_json << "\n";
  }

  if (opts.format == "json") {
    report_summary_json(res.trace, res.plans, opts.file);
  } else {
    report_summary_table(res.trace, res.plans, opts.file);
  }
  if (std::fflush(stdout) != 0 || std::ferror(stdout)) {
    std::cerr << "Error: could not write the summary.\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

// The options a --stdio child needs to trace as this process would.
std::vector<std::string> engine_args(const CliOptions& opts) {
  const TracePipelineConfig& cfg = opts.trace;
  std::vector<std::string> args = {"--stdio", "--max-steps=" + std::to_string(cfg.max_steps)};
  if (!opts.model_dir.empty()) args.push_back("--model=" + opts.model_dir);
  if (!cfg.adapter_path.empty()) args.push_back("--adapter=" + cfg.adapter_path);
  if (!cfg.lsp_server_cmd.empty()) args.push_back("--lsp-server=" + cfg.lsp_server_cmd);
  if (cfg.verbose) args.push_back("--verbose");
  return args;
}

} // namespace

int main(int argc, char** argv) {
  // Started without stdin, stdout or stderr: pipes to the debugger must not get their numbers.
  for (int fd = 0; fd <= 2; ++fd)
    if (fcntl(fd, F_GETFD) < 0) open("/dev/null", O_RDWR);
  CliOptions opts;
  if (int rc = parse_args(argc, argv, opts); rc >= 0) return rc;

  if (opts.serve) {
    ServerConfig scfg;
    scfg.editor = opts.stdio;
    scfg.open = opts.open && !opts.stdio;
    scfg.engine_args = engine_args(opts);
    if (!opts.file.empty()) scfg.first_run = run_message(opts.answer);
    return run_server(scfg);
  }
  if (opts.stdio) return run_engine(opts.trace, opts.model_dir);
  return run_headless(opts);
}
