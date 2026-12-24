// Answers whose result is known, or how they fail: tests/fixtures/answers.json,
// each run by the real `crix`. A new wrong result found in use belongs there.
#include "check.h"
#include "crix_process.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <thread>

namespace {

// What is wrong with the result, "" if nothing.
std::string wrong(const Json::Value &c, const Json::Value &r) {
  auto starts = [](const Json::Value &text, const Json::Value &with) { return text.asString().rfind(with.asString(), 0) == 0; };
  if (c.isMember("error")) return r["type"] == "error" && starts(r["message"], c["error"]) ? "" : "expected the error: " + c["error"].asString();
  if (r["type"] != "result") return "no result";
  if (c.isMember("ended")) {
    const Json::Value &e = r["ended"];
    if (e["how"] != c["ended"] || e["line"] != c["line"] || !starts(e["reason"], c["reason"]))
      return "expected the end: " + c["ended"].asString() + ", line " + c["line"].asString() + ", " + c["reason"].asString();
    return r.isMember("answer") ? "an answer from a run that did not finish" : "";
  }
  if (r.isMember("ended")) return "the run did not finish";
  if (r["answer"] != c["answer"]) return "expected the answer " + c["answer"].asString();
  if (c.isMember("returned")) {   // what each call gave back, where it can be read
    Json::Value all = Json::arrayValue;
    for (const Json::Value &s : r["steps"])
      if (s.isMember("returned")) all.append(s["returned"]);
    if (all != c["returned"]) return "expected the calls to give back " + json_line(c["returned"]) + ", not " + json_line(all);
  }
  if (c.isMember("calls")) {   // how often the answer's inner function was entered
    int calls = 0;
    size_t depth = 1;
    for (const Json::Value &s : r["steps"]) {
      calls += s["stack"].size() > depth;
      depth = s["stack"].size();
    }
    if (calls != c["calls"].asInt()) return "expected " + c["calls"].asString() + " calls, not " + std::to_string(calls);
  }
  return "";
}

bool can_run(const std::string &language) {
  if (language == "python") return crix::program_exists("python3");
  return crix::program_exists("lldb-dap") && crix::program_exists(language == "c" ? "clang" : language == "cpp" ? "clang++" : "rustc");
}

}  // namespace

int run_answers_tests() {
  std::ifstream in(std::string(CRIX_TEST_FIXTURE_DIR) + "/answers.json");
  std::stringstream text;
  text << in.rdbuf();
  Json::Value cases;
  CHECK(parse_message("{\"cases\":" + text.str() + "}", cases));
  const Json::Value &all = cases["cases"];
  CHECK(all.size() > 40);

  // Debuggers take their time: a few at once.
  std::atomic<Json::ArrayIndex> next{0};
  std::atomic<int> failed{0}, skipped{0};
  std::vector<std::thread> workers;
  for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u); ++i)
    workers.emplace_back([&] {
      for (Json::ArrayIndex k; (k = next++) < all.size();) {
        Json::Value c = all[k];
        if (!can_run(c["language"].asString())) {
          ++skipped;
          continue;
        }
        Crix crix({"--stdio"});
        Json::Value m;
        m["type"] = "run";
        m["language"] = c["language"];
        m["code"] = c["code"];
        crix.send(m);
        const Json::Value r = crix.next({"result", "error"});
        const std::string problem = wrong(c, r);
        if (problem.empty()) continue;
        ++failed;
        std::ostringstream out;
        out << "  " << c["name"].asString() << ": " << problem << "\n    got: " << json_line(r).substr(0, 400) << "\n";
        std::cerr << out.str();
      }
    });
  for (std::thread &w : workers) w.join();
  if (skipped) std::cout << "  skipped " << skipped << ": no compiler or debugger for them\n";
  std::cout << "  " << all.size() - static_cast<unsigned>(failed + skipped) << " of " << all.size() << " as expected\n";
  return failed ? 1 : 0;
}
