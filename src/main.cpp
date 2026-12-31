#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

#include "common/doctor.h"
#include "common/sandbox.h"
#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "runtime/trace_pipeline.h"
#include "server/engine.h"
#include "server/server.h"

namespace {

void usage(const char* argv0, int exit_code = EXIT_FAILURE) {
  std::string p = crix::path_basename(argv0 ? argv0 : "crix");
  std::ostream& os = (exit_code == EXIT_SUCCESS) ? std::cout : std::cerr;
  os << "CRIX — Code Runtime & Input eXplorer (v" << CRIX_VERSION << ")\n\n"
     << "Usage:\n"
     << "  " << p << " [options] [answer]\n\n"
     << "  answer                A LeetCode answer (.c, .cpp, .py, .rs, .go), a program that reads\n"
     << "                        stdin (CSES, Codeforces, Project Euler), or a testcase .json.\n"
     << "                        Runs it and opens the step-by-step page in the browser.\n"
     << "                        Without one, the page opens empty: paste the code there.\n\n"
     << "Options:\n"
     << "  --input=<text>        Example input, as on LeetCode: \"nums = [2,7,11,15], target = 9\"\n"
     << "                        (default: the answer's \"// input: ...\" comment line)\n"
     << "  --stdin=<file>        What a program reads (default: its \"// stdin:\" comment, or the .in file\n"
     << "                        beside it)\n"
     << "  --check               Look for an input on which the answer crashes or does not end, and show that\n"
     << "  --reference=<file>    The same, and compare with a slow answer that is surely right\n"
     << "  --generator=<file>    For --check: a program that reads \"seed size\" and prints an input\n"
     << "  --any-order           For --reference: the output may come in any order\n"
     << "  --doctor              Show which tools are installed, and how to get the others\n"
     << "  --function=<name>     Function to call (default: the one whose parameters match the input)\n"
     << "  --serve               Print the page's localhost address instead of opening it\n"
     << "  --stdio               For editors: JSON messages on stdin/stdout (docs/PROTOCOL.md);\n"
     << "                        with --serve, the editor drives the page\n"
     << "  --max-steps=<N>       Maximum DAP steps to record (default: 1000)\n"
     << "  --adapter=<path>      Override DAP adapter binary (default: auto)\n"
     << "  --lsp-server=<cmd>    Override LSP server command (default: auto)\n"
     << "  --model=<dir>         Render-plan model directory (default: $CRIX_MODEL_DIR,\n"
     << "                        <exe>/../models/plan). Runs are refused without one.\n"
     << "  --allow-read=<path>   Show the sandbox another file or folder, read-only; may be repeated\n"
     << "  --no-sandbox          Run answers with access to all your files and the network.\n"
     << "                        Only for code you trust.\n"
     << "  -v, --verbose         Show LSP/DAP/model diagnostic logs on stderr\n"
     << "  -V, --version         Print version and exit\n"
     << "  -h, --help            Show this help message and exit\n\n"
     << "Examples:\n"
     << "  " << p << "\n"
     << "  " << p << " examples/two_sum.c\n"
     << "  " << p << " examples/two_sum.c --input=\"nums = [3,2,4], target = 6\"\n";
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
  std::string stdin_file, reference, generator;
  bool check = false, any_order = false;
  bool serve = false;     // the web page, unless --stdio alone
  bool open = false;      // no --serve: open the page too
  bool stdio = false;     // --stdio: messages on stdin/stdout
  bool sandbox = true;    // no --no-sandbox
  std::vector<std::string> reads;   // --allow-read: what the sandbox shows besides the tools
};

// Parses argv into `opts`. Returns -1 to continue, otherwise the exit code.
int parse_args(int argc, char** argv, CliOptions& opts) {
  int i = 1;
  std::string arg, raw;
  // Whether `arg` is this option; its value, "--name=value" or "--name value", goes into `out`.
  auto value_of = [&](const std::string& name, std::string& out) {
    if (arg.rfind(name + "=", 0) == 0) {
      out = arg.substr(name.size() + 1);
      return true;
    }
    if (arg != name) return false;
    if (i + 1 == argc) {
      std::cerr << "Error: option '" << name << "' requires a value.\n";
      usage(argv[0]);
    }
    out = argv[++i];
    return true;
  };

  for (; i < argc; ++i) {
    arg = argv[i];

    if (arg == "--help" || arg == "-h") {
      usage(argv[0], EXIT_SUCCESS);
    } else if (arg == "--version" || arg == "-V") {
      std::cout << "crix " << CRIX_VERSION << "\n";
      return EXIT_SUCCESS;
    } else if (arg == "--serve") {
      opts.serve = true;
    } else if (arg == "--stdio") {
      opts.stdio = true;
    } else if (value_of("--input", opts.input) || value_of("--function", opts.function) || value_of("--stdin", opts.stdin_file) ||
               value_of("--model", opts.model_dir) || value_of("--adapter", opts.trace.adapter_path) ||
               value_of("--lsp-server", opts.trace.lsp_server_cmd)) {
      continue;
    } else if (arg == "--check") {
      opts.check = true;
    } else if (value_of("--reference", opts.reference) || value_of("--generator", opts.generator)) {
      opts.check = true;
    } else if (arg == "--any-order") {
      opts.any_order = true;
    } else if (arg == "--doctor" || arg.rfind("--doctor=", 0) == 0) {
      const std::vector<crix::Part> parts = {{"Model", PlanModel::default_dir() + "/plan.json"}, {"Page", page_path()}};
      return crix::print_doctor(std::cout, parts, arg == "--doctor" ? "" : arg.substr(9)) ? EXIT_SUCCESS : EXIT_FAILURE;
    } else if (arg == "--no-sandbox") {
      opts.sandbox = false;
    } else if (value_of("--allow-read", raw)) {
      if (access(raw.c_str(), R_OK) != 0) {
        std::cerr << "Error: --allow-read: cannot read '" << raw << "'.\n";
        return EXIT_FAILURE;
      }
      opts.reads.push_back(raw);
    } else if (arg == "--verbose" || arg == "-v") {
      opts.trace.verbose = true;
    } else if (value_of("--max-steps", raw)) {
      if (!parse_positive_int(raw, opts.trace.max_steps)) {
        std::cerr << "Error: invalid --max-steps value '" << raw << "' (expected positive integer).\n";
        return EXIT_FAILURE;
      }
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

  if (opts.stdio && !(opts.file.empty() && opts.input.empty() && opts.function.empty() && opts.stdin_file.empty() && !opts.check)) {
    std::cerr << "Error: with --stdio the answer, its input and its function come in a message, not as options.\n";
    return EXIT_FAILURE;
  }
  if (opts.stdio) return -1;
  if (opts.file.empty() && (!opts.input.empty() || !opts.function.empty() || !opts.stdin_file.empty() || opts.check)) {
    std::cerr << "Error: no answer file. Run with --help for usage.\n";
    return EXIT_FAILURE;
  }
  opts.open = !opts.serve;
  opts.serve = true;
  if (opts.file.empty()) return -1;   // the code comes from the page
  std::string err;
  if (!load_answer(opts.file, opts.answer, err)) {
    std::cerr << "Error: " << err << "\n";
    return EXIT_FAILURE;
  }
  if (!opts.input.empty()) {
    opts.answer.inputs.clear();
    choose_example(opts.answer, opts.input);
  }
  if (!opts.stdin_file.empty()) {
    if (!crix::read_text_file(opts.stdin_file, opts.answer.stdin_text)) {
      std::cerr << "Error: could not open " << opts.stdin_file << "\n";
      return EXIT_FAILURE;
    }
    opts.answer.program = true;
  }
  if (!opts.function.empty()) opts.answer.function_name = opts.function;
  if (opts.answer.inputs.empty() && !opts.answer.program) {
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

// The first message of the page's server. False if a file of --check cannot be read.
bool first_message(const CliOptions& opts, Json::Value& m) {
  m = run_message(opts.answer);
  if (!opts.check) return true;
  m["type"] = "check";
  if (opts.any_order) m["any_order"] = true;
  const std::pair<const char*, std::string> helpers[] = {{"reference", opts.reference}, {"generator", opts.generator}};
  for (const auto& [key, path] : helpers) {
    if (path.empty()) continue;
    std::string code;
    crix::SourceLanguage language;
    if (!harness_language_from_path(path, language) || !crix::read_text_file(path, code)) {
      std::cerr << "Error: could not read " << path << " as a .c, .cpp, .py, .rs or .go file\n";
      return false;
    }
    m[key]["language"] = std::string(harness_extension(language)).substr(1);
    m[key]["code"] = code;
  }
  return true;
}

// The options another crix needs to trace as this process would.
std::vector<std::string> trace_args(const CliOptions& opts) {
  const TracePipelineConfig& cfg = opts.trace;
  std::vector<std::string> args = {"--max-steps=" + std::to_string(cfg.max_steps)};
  if (!opts.model_dir.empty()) args.push_back("--model=" + opts.model_dir);
  if (!cfg.adapter_path.empty()) args.push_back("--adapter=" + cfg.adapter_path);
  if (!cfg.lsp_server_cmd.empty()) args.push_back("--lsp-server=" + cfg.lsp_server_cmd);
  if (cfg.verbose) args.push_back("--verbose");
  return args;
}

// The --stdio child of the server makes its own sandbox.
std::vector<std::string> engine_args(const CliOptions& opts) {
  std::vector<std::string> args = trace_args(opts);
  args.push_back("--stdio");
  if (!opts.sandbox) args.push_back("--no-sandbox");
  for (const std::string& path : opts.reads) args.push_back("--allow-read=" + path);
  return args;
}

// The engine, in a crix inside the sandbox.
int run_boxed(const CliOptions& opts) {
  crix::SandboxConfig box;
  const std::string model = opts.model_dir.empty() ? PlanModel::default_dir() : opts.model_dir;
  box.args = trace_args(opts);
  box.args.push_back("--stdio");
  if (opts.model_dir.empty()) box.args.push_back("--model=" + model);   // inside, $CRIX_MODEL_DIR is not set
  box.reads = opts.reads;
  box.reads.push_back(model);
  if (!opts.trace.adapter_path.empty()) box.tools.push_back(opts.trace.adapter_path);
  if (const std::string& lsp = opts.trace.lsp_server_cmd; !lsp.empty()) box.tools.push_back(lsp.substr(0, lsp.find(' ')));
  return crix::run_in_sandbox(box);
}

} // namespace

int main(int argc, char** argv) {
  // Started without stdin, stdout or stderr: pipes to the debugger must not get their numbers.
  for (int fd = 0; fd <= 2; ++fd)
    if (fcntl(fd, F_GETFD) < 0) open("/dev/null", O_RDWR);
  crix::extend_path();
  CliOptions opts;
  if (int rc = parse_args(argc, argv, opts); rc >= 0) return rc;

  if (opts.sandbox) {
    if (const std::string problem = crix::sandbox_problem(); !problem.empty()) {
      std::cerr << "Error: " << problem << "\n";
      return EXIT_FAILURE;
    }
  }
  if (opts.serve) {
    ServerConfig scfg;
    scfg.editor = opts.stdio;
    scfg.open = opts.open && !opts.stdio;
    scfg.engine_args = engine_args(opts);
    if (!opts.file.empty() && !first_message(opts, scfg.first_run)) return EXIT_FAILURE;
    return run_server(scfg);
  }
  return opts.sandbox ? run_boxed(opts) : run_engine(opts.trace, opts.model_dir);
}
