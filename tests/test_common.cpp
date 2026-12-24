// The small helpers everything else stands on: debugger texts, languages,
// child processes, temporary files, values and the changes between steps.
#include "check.h"
#include "common/language.h"
#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/unique_fd.h"
#include "common/trace_model.h"
#include "common/value_utils.h"
#include "runtime/pipe_stream.h"

#include <json/json.h>

#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

RuntimeValue prim(const std::string &v, const std::string &type = "int") {
  RuntimeValue r;
  r.type_name = type;
  r.raw_value = v;
  return r;
}

RuntimeValue array(const std::vector<std::string> &xs, const std::string &type = "int[]") {
  RuntimeValue r;
  r.kind = ValueKind::ARRAY;
  r.type_name = type;
  for (const auto &x : xs) r.elements.push_back(prim(x));
  return r;
}

bool parses(const std::string &json, Json::Value &out) {
  std::unique_ptr<Json::CharReader> r(Json::CharReaderBuilder().newCharReader());
  std::string err;
  return r->parse(json.data(), json.data() + json.size(), &out, &err);
}

int test_value_texts() {
  using namespace crix;
  CHECK(extract_hex_address("(Node *) 0x7ffe10 \"x\"") == "0x7ffe10");
  CHECK(extract_hex_address("0xzz then 0xAb") == "0xAb");
  CHECK(extract_hex_address("0x").empty() && extract_hex_address("").empty() && extract_hex_address("10").empty());

  for (const char *n : {"", "0", "NULL", "nullptr", "nil", "None", "0x0", "0x0000000000000000", "0X0"}) CHECK(is_null_address(n));
  for (const char *n : {"0x10", "0x01", "1", "null pointer"}) CHECK(!is_null_address(n));

  CHECK(has_dap_error("<read memory from 0x1 failed>") && has_dap_error("error: no") && has_dap_error("<unavailable>"));
  CHECK(!has_dap_error("") && !has_dap_error("terror"));

  CHECK(bare_type_name("const TreeNode *") == "treenode");
  CHECK(bare_type_name("std::vector") == "vector" && bare_type_name("a::b::ListNode &") == "listnode");
  CHECK(bare_type_name("Constant *") == "constant" && bare_type_name("const") == "const" && bare_type_name("").empty());

  int64_t n = 5;
  CHECK(parse_strict_int64("-9223372036854775808", n) && n == INT64_MIN);
  CHECK(parse_strict_int64("9223372036854775807", n) && n == INT64_MAX);
  for (const char *bad : {"", " ", "9223372036854775808", "1.5", "12a", "0x10", " 7", "7 ", "-", "'1'", "1e3"}) {
    if (parse_strict_int64(bad, n)) std::cerr << "  read as a number: '" << bad << "'\n";
    CHECK(!parse_strict_int64(bad, n));
  }
  CHECK(n == INT64_MAX);   // a failure leaves the old value

  CHECK(to_lower("LeFT_1é") == "left_1é");
  CHECK(path_basename("/a/b.c") == "b.c" && path_basename("b.c") == "b.c" && path_basename("a/").empty() && path_basename("a\\b") == "b");

  // Every character survives the trip through JSON.
  std::string all = "é→😀\"\\/";
  for (char c = 1; c < 32; ++c) all += c;
  Json::Value back;
  CHECK(parses("[\"" + json_escape(all) + "\"]", back) && back[0].asString() == all);
  CHECK(json_escape("").empty() && json_escape(std::string(1, '\0')) == "\\u0000");
  return 0;
}

int test_languages() {
  using namespace crix;
  using S = SourceLanguage;
  for (const auto &[path, lang] : std::vector<std::pair<const char *, S>>{
           {"a.c", S::C}, {"a.cpp", S::CPP}, {"a.cc", S::CPP}, {"a.cxx", S::CPP}, {"a.h", S::CPP}, {"a.hpp", S::CPP}, {"a.rs", S::RUST},
           {"a.go", S::GO}, {"a.py", S::PYTHON}, {"/x.py/a.c", S::C}, {"a.b.rs", S::RUST},
           {"", S::UNKNOWN}, {"Makefile", S::UNKNOWN}, {"a.", S::UNKNOWN}, {"a.PY", S::UNKNOWN}, {"/x.py/a", S::UNKNOWN}, {"a.txt", S::UNKNOWN}})
    CHECK(language_from_path(path) == lang);
  CHECK(std::string(lsp_language_id(S::CPP)) == "cpp" && std::string(lsp_language_id(S::C)) == "c");
  CHECK(std::string(lsp_language_id(S::RUST)) == "rust" && std::string(lsp_language_id(S::UNKNOWN)) == "plaintext");
  CHECK(std::string(default_lsp_server(S::GO)) == "gopls" && std::string(default_lsp_server(S::UNKNOWN)) == "clangd");
  CHECK(default_dap_adapter(S::PYTHON) == "debugpy" && default_dap_adapter(S::UNKNOWN) == "lldb-dap");
  return 0;
}

int test_processes() {
  using namespace crix;
  std::cout.flush();   // a sanitizer lets the children print what is still waiting
  CHECK(program_exists("sh") && program_exists("sh -c true") && program_exists("/bin/sh"));
  CHECK(!program_exists("") && !program_exists("crix-no-such-program") && !program_exists("/no/such/program") && !program_exists("/etc/passwd"));

  Subprocess cat = Subprocess::spawn({"cat"});
  CHECK(cat.ok() && write(cat.stdin_fd(), "hello\n", 6) == 6);
  CHECK(!cat.wait_for_exit(std::chrono::milliseconds(0)));   // still waiting for more
  cat.close_stdin();
  CHECK(cat.stdin_fd() == -1 && cat.read_all() == "hello\n");
  cat.kill();
  CHECK(!cat.ok() && cat.stdout_fd() == -1);
  cat.kill();   // twice is harmless

  // Arguments are passed as they are: no shell reads them.
  CHECK(Subprocess::spawn({"printf", "%s|%s", "a b", "$HOME;*"}, true, "/").read_all() == "a b|$HOME;*");
  CHECK(Subprocess::spawn({"pwd"}, true, "/").read_all() == "/\n");

  CHECK(!Subprocess::spawn({}).ok() && Subprocess::spawn({}).read_all().empty());
  // What cannot start ends at once, and writing to it does not kill crix.
  for (const auto &[argv, cwd] : std::vector<std::pair<std::vector<std::string>, std::string>>{{{"crix-no-such-program"}, ""}, {{"cat"}, "/no/such/folder"}}) {
    Subprocess none = Subprocess::spawn(argv, true, cwd);
    const std::string said = none.read_all();
    if (!said.empty()) std::cerr << "  " << argv[0] << " said: " << said << "\n";
    CHECK(said.empty());
    const auto status = none.wait_for_exit(std::chrono::seconds(10));   // its stdout closes a moment before its stdin
    CHECK(status && WIFEXITED(*status) && WEXITSTATUS(*status) == 127 && !none.ok());
    CHECK(write(none.stdin_fd(), "x", 1) == -1);
  }

  // A child ends with its owner, and has one owner at a time.
  auto exists = [](pid_t pid) { return kill(pid, 0) == 0; };
  pid_t first = 0, second = 0;
  {
    Subprocess a = Subprocess::spawn({"sleep", "60"}), b = Subprocess::spawn({"sleep", "60"});
    first = a.pid();
    second = b.pid();
    CHECK(exists(first) && exists(second));
    a = std::move(b);
    CHECK(!exists(first) && exists(second) && a.pid() == second && !b.ok() && b.stdin_fd() == -1);
    const Subprocess c = std::move(a);
    CHECK(exists(second) && !a.ok());
  }
  CHECK(!exists(second));

  // A command line ends with the programs it started.
  {
    Subprocess shell = Subprocess::spawn_shell("sleep 60 & echo $! >&2; wait");
    char text[32] = {};
    CHECK(read(shell.stdout_fd(), text, sizeof text - 1) > 0);
    second = std::atoi(text);
    CHECK(second > 0 && exists(second));
  }
  for (int i = 0; i < 1000 && exists(second); ++i) usleep(1000);   // init reaps it
  CHECK(!exists(second));
  CHECK(Subprocess::spawn_shell("exit 3").wait() == 3 << 8 && Subprocess().wait() == -1);

  // Asked to end, it may tidy up; one that does not listen is killed.
  Subprocess polite = Subprocess::spawn({"sh", "-c", "trap 'echo bye; exit 3' TERM; echo ready; while :; do sleep 0.01; done"});
  char ready[6];
  CHECK(read(polite.stdout_fd(), ready, 6) == 6);
  CHECK(kill(polite.pid(), SIGTERM) == 0 && polite.read_all() == "bye\n");
  const auto status = polite.wait_for_exit(std::chrono::seconds(10));
  CHECK(status && WEXITSTATUS(*status) == 3);
  Subprocess deaf = Subprocess::spawn({"sh", "-c", "trap '' TERM; echo ready; while :; do sleep 0.01; done"});
  CHECK(read(deaf.stdout_fd(), ready, 6) == 6);
  const pid_t pid = deaf.pid();
  deaf.terminate(std::chrono::milliseconds(50));
  CHECK(!deaf.ok() && !exists(pid));
  return 0;
}

int test_descriptors() {
  auto open_fd = [](int fd) { return fcntl(fd, F_GETFD) != -1; };
  int p[2];
  CHECK(pipe(p) == 0);
  {
    crix::UniqueFd a(p[0]), b(p[1]);
    a = std::move(b);
    CHECK(!open_fd(p[0]) && open_fd(p[1]) && a.get() == p[1] && !b);
    CHECK(a.release() == p[1] && !a && open_fd(p[1]));
    a.reset(p[1]);
  }
  CHECK(!open_fd(p[1]));
  return 0;
}

int g_handled = 0;

int test_signals() {
  auto count = [](int) { ++g_handled; };
  const crix::ScopedSignals outer({SIGUSR1}, count);
  {
    const crix::ScopedSignals inner({SIGUSR1}, [](int) { g_handled += 10; });
    raise(SIGUSR1);
  }
  raise(SIGUSR1);
  CHECK(g_handled == 11);
  return 0;
}

// Reading and closing from two threads, as cppdap does.
int test_pipe_stream() {
  int to[2], from[2];
  CHECK(pipe(to) == 0 && pipe(from) == 0);
  {
    PipeStream s{crix::UniqueFd(from[0]), crix::UniqueFd(to[1])};
    CHECK(s.isOpen() && s.write("abc", 3) && s.write("", 0));
    char buf[8] = {};
    CHECK(read(to[0], buf, sizeof buf) == 3 && std::string(buf) == "abc");
    CHECK(write(from[1], "12345", 5) == 5);
    CHECK(s.read(buf, 2) == 2 && buf[1] == '2' && s.read(buf, 8) == 3 && buf[2] == '5');   // what is there, not all that was asked for
    std::thread reader([&] { while (s.read(buf, 1)) {} });
    s.close();   // the other end is still open
    reader.join();
    CHECK(!s.isOpen() && s.read(buf, 1) == 0 && !s.write("x", 1));
  }
  CHECK(close(to[0]) == 0 && write(from[1], "x", 1) == -1);   // both of its ends are closed
  close(from[1]);

  CHECK(pipe(to) == 0 && pipe(from) == 0);
  PipeStream gone{crix::UniqueFd(from[0]), crix::UniqueFd(to[1])};
  close(to[0]);
  CHECK(!gone.write("x", 1));
  CHECK(write(from[1], "z", 1) == 1);
  close(from[1]);
  char c = 0;
  CHECK(gone.read(&c, 1) == 1 && c == 'z');   // what was sent before the end still arrives
  CHECK(gone.read(&c, 1) == 0 && !gone.isOpen());
  return 0;
}

int test_files() {
  auto make = [] {
    char tmpl[] = "/tmp/crix_test_XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0) close(fd);
    return std::string(tmpl);
  };
  auto exists = [](const std::string &p) { return access(p.c_str(), F_OK) == 0; };

  const std::string a = make(), b = make(), untracked = make();
  crix::track_temp_file(a);
  crix::track_temp_file(b);
  crix::track_temp_file("");                         // nothing to delete
  crix::track_temp_file(std::string(5000, 'x'));     // longer than the store: ignored, not cut
  crix::remove_temp_file(a);
  CHECK(!exists(a) && exists(b));
  std::ofstream(a) << "somebody else's now";         // no longer tracked: must stay
  crix::remove_all_temp_files();
  CHECK(exists(a) && !exists(b) && exists(untracked));

  // A file and a folder go with their owner, or when a signal handler says so.
  std::string file, folder;
  {
    crix::TempFile one = crix::TempFile::create("crix_test_", ".py");
    file = one.path();
    CHECK(exists(file) && file.size() > 3 && file.substr(file.size() - 3) == ".py");
    crix::TempFile two = std::move(one);
    CHECK(!one && two.path() == file && exists(file));
    crix::TempDir dir("crix_test_");
    folder = dir.path();
    CHECK(dir.write("a.txt", "a") && dir.write("src/b.txt", "b") && exists(folder + "/src/b.txt"));
    std::ofstream(folder + "/src/somebody else's") << "x";
  }
  CHECK(!exists(file) && !exists(folder));
  CHECK(!crix::TempFile::create("no/such/folder/") && !crix::TempDir("no/such/folder/"));
  {
    const crix::TempFile one = crix::TempFile::create("crix_test_");
    crix::TempDir dir("crix_test_");
    CHECK(dir.write("src/b.txt", "b") && dir.write("a.txt", "a"));
    mkdir((dir.path() + "/by a compiler").c_str(), 0700);
    std::ofstream(dir.path() + "/by a compiler/x.o") << "x";
    CHECK(symlink("/etc", (dir.path() + "/link").c_str()) == 0);   // the link goes, not what it points to
    crix::remove_all_temp_files();
    CHECK(!exists(one.path()) && !exists(dir.path()));
  }

  std::vector<std::string> many;                     // more than the store holds: the rest is left alone
  for (int i = 0; i < 20; ++i) many.push_back(make());
  for (const auto &p : many) crix::track_temp_file(p);
  for (const auto &p : many) crix::remove_temp_file(p);
  for (const auto &p : many) CHECK(!exists(p));

  std::string text = "old";
  std::ofstream(untracked, std::ios::binary) << std::string("a\0b\r\n", 5);
  CHECK(crix::read_text_file(untracked, text) && text == std::string("a\0b\r\n", 5));
  std::ofstream(untracked, std::ios::trunc).close();
  CHECK(crix::read_text_file(untracked, text) && text.empty());
  unlink(a.c_str());
  unlink(untracked.c_str());
  CHECK(!crix::read_text_file(untracked, text));
  return 0;
}

int test_values() {
  CHECK(prim("").to_string() == "?" && prim("7").to_string() == "7");
  CHECK(array({}).to_string() == "[]" && array({"1", "2"}).to_string() == "[1, 2]");
  CHECK(array({}, "char[4]").to_string() == "[]");
  CHECK(array({"'a'", "'\\n'", "'\\''", "'\\\\'", "'\\0'", "'x'"}, "char[6]").to_string() == "\"a\n'\\\"");   // ends at the NUL
  CHECK(array({"'a'", "0", "'b'"}, "char[3]").to_string() == "\"a\"");
  RuntimeValue nested = array({});
  nested.elements = {array({"1"}), array({})};
  CHECK(nested.to_string() == "[[1], []]");
  // strings and rows of characters are no single string
  CHECK(array({"\"ab\"", "\"cd\""}, "std::vector<std::basic_string<char> >").to_string() == "[\"ab\", \"cd\"]");
  CHECK(array({"'\"'", "'a'"}, "char[2]").to_string() == "\"\"a\"");
  nested.type_name = "char[2][2]";
  nested.elements = {array({"'a'"}, "char[1]"), array({"'b'"}, "char[1]")};
  CHECK(nested.to_string() == "[\"a\", \"b\"]");
  RuntimeValue s;
  s.kind = ValueKind::STRUCT;
  CHECK(s.to_string() == "{}");
  s.fields = {{"val", prim("1")}, {"next", prim("")}};
  CHECK(s.to_string() == "{val: 1, next: ?}");
  return 0;
}

int test_deltas() {
  StepRecord a, b;
  CHECK(compute_delta(a, b).modified_vars.empty());
  a.variables = {{"gone", prim("1")}, {"same", prim("2")}, {"xs", array({"1", "2", "3"})}, {"kind", prim("1")}};
  b.variables = {{"same", prim("2")}, {"xs", array({"1", "9"})}, {"kind", array({"1"})}, {"fresh", prim("0")}};
  const StepDelta d = compute_delta(a, b);
  CHECK((d.modified_vars == std::vector<std::string>{"xs", "kind", "fresh"}));   // what left the scope is no change
  CHECK(d.array_mutations.size() == 2);                                         // none for `kind`: it was no list
  CHECK(d.array_mutations[0].index == 1 && d.array_mutations[0].prev_value == "2" && d.array_mutations[0].curr_value == "9");
  CHECK(d.array_mutations[1].index == 2 && d.array_mutations[1].curr_value == "<none>");
  // from empty and back
  a.variables = {{"xs", array({})}};
  b.variables = {{"xs", array({"5"})}};
  CHECK(compute_delta(a, b).array_mutations[0].prev_value == "<none>");
  CHECK(compute_delta(b, a).array_mutations[0].curr_value == "<none>");
  // a change deep inside an element is a change of that element
  RuntimeValue g1, g2;
  g1.kind = g2.kind = ValueKind::ARRAY;
  g1.elements = {array({"0", "0"}), array({"0", "0"})};
  g2.elements = {array({"0", "0"}), array({"0", "1"})};
  a.variables = {{"g", g1}};
  b.variables = {{"g", g2}};
  const StepDelta deep = compute_delta(a, b);
  CHECK(deep.array_mutations.size() == 1 && deep.array_mutations[0].index == 1);
  return 0;
}

int test_display() {
  ExecutionTrace t;
  prepare_for_display(t);   // no steps
  CHECK(t.steps.empty());
  // The caller's array is not used when the types or the names differ, or nobody called.
  auto step = [](const std::string &pointer_type, const std::string &callers_name, size_t frames) {
    RuntimeValue p;
    p.kind = ValueKind::STRUCT;
    p.type_name = pointer_type;
    p.fields = {{"*nums", prim("1")}};
    StepRecord s;
    s.call_stack.resize(frames);
    if (frames > 1) s.call_stack[1].variables = {{callers_name, array({"1", "2"}, "int[2]")}};
    s.variables = {{"nums", p}};
    return s;
  };
  t.steps = {step("int *", "nums", 2), step("long *", "nums", 2), step("int *", "other", 2), step("int *", "nums", 1), step("int *", "nums", 0)};
  prepare_for_display(t);
  CHECK(t.steps[0].variables[0].second.kind == ValueKind::ARRAY);
  for (size_t i = 1; i < t.steps.size(); ++i) CHECK(t.steps[i].variables[0].second.kind == ValueKind::STRUCT);

  RuntimeValue empty;   // an emptied deque is an empty list, one that was never read stays what it is
  empty.kind = ValueKind::STRUCT;
  empty.type_name = "deque";
  RuntimeValue unread = empty;
  empty.fields = {{"maxlen", prim("None")}};
  ExecutionTrace q;
  q.steps.resize(1);
  q.steps[0].variables = {{"q", empty}, {"r", unread}};
  prepare_for_display(q);
  CHECK(q.steps[0].variables[0].second.kind == ValueKind::ARRAY && q.steps[0].variables[0].second.elements.empty());
  CHECK(q.steps[0].variables[1].second.kind == ValueKind::STRUCT);

  // A std::string is its text, in lists too; the bytes behind its end are no change.
  auto text = [](const std::string &v, const std::string &garbage) {
    RuntimeValue r = prim("\"" + v + "\"", "std::string");
    r.kind = ValueKind::STRUCT;
    r.fields = {{"_M_local_buf", prim(garbage)}};
    return r;
  };
  ExecutionTrace strings;
  strings.steps.resize(2);
  for (int i = 0; i < 2; ++i) {
    RuntimeValue words = array({}, "std::vector<std::string>");
    words.elements = {text("a", std::to_string(i)), text(i ? "c" : "b", "x")};
    StepRecord &s = strings.steps[static_cast<size_t>(i)];
    s.variables = {{"s", text("ab", std::to_string(i))}, {"w", words}};
    s.call_stack.resize(1);
    s.call_stack[0].variables = s.variables;
    if (i) s.delta = compute_delta(strings.steps[0], s);
  }
  prepare_for_display(strings);
  const StepRecord &end = strings.steps[1];
  CHECK(end.variables[0].second.to_string() == "\"ab\"" && end.variables[1].second.to_string() == "[\"a\", \"c\"]");
  CHECK(end.call_stack[0].variables[0].second.to_string() == "\"ab\"");
  CHECK((end.delta.modified_vars == std::vector<std::string>{"w"}));
  CHECK(end.delta.array_mutations.size() == 1 && end.delta.array_mutations[0].index == 1);
  return 0;
}

int test_trace_json() {
  Json::Value j;
  CHECK(parses(ExecutionTrace().to_json(), j) && j["total_steps"].asInt() == 0 && j["steps"].empty());
  ExecutionTrace t;
  t.source_file = "a \"b\"\\c.py";
  t.steps.resize(2);
  StepRecord &s = t.steps[0];
  s.stdout_chunk = "line\n\ttab \"q\" \x01";
  s.function_name = "operator<\"x\">";
  s.call_stack.resize(2);
  RuntimeValue node;
  node.kind = ValueKind::STRUCT;
  node.fields = {{"val", prim("1")}, {"next", array({"\"x\"", "é"})}};
  RuntimeValue other = prim("0x10"), pointer = prim("0x0");
  other.kind = ValueKind::OTHER;
  pointer.kind = ValueKind::POINTER;
  s.variables = {{"node", node}, {"e", array({})}, {"o", other}, {"p", pointer}};
  s.delta.modified_vars = {"node", "e"};
  s.delta.array_mutations = {{"e", 0, "\"", "<none>"}, {"e", 1, "", ""}};
  s.var_scope_names = {{"node", "f"}, {"e", "<global>"}};
  CHECK(parses(t.to_json(), j));
  CHECK(j["source_file"] == t.source_file && j["steps"].size() == 2);
  const Json::Value &o = j["steps"][0];
  CHECK(o["stdout"] == s.stdout_chunk && o["function"] == s.function_name && o["call_stack"].size() == 2);
  CHECK(o["variables"]["node"]["fields"]["next"]["elements"][1] == "é" && o["variables"]["node"]["fields"]["next"]["length"].asInt() == 2);
  CHECK(o["variables"]["o"]["kind"] == "other" && o["variables"]["p"]["kind"] == "pointer");
  CHECK(o["delta"]["array_mutations"].size() == 2 && o["delta"]["array_mutations"][0]["prev"] == "\"");
  CHECK(o["lsp_scopes"]["node"] == "f" && !j["steps"][1].isMember("lsp_scopes"));
  return 0;
}

}  // namespace

int run_common_tests() {
  signal(SIGPIPE, SIG_IGN);
  if (test_value_texts() || test_languages() || test_processes() || test_descriptors() || test_signals() || test_pipe_stream() || test_files() || test_values() || test_deltas() ||
      test_display() || test_trace_json())
    return 1;
  std::cout << "  common: all checks passed\n";
  return 0;
}
