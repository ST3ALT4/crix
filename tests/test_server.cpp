// The messages of `crix --stdio` and the HTTP side of `crix --serve`.
#include "server/engine.h"
#include "server/server.h"

#include <iostream>

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "  check failed: " #cond " (line " << __LINE__ << ")\n"; \
      return 1;                                                            \
    }                                                                      \
  } while (0)

int run_server_tests() {
  {   // an answer survives the trip through a run message
    HarnessSpec a, b;
    a.language = HarnessLanguage::PYTHON;
    a.function_body = "def f(s):\n\treturn \"é\\n\"\n";
    a.inputs = parse_example_inputs("s = \"a, b = c\", n = [1,2]");
    const std::string line = run_message(a);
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
    CHECK(answer_line_offset("#include <x>\n\nint f() {\n  return 1;\n}\nint main() {}\n", "int f() {\n  return 1;\n}\n") == 2);
    CHECK(answer_line_offset("class Solution:\n    def f(self):\n        pass\n", "def f(self):\n    pass\n") == 1);
    CHECK(answer_line_offset("int main() {}\n", "int f();\n") == -1);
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
