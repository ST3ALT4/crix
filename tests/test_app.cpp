// The whole program: the `crix` next to this test, driven as an editor and as
// the web page drive it. Needs the installed model; skipped without a debugger.
#include "check.h"
#include "crix_process.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "common/unique_fd.h"
#include "common/value_utils.h"
#include "server/engine.h"

#include <arpa/inet.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <netinet/in.h>
#include <poll.h>
#include <set>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

Json::Value run_of(const std::string &language, const std::string &code, const std::string &input) {
  Json::Value m;
  m["type"] = "run";
  m["language"] = language;
  m["code"] = code;
  m["input"] = input;
  return m;
}

const std::set<std::string> END = {"result", "error"};

// Every step is within the answer or marked as outside it, and in a call.
bool sensible(const Json::Value &r) {
  int lines = 1;
  for (char c : r["code"].asString()) lines += c == '\n';
  for (const Json::Value &s : r["steps"])
    if (s["line"].asInt() < 0 || s["line"].asInt() > lines || !s["scenes"].isArray() || !s["vars"].isArray()) return false;
  return r["type"] == "result" && !r["steps"].empty();
}

int fails(const Json::Value &m) {
  std::cerr << "  got: " << json_line(m).substr(0, 600) << "\n";
  return 1;
}

int test_messages() {
  Crix c({"--stdio"});
  auto error = [&](const std::string &line) {
    c.send(line);
    const Json::Value m = c.next(END, 20);
    return m["type"] == "error" ? m["stage"].asString() : "no error";
  };
  CHECK(error("hello") == "message" && error("[1]") == "message" && error("{\"type\":\"dance\"}") == "message" && error("{\"type\":7}") == "message");
  CHECK(error(std::string(100000, '[')) == "message" && error("{\"type\":\"run\"}") == "input");
  CHECK(error("{\"type\":\"run\",\"language\":\"cobol\",\"code\":\"x\"}") == "input");
  CHECK(error(json_line(run_of("c", "int f(int n) { return n; }", ""))) == "input");
  CHECK(error(json_line(run_of("c", "int f(int n) { return n; }", "m = 1, n = [1,"))) == "harness");
  CHECK(error(json_line(run_of("c", "int f(double n) { return 0; }", "n = null"))) == "harness");
  CHECK(error(json_line(run_of("c", "int x;", "n = 1"))) == "harness");
  c.send("  \t");   // an empty line is no message
  // The compiler speaks of the answer's own lines.
  c.send(run_of("c", "int f(int n) {\n    return n +;\n}", "n = 1"));
  Json::Value m = c.next(END);
  if (m["stage"] != "compile" || m["message"].asString().find("line 2") == std::string::npos ||
      m["message"].asString().find(" 2 | ") == std::string::npos) return fails(m);
  CHECK(m["message"].asString().find("/tmp/") == std::string::npos);
  c.hang_up();
  CHECK(c.wait() == 0);

  Crix none({"--stdio", "--model=/no/such/model"});
  none.send(run_of("c", "int f(int n) { return n; }", "n = 1"));
  m = none.next(END, 20);
  CHECK(m["stage"] == "model");
  return 0;
}

int test_options() {
  auto status = [](std::vector<std::string> args) {
    Crix c(std::move(args));
    c.hang_up();
    return c.wait();
  };
  CHECK(status({"--version"}) == 0 && status({"--help"}) == 0 );
  for (const std::vector<std::string> &bad : std::vector<std::vector<std::string>>{
           {"--nope"}, {"/no/such/answer.py"}, {"a.py", "b.py"}, {"--max-steps=0", "a.py"}, {"--max-steps=-1", "a.py"}, {"--max-steps=9x", "a.py"},
           {"--max-steps"}, {"--stdio", "a.py"}, {"--input=n = 1"},
           {"--serve", "--input=n = 1"}, {"--function=f"}, {"--allow-read=/no/such/file"}})
    CHECK(status(bad) == 1);
  return 0;
}

int test_c_runs() {
  Crix c({"--stdio"});
  auto run = [&](const std::string &code, const std::string &input) {
    c.send(run_of("c", code, input));
    return c.next(END);
  };
  Json::Value r = run("int f(int* nums, int numsSize) {\n    int s = 0;\n    for (int i = 0; i < numsSize; i++)\n        s += nums[i];\n    return s;\n}", "nums = []");
  if (!sensible(r) || r["answer"] != "0") return fails(r);
  r = run("struct ListNode* f(struct ListNode* head) {\n    if (!head)\n        return NULL;\n    return head->next;\n}", "head = []");
  if (!sensible(r)) return fails(r);
  // A crash ends the run where it happened; the steps up to there are kept.
  r = run("int f(int* nums, int numsSize) {\n    int* p = NULL;\n    int a = nums[0];\n    *p = a;\n    return a;\n}", "nums = [7]");
  if (!sensible(r) || r.isMember("answer") || r["ended"]["how"] != "crashed" || r["ended"]["line"] != 4) return fails(r);
  CHECK(r["steps"][r["steps"].size() - 1]["line"].asInt() == 4);
  // Two edits: one reached, one after the end.
  Json::Value m = run_of("c", "int f(int n) {\n    int a = 1;\n    int b = a + n;\n    return b;\n}", "n = 2");
  c.send(m);
  r = c.next(END);
  if (!sensible(r) || r["answer"] != "3") return fails(r);
  unsigned at = r["first"].asUInt();
  while (r["steps"][at - r["first"].asUInt()]["line"].asInt() != 3) ++at;
  auto edit = [](unsigned step, const char *name, const char *value) {
    Json::Value e;
    e["step"] = step;
    e["name"] = name;
    e["value"] = value;
    return e;
  };
  m["edits"].append(edit(at, "a", "10"));
  m["edits"].append(edit(900, "a", "5"));
  m["edits"].append(edit(at, "b", "f(3)"));   // not a plain value
  c.send(m);
  r = c.next(END);
  if (r["answer"] != "12" || r["edits"].size() != 3) return fails(r);
  int applied = 0;
  for (const Json::Value &e : r["edits"]) applied += e["applied"].asBool();
  CHECK(applied == 1 && r["edits"][0]["before"] == "1" && r["edits"][0]["after"] == "10");
  return 0;
}

// LeetCode 2747: four arguments, five structures, a sliding window over the rows of one.
const char *const COUNT_SERVERS = R"cpp(class Solution {
public:
    vector<int> countServers(int n, vector<vector<int>>& logs, int x, vector<int>& queries) {
        int len = queries.size();

        sort(logs.begin(), logs.end(), [](auto& a, auto& b) {
            return a[1] < b[1];
        });

        vector<pair<int, int>> q;

        for (int i = 0; i < len; i++) {
            q.push_back({queries[i], i});
        }

        sort(q.begin(), q.end());

        vector<int> ans(len, 0);
        vector<int> vec(n + 1, 0);

        int left = 0;
        int right = 0;
        int active = 0;

        for (int i = 0; i < len; i++) {
            int curr = q[i].first;
            int idx = q[i].second;

            while (right < logs.size() && logs[right][1] <= curr) {
                int server = logs[right][0];

                if (vec[server] == 0) {
                    active++;
                }

                vec[server]++;
                right++;
            }

            while (left < right && logs[left][1] < curr - x) {
                int server = logs[left][0];

                vec[server]--;

                if (vec[server] == 0) {
                    active--;
                }

                left++;
            }

            ans[idx] = n - active;
        }

        return ans;
    }
};
)cpp";

int test_cpp_run() {
  Crix c({"--stdio", "--max-steps=60"});
  c.send(run_of("cpp", "class Solution {\npublic:\n    int f(int n) {\n        return f(n + 1);\n    }\n};", "n = 0"));   // never ends: cut
  Json::Value r = c.next(END);
  if (!sensible(r) || r["steps"].size() > 60 || r.isMember("answer") || r["ended"]["how"] != "step limit") return fails(r);
  c.send(run_of("cpp", "class Solution {\npublic:\n    string f(string s, vector<string>& w) {\n        s += w[0];\n        return s;\n    }\n};", "s = \"\", w = [\"é\\\"\"]"));
  r = c.next(END);
  if (!sensible(r) || !r.isMember("answer") || r["answer"].asString().find("é") == std::string::npos) return fails(r);
  for (const Json::Value &s : r["steps"])   // strings are texts, without their insides
    for (const Json::Value &v : s["vars"]) CHECK(v["value"].asString().find("_M_") == std::string::npos);

  // Several structures at once: all are drawn, with every row marker and whole pairs.
  Crix many({"--stdio"});
  many.send(run_of("cpp", COUNT_SERVERS, "n = 3, logs = [[1,3],[2,6],[1,5]], x = 5, queries = [10,11]"));
  r = many.next(END);
  if (!sensible(r) || r["answer"] != "[1, 2]") return fails(r);
  std::set<std::string> drawn, rows;
  bool pairs = false;
  for (const Json::Value &s : r["steps"])
    for (const Json::Value &scene : s["scenes"]) {
      drawn.insert(scene["title"].asString());
      for (const Json::Value &m : scene["rowMarkers"]) {
        CHECK(scene["title"] == "logs" && m["at"].asInt() >= 0 && m["at"].asUInt() < scene["rows"].size());
        rows.insert(m["label"].asString());
      }
      if (scene["title"] == "q" && scene["cells"].size() == 2) pairs |= scene["cells"][0]["value"] == "(10, 0)" && scene["cells"][1]["value"] == "(11, 1)";
    }
  for (const char *name : {"logs", "queries", "q", "vec", "ans"}) CHECK(drawn.count(name));
  CHECK((rows == std::set<std::string>{"left", "right"}) && pairs);   // not i: it never indexes logs
  return 0;
}

int test_python_runs() {
  Crix c({"--stdio"});
  auto run = [&](const std::string &code, const std::string &input) {
    c.send(run_of("python", code, input));
    return c.next(END);
  };
  Json::Value r = run("class Solution:\n    def f(self, root: Optional[TreeNode]) -> int:\n        if not root:\n            return 0\n        return 1\n", "root = []");
  if (!sensible(r) || r["answer"] != "0") return fails(r);
  r = run("def f(s, xs):\n    print('hé \"x\"')\n    d = {}\n    for c in s:\n        d[c] = d.get(c, 0) + 1\n    return d\n", "s = \"aé\", xs = []");
  if (!sensible(r) || r["answer"].asString().find("'é': 1") == std::string::npos) return fails(r);
  r = run("def f(xs):\n    a = 1\n    return xs[5]\n", "xs = [1]");   // an exception
  if (!sensible(r) || r.isMember("answer")) return fails(r);
  r = run("def f(xs):\n    return xs[\n", "xs = [1]");   // does not even start
  if (r["stage"] != "compile" || r["message"].asString().find("line 2: SyntaxError") == std::string::npos) return fails(r);
  r = run("def f(xs):\n    return len(xs)\n", "xs = [1]");   // and the engine still works
  if (!sensible(r) || r["answer"] != "1") return fails(r);
  return 0;
}

// One HTTP exchange with the server; everything it answers until it closes, or
// (for /events) until `until` is in it.
struct Http {
  int port = 0;
  crix::UniqueFd open_socket() const {
    crix::UniqueFd fd(socket(AF_INET, SOCK_STREAM, 0));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<uint16_t>(port));
    if (connect(fd.get(), reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) fd.reset();
    return fd;
  }
  static std::string read_until(int fd, const std::string &until, int seconds) {
    std::string out;
    const auto end = Clock::now() + std::chrono::seconds(seconds);
    while (until.empty() || out.find(until) == std::string::npos) {
      pollfd p = {fd, POLLIN, 0};
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
      if (left <= 0 || poll(&p, 1, static_cast<int>(left)) <= 0) break;
      char buf[65536];
      const ssize_t n = read(fd, buf, sizeof buf);
      if (n <= 0) break;
      out.append(buf, static_cast<size_t>(n));
    }
    return out;
  }
  std::string ask(const std::string &request) const {
    const crix::UniqueFd fd = open_socket();
    if (!fd) return "";
    for (size_t i = 0; i < request.size(); i += 40) {   // in pieces, as a slow client would
      if (write(fd.get(), request.data() + i, std::min<size_t>(40, request.size() - i)) < 0) break;
      usleep(1000);
    }
    return read_until(fd.get(), "", 10);
  }
};

int test_server() {
  Crix c({"--serve", "--stdio"});
  const Json::Value ready = c.next({"ready"}, 20);
  CHECK(ready["version"] == CRIX_VERSION);
  const std::string url = ready["url"].asString();
  if (url.empty() && !std::filesystem::exists(crix::exe_dir() + "/../ui/dist/index.html")) {
    std::cout << "  skipped the server: the page is not built\n";
    return 0;
  }
  if (url.empty()) return fails(ready);
  const size_t slash = url.find("/?token=");
  CHECK(url.rfind("http://127.0.0.1:", 0) == 0 && slash != std::string::npos);
  const std::string host = url.substr(7, slash - 7), token = url.substr(slash + 8);
  CHECK(token.size() >= 32);
  Http http{std::atoi(host.substr(host.find(':') + 1).c_str())};
  auto get = [&](const std::string &target, const std::string &h) { return http.ask("GET " + target + " HTTP/1.1\r\nHost: " + h + "\r\n\r\n"); };
  auto post = [&](const std::string &body, const std::string &t) {
    return http.ask("POST /message HTTP/1.1\r\nHost: " + host + "\r\nX-Crix-Token: " + t + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
  };
  auto is = [](const std::string &answer, const char *code) { return answer.rfind(std::string("HTTP/1.1 ") + code, 0) == 0; };
  CHECK(is(get("/?token=" + token, host), "200"));
  CHECK(is(get("/", host), "403") && is(get("/?token=", host), "403") && is(get("/?token=" + token + "x", host), "403"));
  CHECK(is(get("/?token=" + token, "evil.example"), "403"));   // another name for 127.0.0.1
  CHECK(is(get("/../etc/passwd?token=" + token, host), "404") && is(http.ask("\r\n\r\n"), "400"));
  CHECK(is(post("{}", token), "200") && is(post("{}", "wrong"), "403") && is(post("[", token), "400") && is(post("", token), "400"));
  CHECK(is(http.ask("POST /message?token=" + token + " HTTP/1.1\r\nHost: " + host + "\r\nContent-Length: 2\r\n\r\n{}"), "403"));
  crix::UniqueFd dropped = http.open_socket();   // a client that leaves in the middle
  CHECK(dropped && write(dropped.get(), "GET /", 5) == 5);
  dropped.reset();

  Json::Value show;
  show["type"] = "show";
  c.send(show);
  CHECK(c.next({"pages"}, 10)["open"].asInt() == 0);
  crix::UniqueFd page = http.open_socket();
  const std::string events = "GET /events?token=" + token + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n";
  CHECK(page && write(page.get(), events.data(), events.size()) > 0);
  CHECK(Http::read_until(page.get(), "\"hello\"", 10).find("\"editor\":true") != std::string::npos);
  c.send(show);
  CHECK(c.next({"pages"}, 10)["open"].asInt() == 1);
  // Page to editor and back.
  CHECK(is(post("{\"type\":\"step\",\"run\":0,\"step\":3,\"line\":2,\"text\":\"é\"}", token), "200"));
  CHECK(c.next({"step"}, 10)["text"] == "é");
  c.send(std::string("{\"type\":\"move\",\"by\":-1}"));
  CHECK(Http::read_until(page.get(), "\"move\"", 10).find("-1") != std::string::npos);
  CHECK(is(post("{\"type\":\"rerun\",\"input\":\"n = 1\"}", token), "409"));   // about no run
  const std::string refused = post(json_line(run_of("c", "int f(int n) { return n; }", "n = 1")), token);
  CHECK(is(refused, "409") && refused.find("The code comes from your editor.") != std::string::npos);
  CHECK(is(post("{\"type\":\"cancel\"}", token), "200"));

  // A run that is cancelled, one that is replaced by the next, and a rerun with another input.
  const Json::Value forever = run_of("c", "int f(int n) {\n    while (1)\n        n ^= 1;\n    return n;\n}", "n = 1");
  c.send(forever);
  CHECK(c.next({"stage"}, 20)["stage"] == "harness");
  CHECK(is(post("{\"type\":\"cancel\"}", token), "200"));
  CHECK(c.next(END, 20)["stage"] == "cancelled");
  c.send(forever);
  CHECK(c.next({"stage"}, 20)["stage"] == "harness");
  // An editor gets the result only if it asks for it.
  Json::Value twice = run_of("c", "int f(int n) {\n    int a = n * 2;\n    return a;\n}", "n = 3");
  c.send(twice);
  CHECK(Http::read_until(page.get(), "\"answer\":\"6\"", 20).find("\"answer\":\"6\"") != std::string::npos);
  twice["input"] = "n = 4";
  twice["result"] = true;
  c.send(twice);
  Json::Value r = c.next(END);
  if (r["type"] != "result" || r["answer"] != "8") return fails(r);
  CHECK(Http::read_until(page.get(), "\"answer\":\"8\"", 20).find("\"answer\":\"8\"") != std::string::npos);
  // A page that still shows older code can neither run nor move anything.
  const std::string number = r["run"].asString();
  CHECK(r["run"].asInt() == 4);
  CHECK(is(post("{\"type\":\"rerun\",\"run\":3,\"input\":\"n = 9\"}", token), "409"));
  CHECK(is(post("{\"type\":\"step\",\"run\":3,\"step\":1,\"line\":1}", token), "409"));
  CHECK(is(post("{\"type\":\"rerun\",\"run\":" + number + ",\"input\":\"n = -5\",\"code\":\"int f(int n) { return 666; }\"}", token), "200"));
  r = c.next(END);
  if (r["answer"] != "-10" || r["run"].asString() != number) return fails(r);   // the page cannot send code
  // Why does it fail? The page names the run, not the code. The search starts from the example,
  // not from what it found before; "not allowed" (strict) keeps to numbers like those.
  Json::Value division = run_of("c", "int f(int n) {\n    return 12 / (n - 1);\n}", "n = 3");
  division["result"] = true;
  c.send(division);
  r = c.next(END);
  if (r["answer"] != "6") return fails(r);
  const std::string search = "{\"type\":\"check\",\"run\":" + r["run"].asString();
  for (int k = 0; k < 2; ++k) {
    CHECK(is(post(search + "}", token), "200"));
    r = c.next(END);
    if (r["check"]["found"] != true || r["input"] != "n = 1" || r["check"]["example"] == true) return fails(r);
  }
  CHECK(is(post("{\"type\":\"check\",\"run\":" + number + "}", token), "409"));   // older code
  c.send(twice);
  if (r = c.next(END); r["answer"] != "8" || r.isMember("check")) return fails(r);
  CHECK(is(post("{\"type\":\"rerun\",\"run\":" + r["run"].asString() + ",\"input\":\"n = -5\"}", token), "200"));
  if (r = c.next(END); r["answer"] != "-10") return fails(r);
  page.reset();
  // A page that opens late gets the last result.
  crix::UniqueFd late = http.open_socket();
  CHECK(late && write(late.get(), events.data(), events.size()) > 0);
  CHECK(Http::read_until(late.get(), "\"answer\":\"-10\"", 20).find("\"answer\":\"-10\"") != std::string::npos);
  late.reset();
  c.hang_up();   // the editor leaves: so does crix
  CHECK(c.wait() == 0);
  return 0;
}

// No answer and no editor: the page sends the code.
int test_page_code() {
  Crix c({"--serve"});
  const std::string url = c.line("http://127.0.0.1:", 20);
  if (url.empty() && !std::filesystem::exists(crix::exe_dir() + "/../ui/dist/index.html")) {
    std::cout << "  skipped the page's code: the page is not built\n";
    return 0;
  }
  const size_t slash = url.find("/?token=");
  CHECK(slash != std::string::npos);
  const size_t scheme = url.find("http://") + 7;
  const std::string host = url.substr(scheme, slash - scheme), token = url.substr(slash + 8);
  Http http{std::atoi(host.substr(host.find(':') + 1).c_str())};
  auto post = [&](const std::string &body, const std::string &t) {
    return http.ask("POST /message HTTP/1.1\r\nHost: " + host + "\r\nX-Crix-Token: " + t + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
  };
  auto is = [](const std::string &answer, const char *code) { return answer.rfind(std::string("HTTP/1.1 ") + code, 0) == 0; };
  const std::string events = "GET /events?token=" + token + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n";
  auto open_page = [&] {
    crix::UniqueFd fd = http.open_socket();
    if (fd && write(fd.get(), events.data(), events.size()) < 0) fd.reset();
    return fd;
  };
  auto seen = [](const crix::UniqueFd &page, const std::string &text, int seconds = 60) {
    return Http::read_until(page.get(), text, seconds).find(text) != std::string::npos;
  };
  auto hello = [&] {
    const crix::UniqueFd page = open_page();
    const std::string all = Http::read_until(page.get(), "\n\n", 10);   // the hello is the first event
    const size_t at = all.find("data: ");
    Json::Value m;
    if (at != std::string::npos) parse_message(all.substr(at + 6, all.find('\n', at) - at - 6), m);
    return m;
  };
  Json::Value h = hello();
  if (h["type"] != "hello" || h["editor"].asBool() || h.isMember("answer")) return fails(h);

  const Json::Value forever = run_of("c", "int f(int n) {\n    while (1)\n        n ^= 1;\n    return n;\n}", "n = 1");
  CHECK(is(post(json_line(forever), "wrong"), "403"));
  CHECK(!hello().isMember("answer"));   // it was not taken
  const crix::UniqueFd page = open_page();
  CHECK(page);

  // Code that does not compile: the error arrives, and a new page still gets the code.
  const std::string broken = "int f(int n) {\n    return n +;\n}";
  CHECK(is(post(json_line(run_of("c", broken, "n = 1")), token), "200"));
  CHECK(seen(page, "\"stage\":\"compile\",\"type\":\"error\""));
  h = hello();
  if (h["answer"]["code"] != broken || h["answer"]["language"] != "c" || h["answer"]["input"] != "n = 1") return fails(h);
  CHECK(is(post("{\"type\":\"run\"}", token), "200") && seen(page, "there is no code", 20));

  // One run replaces another. The input may be in the code; fields the server does not know are dropped.
  CHECK(is(post(json_line(forever), token), "200") && seen(page, "\"stage\":\"harness\"", 20));
  Json::Value m = run_of("c", "// input: n = 4\nint f(int n) {\n    int a = n * 2;\n    return a;\n}", "");
  m["run"] = 77;
  CHECK(is(post(json_line(m), token), "200") && seen(page, "\"answer\":\"8\""));
  h = hello();
  if (h["answer"]["code"] != m["code"] || h["answer"].isMember("input") || h["answer"].isMember("run")) return fails(h);
  CHECK(is(post("{\"type\":\"rerun\",\"run\":3,\"input\":\"n = 9\"}", token), "409"));   // about the endless one
  CHECK(is(post("{\"type\":\"rerun\",\"run\":4,\"input\":\"n = -5\"}", token), "200") && seen(page, "\"answer\":\"-10\""));
  CHECK(hello()["answer"]["input"] == "n = -5");

  // Too long: an answer at once, not a wait for the rest.
  CHECK(is(http.ask("POST /message HTTP/1.1\r\nHost: " + host + "\r\nX-Crix-Token: " + token + "\r\nContent-Length: 2000000\r\n\r\n{"), "400"));
  c.signal(SIGTERM);
  CHECK(c.wait() == 0);
  return 0;
}

// Stopped while it writes the harness, asks the language server, compiles or
// traces: nothing may stay in /tmp or keep running (checked at the end, for all of these).
int test_stopped() {
  struct Case { const char *tool, *language, *code; };
  const Case cases[] = {
      {"lldb-dap", "c", "int f(int n) {\n    while (1)\n        n ^= 1;\n    return n;\n}"},
      {"rustc", "rust", "impl Solution {\n    pub fn f(n: i32) -> i32 {\n        let mut a = n;\n        loop { a ^= 1; }\n    }\n}"},
      {"debugpy", "python", "def f(n):\n    while True:\n        n ^= 1\n"}};
  const bool python = std::filesystem::exists(crix::exe_dir() + "/../.venv/bin/python");
  for (const Case &k : cases) {
    if (k.tool == std::string("debugpy") ? !python : !crix::program_exists(k.tool)) continue;
    for (const std::string stage : {"harness", "lsp", "compile", "trace"}) {
      if (stage == "lsp" && k.language == std::string("python")) continue;   // it has no such stage
      Crix c({"--stdio", "--max-steps=100000"});
      c.send(run_of(k.language, k.code, "n = 1"));
      for (Json::Value m; m["stage"] != stage;)
        if (m = c.next({"stage", "error"}); m["type"] != "stage") return fails(m);
      usleep(300000);
      c.signal(SIGTERM);
      CHECK(c.wait() == 0);
    }
  }
  // As the debugger starts the program: it did not hold it yet, and left it looping.
  for (const Case &k : cases) {
    if (k.language == std::string("rust") || (k.tool == std::string("debugpy") && !python)) continue;
    for (const int ms : {50, 100, 150, 200, 250}) {
      Crix c({"--stdio", "--max-steps=100000"});
      c.send(run_of(k.language, k.code, "n = 1"));
      for (Json::Value m; m["stage"] != "trace";)
        if (m = c.next({"stage", "error"}); m["type"] != "stage") return fails(m);
      usleep(ms * 1000);
      c.signal(SIGHUP);
      CHECK(c.wait() == 0);
    }
  }
#ifndef __APPLE__   // it has no setsid program
  // The terminal closes while crix has a page open: the debugger gets the signal too, and may end before crix looks for it.
  if (python) {
    crix::TempFile script = crix::TempFile::create("crix_test_", ".py");
    std::ofstream(script.path()) << "# input: n = 1\n" << cases[2].code;
    crix::Subprocess closed = crix::Subprocess::spawn({"setsid", crix::exe_dir() + "/crix", "--serve", "--max-steps=100000", script.path()}, true);
    CHECK(!closed.wait_for_exit(std::chrono::seconds(4)));
    kill(-closed.pid(), SIGHUP);
    CHECK(closed.wait_for_exit(std::chrono::seconds(10)));
  }
#endif
  return 0;
}

// An answer that tries to get out: what the sandbox is for.
int test_sandbox() {
  if (const std::string problem = crix::sandbox_problem(); !problem.empty()) {
    std::cout << "  skipped the sandbox: " << problem << "\n";
    return 0;
  }
  const bool python = std::filesystem::exists(crix::exe_dir() + "/../.venv/bin/python");
  crix::TempFile secret = crix::TempFile::create("crix_test_", ".txt");
  std::ofstream(secret.path()) << "SECRET";
  const std::string nap = "47." + std::to_string(getpid());   // finds the process again
  if (python) {
    Crix c({"--stdio"});
    c.send(run_of("python",
        "import os, socket, subprocess\n"
        "def attempt(what):\n"
        "    try:\n        return what()\n"
        "    except OSError as e:\n        return 'refused'\n"
        "def write(path):\n    open(path, 'w').close()\n    return 'written'\n"
        "def nap():\n    subprocess.Popen(['sleep', '" + nap + "'], start_new_session=True)\n    return 'started'\n"
        "if os.uname().sysname == 'Darwin':\n"   // services that start a program outside
        "    for command in (['launchctl', 'submit', '-l', 'crix.escape', '--', '/usr/bin/touch', '" + secret.path() + ".out'], ['open', '-a', 'Calculator']):\n"
        "        assert subprocess.call(command, stderr=subprocess.DEVNULL) != 0, command\n"
        "GOT = [attempt(lambda: open('" + secret.path() + "').read()),\n"
        "       attempt(lambda: write('" + crix::exe_dir() + "/crix_test_escape')),\n"
        "       attempt(lambda: write('/usr/crix_test_escape')),\n"
        "       attempt(lambda: str(socket.create_connection(('1.1.1.1', 53), 2))),\n"
        "       os.environ.get('CRIX_TEST_RUN', 'no variable'), str(len(os.listdir('" + std::string(std::getenv("HOME") ? std::getenv("HOME") : "/") + "/.ssh')) if os.path.isdir(os.path.expanduser('~/.ssh')) else 'no keys'),\n"
        "       nap()]\n"
        "def f(n):\n    got = '|'.join(GOT)\n    return got\n", "n = 1"));
    const Json::Value m = c.next({"result", "error"});
    if (m["type"] != "result") return fails(m);
#ifdef __APPLE__
    const char *expected = "refused|refused|refused|refused|no variable|no keys|started";
#else
    const char *expected = "refused|written|refused|refused|no variable|no keys|started";   // written to a folder that only looks like it
#endif
    if (m["answer"].asString().find(expected) == std::string::npos) return fails(m);
    CHECK(!std::filesystem::exists(crix::exe_dir() + "/crix_test_escape") && !std::filesystem::exists(secret.path() + ".out"));
    c.hang_up();
    CHECK(c.wait() == 0);
    usleep(300000);
    std::error_code ec;
    for (const auto &e : std::filesystem::directory_iterator("/proc", ec)) {
      std::string line;
      if (crix::read_text_file((e.path() / "cmdline").string(), line)) CHECK(line != std::string("sleep\0", 6) + nap + std::string(1, '\0'));
    }
  }
  {   // the compiler reads files too
    Crix c({"--stdio"});
    c.send(run_of("c", "#include \"" + secret.path() + "\"\nint f(int n) { return n; }", "n = 1"));
    const Json::Value m = c.next({"result", "error"});
    CHECK(m["stage"] == "compile" && m["message"].asString().find("SECRET") == std::string::npos);
    // More memory than there is for all of it: the answer ends, crix does not.
    if (crix::Subprocess::spawn({"systemd-run", "--user", "--scope", "--quiet", "true"}, true).wait() == 0) {
      Crix greedy({"--stdio"}, "CRIX_ADAPTER_MAX_MB=256");   // the sandbox allows 1024 more
      greedy.send(run_of("c", "#include <stdlib.h>\n#include <string.h>\nint f(int n) {\n    char *p = malloc(1600u << 20);\n    memset(p, 1, 1600u << 20);\n    return p[5];\n}", "n = 1"));
      const Json::Value g = greedy.next({"result", "error"});
      if (g["type"] != "result" || g["ended"]["how"] != "crashed") return fails(g);
      greedy.send(run_of("c", "int f(int n) {\n    return n + 1;\n}", "n = 1"));
      CHECK(greedy.next({"result", "error"})["answer"] == "2");
    }
  }
  {   // a file it may read
    std::ofstream(secret.path()) << "enum { K = 3 };\n";
    Crix c({"--stdio", "--allow-read=" + secret.path()});
    c.send(run_of("c", "#include \"" + secret.path() + "\"\nint f(int n) {\n    return n + K;\n}", "n = 1"));
    CHECK(c.next({"result", "error"})["answer"] == "4");
  }
  return 0;
}

std::set<std::string> temp_files() {
  std::set<std::string> out;
  for (const auto &e : std::filesystem::directory_iterator("/tmp")) {
    const std::string n = e.path().filename();
    for (const char *kind : {"crix_arena_", "crix_bin_", "crix_py_", "crix_lsp_", "crix_box_"})
      if (n.rfind(kind, 0) == 0) out.insert(n);
  }
  return out;
}

// What the tests started, by a variable in its environment. Linux only.
constexpr const char *MARK = "CRIX_TEST_RUN";
std::set<std::string> marked_processes() {
  std::set<std::string> out;
  const std::string mark = std::string(MARK) + "=" + std::to_string(getpid());
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator("/proc", ec)) {
    std::string environment, name;
    if (e.path().filename() == std::to_string(getpid()) || !crix::read_text_file((e.path() / "environ").string(), environment)) continue;
    if (environment.find(mark) == std::string::npos) continue;
    crix::read_text_file((e.path() / "comm").string(), name);
    out.insert(e.path().filename().string() + " " + name.substr(0, name.find('\n')));
  }
  return out;
}

}  // namespace

int run_app_tests() {
  signal(SIGPIPE, SIG_IGN);
  setenv(MARK, std::to_string(getpid()).c_str(), 1);
  const bool native = crix::program_exists("lldb-dap") && crix::program_exists("clang");
  const bool python = std::filesystem::exists(crix::exe_dir() + "/../.venv/bin/python");
  if (!native) std::cout << "  skipped C and C++: lldb-dap or clang is not installed\n";
  if (!python) std::cout << "  skipped Python: no .venv next to the build\n";
  const std::set<std::string> before = temp_files();
  std::vector<std::pair<const char *, int (*)()>> parts = {{"options", test_options}};
  if (native) parts.insert(parts.end(), {{"messages", test_messages}, {"C runs", test_c_runs}, {"C++ runs", test_cpp_run}, {"server", test_server}, {"code from the page", test_page_code}, {"stopped runs", test_stopped}});
  if (native) parts.push_back({"sandbox", test_sandbox});
  if (python) parts.push_back({"Python runs", test_python_runs});
  std::vector<std::future<int>> running;   // each waits for its own crix
  for (const auto &p : parts) running.push_back(std::async(std::launch::async, p.second));
  int failed = 0;
  for (size_t i = 0; i < parts.size(); ++i) {
    const bool bad = running[i].get() != 0;
    failed += bad;
    std::cout << "  " << parts[i].first << (bad ? ": FAILED\n" : ": ok\n");
  }
  std::set<std::string> alive = marked_processes();
  for (int i = 0; i < 20 && !alive.empty(); ++i) {
    usleep(100000);
    alive = marked_processes();
  }
  for (const std::string &p : alive) {
    std::cerr << "  still running: " << p << "\n";
    kill(std::atoi(p.c_str()), SIGKILL);
  }
  if (failed || !alive.empty()) return 1;
  // Nothing stays in /tmp. Other tests running now have files there too: theirs go away.
  std::set<std::string> left = temp_files();
  for (int i = 0; i < 60; ++i) {
    const std::set<std::string> now = temp_files();
    for (auto it = left.begin(); it != left.end();) it = before.count(*it) || !now.count(*it) ? left.erase(it) : std::next(it);
    if (left.empty()) break;
    usleep(500000);
  }
  for (const std::string &f : left) std::cerr << "  left behind: /tmp/" << f << "\n";
  CHECK(left.empty());
  return 0;
}
