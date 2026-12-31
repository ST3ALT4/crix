#ifndef CRIX_SERVER_H
#define CRIX_SERVER_H

// `crix --serve`: the web page on 127.0.0.1, behind a random token. Runs go to
// a child `crix --stdio`, so a new run can replace one that is under way.

#include <json/json.h>

#include <string>
#include <vector>

struct ServerConfig {
  bool editor = false;                    // an editor sends messages on stdin and reads stdout; exit when it leaves
  bool open = false;                      // open the page in the browser
  std::vector<std::string> engine_args;   // arguments of the child crix
  Json::Value first_run;                  // `run` or `check` message to start with; null: the code comes from the page or the editor
};

int run_server(const ServerConfig &cfg);

// The web page, one file: in $CRIX_UI_DIR, else beside crix.
std::string page_path();

// Parts of an HTTP request the server uses.
struct HttpRequest {
  std::string method, path, token, host, body;
};
// 1 = parsed (and removed from `buf`), 0 = incomplete, -1 = not acceptable.
int parse_http_request(std::string &buf, HttpRequest &out);

#endif // CRIX_SERVER_H
