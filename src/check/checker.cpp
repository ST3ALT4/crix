#include "check/checker.h"

#include "check/input_maker.h"
#include "common/compiler_helper.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/value_utils.h"
#include "runtime/harness_emit.h"

#include <json/json.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <regex>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>

namespace crix::check {

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr milliseconds ANSWER_LIMIT{2000}, REFERENCE_LIMIT{4000};
constexpr size_t MAX_OUTPUT = 200000, MAX_REASON = 300;

std::vector<std::string> words(const std::string &s) {
  std::istringstream in(s);
  std::vector<std::string> out;
  for (std::string w; in >> w;) out.push_back(w);
  return out;
}

bool same_number(double a, double b) { return a == b || std::fabs(a - b) <= 1e-6 * std::max({1.0, std::fabs(a), std::fabs(b)}); }

bool same_word(const std::string &a, const std::string &b) {
  if (a == b) return true;
  if (a.find('.') == std::string::npos && b.find('.') == std::string::npos) return false;
  char *ea = nullptr, *eb = nullptr;
  const double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
  return ea != a.c_str() && !*ea && eb != b.c_str() && !*eb && same_number(x, y);
}

bool parse_json(const std::string &s, Json::Value &out) {
  Json::CharReaderBuilder b;
  b["failIfExtra"] = true;
  std::istringstream in(s);
  std::string errors;
  try {
    return Json::parseFromStream(b, in, &out, &errors);
  } catch (const Json::Exception &) {
    return false;
  }
}

bool same_json(const Json::Value &a, const Json::Value &b) {
  const auto none = [](const Json::Value &v) { return v.isNull() || (v.isArray() && v.empty()); };   // no list: null or []
  if (none(a) && none(b)) return true;
  if (a.isBool() || b.isBool()) return a == b;
  if (a.isIntegral() && b.isIntegral()) return a.asString() == b.asString();   // more digits than a double has
  if (a.isNumeric() && b.isNumeric()) return same_number(a.asDouble(), b.asDouble());
  if (!a.isArray() || !b.isArray()) return a == b;
  if (a.size() != b.size()) return false;
  for (Json::ArrayIndex i = 0; i < a.size(); ++i)
    if (!same_json(a[i], b[i])) return false;
  return true;
}

void sort_json(Json::Value &v) {
  if (!v.isArray()) return;
  std::vector<Json::Value> items(v.begin(), v.end());
  for (Json::Value &i : items) sort_json(i);
  std::sort(items.begin(), items.end());
  v = Json::arrayValue;
  for (Json::Value &i : items) v.append(i);
}

// An exception may have a text of any length.
std::string shortened(std::string s) {
  if (s.size() <= MAX_REASON) return s;
  size_t end = MAX_REASON;
  while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;   // not inside a character
  return s.substr(0, end) + "…";
}

struct Outcome {
  enum How { OK, CRASH, ENDLESS } how = OK;
  std::string output, reason;
  bool undefined = false;   // it went on after arithmetic that C does not define
  int line = 0;
};

// Something to run: an answer, a reference or a generator.
class Runner {
public:
  Runner(HarnessSpec spec, bool checked) : m_spec(std::move(spec)), m_checked(checked), m_dir("crix_check_") {}

  // For programs once; for functions with the inputs that run(0), run(1)... use.
  bool build(const std::vector<std::vector<TestInput>> &inputs, std::string &error) {
    const std::string source = m_spec.program ? m_spec.function_body + "\n" : build_batch_source(m_spec, inputs, error);
    if (source.empty()) return false;
    m_lines = AnswerLines(source, m_spec.function_body);
    m_source = m_dir.path() + "/answer" + harness_extension(m_spec.language);
    std::ofstream(m_source) << source;
    m_target.reset(new CompiledTarget(prepare_target(m_source, m_checked ? Build::CHECKED : Build::PLAIN)));
    m_checked &= m_target->sanitized;   // not again, if the sanitizers are not installed
    error = m_lines.compiler_text(m_target->error_message, m_source);
    return m_target->success;
  }

  bool sanitized() const { return m_target && m_target->sanitized; }

  Outcome run(size_t which, const std::string &in, milliseconds limit) {
    Outcome out;
    const std::string dir = m_dir.path();
    std::ofstream(dir + "/in") << in;
    Subprocess p = Subprocess::spawn_shell(command(which));
    p.close_stdin();
    const std::optional<int> status = p.wait_for_exit(limit);
    if (!status) {
      p.kill();
      out.how = Outcome::ENDLESS;
      out.reason = "still running after " + std::to_string(limit.count() / 1000) + " seconds";
      return out;
    }
    std::string err;
    crix::read_text_file(dir + "/out", out.output);
    crix::read_text_file(dir + "/err", err);
    if (!m_spec.program) {   // its result comes after all that the answer printed itself
      const size_t at = out.output.rfind(OUTPUT_MARK);
      out.output = at == std::string::npos ? "" : harness::trim(out.output.substr(at + std::strlen(OUTPUT_MARK)));
    }
    if (out.output.size() > MAX_OUTPUT) out.output.resize(MAX_OUTPUT);
    int line = 0;
    out.reason = shortened(crash_reason(err, m_source, line));
    out.line = m_lines.line(line);
    if (*status == 0) {
      if (err.find("runtime error: ") == std::string::npos) return {Outcome::OK, out.output, "", false, 0};
      // Wrong in any case; overflow is not, if what comes out is right.
      static const char *const WRONG[] = {"out of bounds", "null pointer", "division by zero", "misaligned"};
      out.undefined = std::none_of(std::begin(WRONG), std::end(WRONG), [&](const char *w) { return out.reason.find(w) != std::string::npos; });
      if (!out.undefined) out.how = Outcome::CRASH;
      return out;
    }
    out.how = Outcome::CRASH;
    if (out.reason.empty()) out.reason = status_reason(*status);
    return out;
  }

private:
  std::string command(size_t which) const {
    const bool python = m_spec.language == crix::SourceLanguage::PYTHON;
    // Without the unset, naming the lines of a crash asks a debuginfod server on the network (Arch sets one).
    return "unset DEBUGINFOD_URLS; ulimit -c 0; ulimit -f 20000 2>/dev/null; " +
           // The sanitizers reserve far more memory than they use, and have a limit of their own.
           (m_target->sanitized ? sanitizer_options() + "; " : "ulimit -d 3000000 2>/dev/null; ") + "cd \"" + m_dir.path() + "\"; exec " +
           (python ? python_program() + " -I \"" + m_source + "\"" : "\"" + m_target->binary_path + "\"") + " " + std::to_string(which) + " < in > out 2> err";
  }

  static const std::string &sanitizer_options() {
    static const std::string options = [] {
      std::string out = "export ASAN_OPTIONS=detect_leaks=0:handle_abort=1:hard_rss_limit_mb=2048:max_allocation_size_mb=2048 UBSAN_OPTIONS=print_stacktrace=0";
      return program_exists("llvm-symbolizer") ? out + " ASAN_SYMBOLIZER_PATH=\"$(command -v llvm-symbolizer)\"" : out;
    }();
    return options;
  }

  // Of a program that ended badly without a word.
  static std::string status_reason(int status) {
    // Judges look at what main returns too; but "return 1" on purpose is rare in an answer.
    if (WIFEXITED(status) && WEXITSTATUS(status) < 128) return "main returned " + std::to_string(WEXITSTATUS(status)) + ", not 0";
    const int sig = WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status) - 128;
    switch (sig) {
      case SIGSEGV: return "it read or wrote memory that is not its own";
      case SIGFPE:  return "division by zero";
      case SIGABRT: return "it was aborted";
      case SIGKILL: return "it used too much memory";
      default:      return std::string("it was stopped: ") + strsignal(sig);
    }
  }

  HarnessSpec m_spec;
  bool m_checked;
  crix::TempDir m_dir;
  std::unique_ptr<CompiledTarget> m_target;
  std::string m_source;
  AnswerLines m_lines;   // the answer's place in it
};

// How different two inputs are, roughly: the words that are not in both, in order.
size_t distance(const std::string &a, const std::string &b) {
  const auto split = [](std::string s) {
    for (char &c : s)
      if (std::strchr("[],=\"", c)) c = ' ';
    return words(s);
  };
  const std::vector<std::string> x = split(a), y = split(b);
  if (x.size() > 200 || y.size() > 200) return 1000;
  std::vector<size_t> row(y.size() + 1);
  for (size_t j = 0; j <= y.size(); ++j) row[j] = j;
  for (size_t i = 1; i <= x.size(); ++i) {
    size_t diagonal = std::exchange(row[0], i);
    for (size_t j = 1; j <= y.size(); ++j) {
      const size_t up = row[j];
      row[j] = std::min({up + 1, row[j - 1] + 1, diagonal + (x[i - 1] != y[j - 1])});
      diagonal = up;
    }
  }
  return row.back();
}

bool empty_output(const std::string &s) {
  const std::vector<std::string> w = words(s);
  return w.empty() || (w.size() == 1 && (w[0] == "[]" || w[0] == "\"\"" || w[0] == "null" || w[0] == "-1"));
}

// How a search is paced. Programs are compiled once: many small batches, and it stops at the
// first failure. Each batch of a function has to be written into a program, and compiled.
struct Pace {
  size_t batch;        // inputs in one
  int rounds;          // batches at most
  int shrink_rounds;   // batches in search of a smaller input that fails
  bool all_sizes;      // each batch has small and large inputs, not one size after the other
  bool whole_batch;    // goes on after a failure: running costs nothing next to compiling
};

Pace pace_of(const Task &t) {
  if (t.answer.program) return {40, 31, 4, false, false};
  if (t.answer.language == crix::SourceLanguage::PYTHON) return {60, 31, 1, true, false};
  return {60, t.reference ? 3 : 2, 1, true, true};
}

class Search {
public:
  explicit Search(const Task &t) : m_task(t), m_pace(pace_of(t)), m_answer(t.answer, true), m_example(example_text(t.answer)) {
    if (t.reference) m_reference.reset(new Runner(*t.reference, false));
    if (t.generator) m_generator.reset(new Runner(*t.generator, false));
    m_out.answer = t.answer;
    m_out.compared = t.reference || t.expected;
  }

  Finding run() {
    if (!prepare()) return m_out;
    search();
    if (m_out.found) m_out.passes = most_similar(m_failing);
    else if (const crix::SourceLanguage l = m_task.answer.language; (l == crix::SourceLanguage::C || l == crix::SourceLanguage::CPP) && !m_answer.sanitized() && m_out.note.empty())
      m_out.note = "Reads past the end of a list may have been missed: clang's sanitizers are not installed.";
    return m_out;
  }

private:
  using Batch = std::vector<std::string>;

  // ── Running ──

  bool prepare() {
    std::string why;
    if (m_generator) {
      if (!m_generator->build({}, why)) m_out.error = "The generator does not run.\n" + why;
    } else {
      // Large values only where overflow is what is left to find.
      m_maker = make_maker(0, why);
      if (!m_maker) m_out.note = why;
      m_large = make_maker(1000000000, why);
    }
    if (m_out.error.empty() && m_task.answer.program) build({});
    m_deadline = Clock::now() + std::chrono::seconds(m_task.seconds);
    return m_out.error.empty();
  }

  std::unique_ptr<InputMaker> make_maker(long long largest, std::string &why) const {
    const HarnessSpec &a = m_task.answer;
    if (a.program) return like_stdin(a.stdin_text, largest, why);
    return like_arguments(a.inputs, harness::tree_parameters(a.function_body, a.language), largest, why);
  }

  bool build(const std::vector<std::vector<TestInput>> &inputs) {
    std::string why, reference_why;
    // Both at once: compiling takes the longest.
    std::future<bool> reference;
    if (m_reference) reference = std::async(std::launch::async, [&] { return m_reference->build(inputs, reference_why); });
    if (!m_answer.build(inputs, why)) m_out.error = why;
    if (m_reference && !reference.get() && m_out.error.empty()) m_out.error = "The reference does not run.\n" + reference_why;
    return m_out.error.empty();
  }

  // For functions: the programs that run these inputs. Compiling is not search time.
  bool load(const Batch &batch) {
    if (m_task.answer.program) return true;
    const Clock::time_point start = Clock::now();
    std::vector<std::vector<TestInput>> inputs;
    for (const std::string &b : batch) inputs.push_back(parse_example_inputs(b));
    const bool ok = build(inputs);
    m_deadline += Clock::now() - start;
    return ok;
  }

  bool time_left() const { return Clock::now() < m_deadline; }

  // ── Judging one input ──

  // What the output should be, if anything tells. False if the input is of no use.
  bool expect(size_t which, const std::string &input, std::optional<std::string> &expected) {
    const bool example = input == m_example;
    if (m_reference) {
      const Outcome r = m_reference->run(which, input, REFERENCE_LIMIT);
      ++m_runs;
      if (r.how == Outcome::OK) {
        expected = r.output;
      } else {   // the input is not one the problem allows, or too large for it
        ++m_refused;
        m_refusal = r.reason;
        if (!example || !m_task.expected) return false;
      }
    }
    if (example && m_task.expected) {
      if (expected && !same_output(*expected, *m_task.expected, m_task.any_order))
        m_out.note = "The reference gives " + *expected + " for the example, not " + *m_task.expected + ".";
      expected = m_task.expected;
    }
    if (example && expected) m_example_empty = empty_output(*expected);
    return true;
  }

  // Whether the answer fails on it, beyond doubt; keeps the best failure so far.
  bool fails(size_t which, const std::string &input) {
    std::optional<std::string> expected;
    if (!expect(which, input, expected)) return false;
    Outcome a = m_answer.run(which, input, ANSWER_LIMIT);
    // A busy machine is no endless loop.
    if (a.how == Outcome::ENDLESS) a = m_answer.run(which, input, ANSWER_LIMIT * 2);
    ++m_out.tried;
    const bool wrong = a.how == Outcome::OK && expected && !same_output(a.output, *expected, m_task.any_order);
    if (a.how == Outcome::OK && !wrong && !(a.undefined && !expected)) {
      if (m_passed.size() < 3000) m_passed.push_back(input);
      return false;
    }
    // "[]" where the example has an answer: maybe an input that the problem rules out
    // ("exactly one solution exists"). Any other failure is a better one.
    // Nor may repeated values be allowed where the example has none.
    const int doubt = (wrong && !m_example_empty && empty_output(*expected) ? 2 : 0) + (m_loose.count(input) ? 1 : 0);
    if (doubt && m_task.strict) return false;
    if (!m_out.found || std::pair(doubt, input.size()) < std::pair(m_doubt, m_failing.size())) keep(input, a, wrong ? *expected : "", wrong, doubt);
    return !doubt;
  }

  void keep(const std::string &input, const Outcome &a, const std::string &expected, bool wrong, int doubt) {
    m_failing = input;
    m_doubt = doubt;
    m_out.found = true;
    m_out.example = input == m_example;
    set_example(m_out.answer, input);
    m_out.how = a.how == Outcome::ENDLESS ? Finding::ENDLESS : wrong ? Finding::WRONG : Finding::CRASH;
    m_out.expected = expected;
    m_out.got = wrong ? a.output : "";
    m_out.reason = a.reason;
    m_out.line = a.line;
    m_out.doubt = doubt >= 2   ? "The reference finds no answer for this input, but it does for the example."
                  : doubt == 1 ? "Its values follow a looser pattern than those of the example: they may be unsorted, repeated or larger."
                               : "";
  }

  // ── Making inputs ──

  std::string make(int size, bool loose, bool large) {
    if (m_generator) {
      const Outcome g = m_generator->run(0, std::to_string(m_rng() % 1000000 + 1) + " " + std::to_string(size) + "\n", REFERENCE_LIMIT);
      if (g.how != Outcome::OK && m_out.note.empty()) m_out.note = "The generator failed: " + g.reason;
      return g.how == Outcome::OK ? g.output : "";
    }
    const InputMaker *m = large && m_large ? m_large.get() : m_maker.get();
    if (!m) return "";
    const std::string out = m->make(m_rng, size, loose);
    if (loose && !m_made.count(out)) m_loose.insert(out);
    return out;
  }

  // New inputs for a round of the search.
  Batch batch(int round) {
    const int from = m_pace.all_sizes ? 1 : 1 + round, to = m_pace.all_sizes ? 7 + 3 * round : 2 + round;
    const bool large = m_pace.all_sizes ? round > 0 : round % 4 == 3;
    const size_t count = m_pace.batch;
    Batch out;
    for (size_t i = 0; i < count * 3 && out.size() < count && time_left(); ++i) {
      const int size = from + static_cast<int>(out.size()) * (to - from + 1) / static_cast<int>(count);
      const std::string input = make(size, !m_task.strict && m_rng() % 3 == 0, large && m_rng() % 2 == 0);
      if (!input.empty() && m_made.insert(input).second) out.push_back(input);
    }
    return out;
  }

  // ── The search ──

  // Whether one of a loaded batch fails, from its input `first` on. `all`: goes on after it, for a smaller one.
  bool any_fails(const Batch &b, size_t first, bool all) {
    bool found = false;
    for (size_t i = first; i < b.size() && time_left(); ++i) {
      if (fails(i, b[i])) found = true;
      // Endless ones take seconds each.
      if (found && (!all || m_out.how == Finding::ENDLESS)) return true;
    }
    return found;
  }

  void search() {
    m_made.insert(m_example);
    int doubted = 0, empty = 0;
    for (int round = 0; round < m_pace.rounds && time_left(); ++round) {
      Batch b = batch(round);
      const bool with_example = round == 0 && (!m_example.empty() || !m_task.answer.program);
      if (with_example) b.insert(b.begin(), m_example);   // compiled with the others
      if (b.empty()) {   // all inputs of this size were made already
        if (++empty == 6) break;
        continue;
      }
      if (!load(b)) return;
      if (with_example) {
        fails(0, m_example);
        if (m_out.found) return;
      }
      const bool found = any_fails(b, with_example ? 1 : 0, m_pace.whole_batch);
      // One doubtful failure: another round may have a better one.
      if (found || (m_out.found && ++doubted == 2)) return smaller();
      if (m_runs >= 40 && m_refused * 10 > m_runs * 9) {
        m_out.note = "The reference fails on most of the inputs CRIX made (" + m_refusal + "). Give a generator, a program that prints an input.";
        return;
      }
    }
  }

  // More inputs that are smaller than the failing one.
  void smaller() {
    if (m_out.how == Finding::ENDLESS) return;
    m_deadline = std::min(m_deadline, Clock::now() + std::chrono::seconds(3));
    for (int round = 0; round < m_pace.shrink_rounds && time_left(); ++round) {
      Batch b;
      for (int i = 0; i < 600 && b.size() < 60 && time_left(); ++i) {
        const std::string input = make(1 + static_cast<int>(m_rng() % 5), false, false);
        if (!input.empty() && input.size() < m_failing.size() && m_made.insert(input).second) b.push_back(input);
      }
      std::stable_sort(b.begin(), b.end(), [](const std::string &x, const std::string &y) { return x.size() < y.size(); });
      if (b.empty() || !load(b) || !any_fails(b, 0, false)) break;
    }
    m_out.error.clear();   // one was found: that is what counts
  }

  // The input that works and is most like the failing one.
  std::string most_similar(const std::string &failing) const {
    std::string out;
    size_t best = std::string::npos;
    for (const std::string &p : m_passed)
      if (const size_t d = distance(failing, p); d < best || (d == best && p.size() < out.size())) {
        best = d;
        out = p;
      }
    return out;
  }

  const Task &m_task;
  const Pace m_pace;
  Runner m_answer;
  std::unique_ptr<Runner> m_reference, m_generator;
  std::unique_ptr<InputMaker> m_maker, m_large;
  Rng m_rng{20240229};   // the same search each time
  Clock::time_point m_deadline;
  Finding m_out;
  std::string m_example, m_failing, m_refusal;
  std::vector<std::string> m_passed;
  std::set<std::string> m_made, m_loose;   // all inputs made, and those less regular than the example
  bool m_example_empty = true;
  int m_doubt = 0;                    // about m_failing
  int m_runs = 0, m_refused = 0;      // of the reference
};

}  // namespace

const char *how_name(Finding::How how) { return how == Finding::WRONG ? "wrong" : how == Finding::CRASH ? "crash" : "endless"; }

bool same_output(const std::string &a, const std::string &b, bool any_order) {
  Json::Value x, y;
  if (parse_json(a, x) && parse_json(b, y)) {
    if (any_order) {
      sort_json(x);
      sort_json(y);
    }
    if (same_json(x, y)) return true;
  }
  std::vector<std::string> v = words(a), w = words(b);
  if (any_order) {
    std::sort(v.begin(), v.end());
    std::sort(w.begin(), w.end());
  }
  return v.size() == w.size() && std::equal(v.begin(), v.end(), w.begin(), same_word);
}

// What AddressSanitizer calls `kind`, in words.
static std::string sanitizer_reason(const std::string &err, const std::string &kind) {
  static const std::map<std::string, std::string> plain = {
      {"heap-buffer-overflow", "it read or wrote past the end of a list"},
      {"global-buffer-overflow", "it read or wrote past the end of a global array"},
      {"stack-buffer-overflow", "it read or wrote past the end of an array"},
      {"dynamic-stack-buffer-overflow", "it read or wrote past the end of an array"},
      {"container-overflow", "it read or wrote past the end of a list"},
      {"stack-overflow", "too many calls inside each other: a recursion that does not end?"},
      {"heap-use-after-free", "it used memory that was freed already, such as an iterator of a list that has changed"},
      {"stack-use-after-return", "it used a variable of a function that has returned"},
      {"stack-use-after-scope", "it used a variable whose block has ended"},
      {"attempting", "it freed the same memory twice, or memory that is not its own"},
      {"SEGV", "it read or wrote memory that is not its own, such as through a null pointer"},
      {"FPE", "division by zero"},
      {"hard", "it used too much memory"},
      {"requested", "it asked for far too much memory"},
      {"allocation-size-too-big", "it asked for far too much memory"}};
  if (const auto p = plain.find(kind); p != plain.end()) return p->second;
  std::smatch why;   // an assertion, or an exception nobody caught
  if (std::regex_search(err, why, std::regex("what\\(\\):\\s*([^\n]*)"))) return why[1];
  if (std::regex_search(err, why, std::regex("Assertion '([^\n]*)' failed"))) {
    const std::string a = why[1];
    if (a.find("size()") != std::string::npos) return "an index is past the end of a list";
    if (a.find("empty()") != std::string::npos) return "it took a value out of an empty list";
    return a + " does not hold";
  }
  return kind == "ABRT" ? "it was aborted" : kind;
}

std::string crash_reason(const std::string &err, const std::string &source, int &line) {
  line = 0;
  if (err.empty()) return "";
  // Where: "path:12", or Python's File "path", line 12.
  const auto line_after = [&](size_t from) {
    const size_t at = err.find(source, from);
    if (at == std::string::npos) return 0;
    const size_t digits = err.find_first_of("0123456789", at + source.size());
    return digits == std::string::npos ? 0 : std::atoi(err.c_str() + digits);
  };
  std::smatch m;
  size_t at = 0;   // of what was found last
  const auto find = [&](const char *pattern) {
    if (!std::regex_search(err, m, std::regex(pattern))) return false;
    at = static_cast<size_t>(m.position(0));
    return true;
  };

  if (err.find("Traceback (most recent call last)") != std::string::npos || err.find("SyntaxError") != std::string::npos) {
    // The last place is the innermost; the others' first is.
    if (const size_t file = err.rfind("File \"" + source); file != std::string::npos) line = line_after(file);
    const size_t end = err.find_last_not_of(" \n"), start = err.rfind('\n', end) + 1;   // 0 if there is none
    return err.substr(start, end - start + 1);
  }
  if (find("panic: (?:runtime error: )?([^\n]*)") || find("fatal error: ([^\n]*)")) {   // Go: the words, then the place
    line = line_after(at);
    return m[1];
  }
  if (find("runtime error: ([^\n]*)")) {   // clang: the place before the words, on their line. The first is the cause
    line = line_after(err.rfind('\n', at) + 1);
    return m[1];
  }
  if (find("panicked at ")) {   // Rust: the place, then the words on the next line
    line = line_after(at);
    const size_t nl = err.find('\n', at);
    return nl == std::string::npos ? "panicked" : err.substr(nl + 1, err.find('\n', nl + 1) - nl - 1);
  }
  if (find("AddressSanitizer: ([a-zA-Z-]+)")) {
    line = line_after(at);
    return sanitizer_reason(err, m[1]);
  }
  if (find("what\\(\\):\\s*([^\n]*)")) return m[1];
  return "";
}

size_t step_of(const Finding &f, const ExecutionTrace &trace, const AnswerLines &lines) {
  const std::vector<StepRecord> &steps = trace.steps;
  if (steps.empty()) return 0;
  size_t last = steps.size() - 1;   // in the answer, not in what called it
  while (last > 0 && !lines.line(steps[last].line)) --last;
  if (f.how == Finding::ENDLESS) return last;
  if (f.how == Finding::WRONG && f.line == 0) {
    if (!f.answer.program) return last;
    // Where the first wrong word was printed.
    const std::vector<std::string> want = words(f.expected);
    std::string printed;
    for (size_t i = 0; i < steps.size(); ++i) {
      if (steps[i].stdout_chunk.empty()) continue;
      printed += steps[i].stdout_chunk;
      std::vector<std::string> got = words(printed);
      if (!std::isspace(static_cast<unsigned char>(printed.back())) && !got.empty()) got.pop_back();   // more of it may come
      for (size_t k = 0; k < got.size(); ++k)
        if (k >= want.size() || !same_word(got[k], want[k])) return i;
    }
    return last;
  }
  // The visit of that line on which a variable has the index it names, or the values it adds.
  std::set<std::string> numbers;
  std::smatch m;
  if (std::regex_search(f.reason, m, std::regex("index \\[?(-?\\d+)"))) numbers.insert(m[1]);
  else if (std::regex_search(f.reason, m, std::regex("overflow: (-?\\d+) [-+*] (-?\\d+)"))) numbers = {m[1], m[2]};
  size_t at = last;
  for (size_t i = 0; i < steps.size(); ++i) {
    if (f.line == 0 || lines.line(steps[i].line) != f.line) continue;
    at = i;
    for (const auto &[name, v] : steps[i].variables)
      if (numbers.count(v.to_string())) return i;
  }
  return at;
}

Finding find_failure(const Task &task) { return Search(task).run(); }

}  // namespace crix::check
