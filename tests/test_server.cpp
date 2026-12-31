// The messages of `crix --stdio` and the HTTP side of `crix --serve`.
#include "check.h"
#include "server/engine.h"
#include "server/server.h"

#include <iostream>

int run_server_tests() {
  {   // an answer survives the trip through a run message
    HarnessSpec a, b;
    a.language = crix::SourceLanguage::PYTHON;
    a.function_body = "def f(s):\n\treturn \"é\\n\"\n";
    a.inputs = parse_example_inputs("s = \"a, b = c\", n = [1,2]");
    const std::string line = json_line(run_message(a));
    CHECK(line.find('\n') == std::string::npos);
    Json::Value m;
    std::string err;
    CHECK(parse_message(line, m) && answer_from_message(m, b, err));
    CHECK(b.language == a.language && b.function_body == a.function_body);
    CHECK(b.inputs.size() == 2 && b.inputs[0].value == a.inputs[0].value && b.inputs[1].name == "n");
  }
  {   // the input comment is used when the message has no input; without either it is refused
    Json::Value m;
    HarnessSpec a;
    std::string err;
    m["language"] = "c";
    m["code"] = "// input: n = 3\nint f(int n) { return n; }\n";
    CHECK(answer_from_message(m, a, err) && a.inputs.size() == 1 && a.inputs[0].value == "3");
    m["code"] = "int f(int n) { return n; }\n";
    CHECK(!answer_from_message(m, a, err) && err.find("// input:") != std::string::npos);
    m["language"] = "cobol";
    CHECK(!answer_from_message(m, a, err));
    m["language"] = 3;   // wrong type: an error, not a crash
    CHECK(!answer_from_message(m, a, err));
    CHECK(!parse_message("[1]", m) && !parse_message("{", m) && !parse_message(std::string(500, '['), m));
  }
  {   // answer lines inside the harness, indented or not
    const AnswerLines plain("#include <x>\n\nint f() {\n  return 1;\n}\nint main() {}\n", "int f() {\n  return 1;\n}\n");
    CHECK(plain.found() && plain.line(2) == 0 && plain.line(3) == 1 && plain.line(5) == 3 && plain.line(6) == 0);
    CHECK(AnswerLines("class Solution:\n    def f(self):\n        pass\n", "def f(self):\n    pass\n").line(3) == 2);
    CHECK(!AnswerLines("int main() {}\n", "int f();\n").found() && AnswerLines("int main() {}\n", "int f();\n").line(1) == 0);
    CHECK(plain.text("at /t/a.c:4 and /t/a.c:9", "/t/a.c") == "at line 2 and harness:9");
    CHECK(plain.compiler_text("/t/a.c:4:3: error\n    4 |   return 1;\n", "/t/a.c") == "line 2:3: error\n    2 |   return 1;\n");
  }
  {   // a grid's row and column come from the code, not from the debugger's order; Rust chars are cleaned
    HarnessSpec a;
    a.function_body = "def sink(r, c):\n    grid[r + 1][c] = 0\n";
    TracePipelineResult res;
    res.entry_function = "sink";
    auto prim = [](const std::string &v) {
      RuntimeValue r;
      r.raw_value = v;
      return r;
    };
    RuntimeValue row, grid;
    row.kind = grid.kind = ValueKind::ARRAY;
    row.elements = {prim("0"), prim("U+0029 U+0029 U')'"), prim("0")};
    grid.elements = {row, row};
    StepRecord s;
    s.function_name = "sink";
    s.call_stack.resize(1);
    s.call_stack[0].name = "sink";
    s.variables = {{"c", prim("2")}, {"grid", grid}, {"r", prim("1")}};
    res.trace.steps = {s};
    RenderPlan p;
    p.vars = {{"c", Layout::SCALAR, Display::INDEX_MARKER, 1}, {"grid", Layout::GRID, Display::STRUCTURE},
              {"r", Layout::SCALAR, Display::INDEX_MARKER, 1}};
    p.primary = 1;
    res.plans = {p};
    const Json::Value scene = result_message(res, a, AnswerLines(a.function_body, a.function_body))["steps"][0]["scenes"][0];
    CHECK(scene["focusRow"].asInt() == 1 && scene["focusCol"].asInt() == 2 && scene["focusNames"][0] == "r");
    CHECK(scene["rows"].size() == 2 && scene["rows"][0].size() == 3 && scene["rows"][0][1] == "')'");
    CHECK(!scene.isMember("cells") && !scene.isMember("nodes") && !scene.isMember("edges"));
  }
  {   // what a call gave back and the answer reach the page; a dict keeps its keys
    HarnessSpec a;
    a.function_body = "def f(n):\n    return n\n";
    TracePipelineResult res;
    res.entry_function = "f";
    res.answer.raw_value = "[0, 1]";
    RuntimeValue zero, one, dict;
    zero.raw_value = "0";
    one.raw_value = "1";
    dict.kind = ValueKind::ARRAY;
    dict.type_name = "dict";
    dict.raw_value = "{2: 0, 'a, b': 1}";
    dict.elements = {zero, one};
    StepRecord s;
    s.function_name = "f";
    s.call_stack.resize(1);
    s.call_stack[0].name = "f";
    s.variables = {{"seen", dict}};
    s.return_value = "7";
    res.trace.steps = {s};
    RenderPlan p;
    p.vars = {{"seen", Layout::MAP_SET, Display::STRUCTURE}};
    p.primary = 0;
    res.plans = {p};
    const Json::Value m = result_message(res, a, AnswerLines(a.function_body, a.function_body));
    CHECK(m["answer"] == "[0, 1]" && m["steps"][0]["returned"] == "7");
    const Json::Value cells = m["steps"][0]["scenes"][0]["cells"];
    CHECK(cells.size() == 2 && cells[0]["value"] == "2: 0" && cells[1]["value"] == "'a, b': 1");
    auto types = function_return_types("bool even(int n) {\n  return n % 2 == 0;\n}\n", crix::SourceLanguage::CPP);
    CHECK(types["even"] == "bool");
  }
  {   // edits: only names and plain values reach the debugger
    Json::Value m;
    CHECK(parse_message(R"({"edits":[{"step":3,"name":"a","value":"7"},{"step":-1,"name":"a","value":"7"},{"step":1,"name":2,"value":"7"},4]})", m));
    const auto edits = edits_from_message(m);
    CHECK(edits.size() == 1 && edits[0].step_index == 3 && edits[0].var_name == "a" && edits[0].new_value == "7");
    CHECK(edits_from_message(Json::Value(Json::objectValue)).empty());
    for (const char *v : {"7", "-7", "2.5", "true", "None", "'a'", "'it\\'s'", "\"x y\""}) CHECK(valid_mid_run_edit({0, "nums[2]", v}));
    for (const char *v : {"", "f()", "7; x", "'a' + b", "__import__('os')", "'a", "[1]", "1\n2"}) CHECK(!valid_mid_run_edit({0, "x", v}));
    for (const char *n : {"", "a.b", "a[i]", "a[-1]", "a b", "`x", "a[1", "2a"}) CHECK(!valid_mid_run_edit({0, n, "7"}));
  }
  {   // requests arrive in pieces; tokens come from the address only for GET
    HttpRequest r;
    std::string buf = "GET /events?token=abc HTTP/1.1\r\nHost: 127.0.0.1:1\r\n";
    CHECK(parse_http_request(buf, r) == 0);
    buf += "\r\n";
    CHECK(parse_http_request(buf, r) == 1 && r.path == "/events" && r.token == "abc" && r.host == "127.0.0.1:1" && buf.empty());
    r = {};
    buf = "POST /message?token=abc HTTP/1.1\r\nContent-Length: 4\r\n\r\n{}";
    CHECK(parse_http_request(buf, r) == 0);
    buf += "  ";
    CHECK(parse_http_request(buf, r) == 1 && r.token.empty() && r.body == "{}  ");
    for (const char *bad : {"-1", "99999999999", "x"}) {
      buf = std::string("POST / HTTP/1.1\r\nContent-Length: ") + bad + "\r\n\r\n";
      CHECK(parse_http_request(buf, r) == -1);
    }
  }
  std::cout << "[Test] All Server tests passed successfully!\n";
  return 0;
}
