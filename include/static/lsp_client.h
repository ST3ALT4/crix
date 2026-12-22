#ifndef CRIX_LSP_CLIENT_H
#define CRIX_LSP_CLIENT_H

// Minimal JSON-RPC client for a language server over stdio: spawn, initialize,
// send requests (pipelined), collect responses, shut down. Requests the server
// sends to the client (workspace/configuration, progress tokens, ...) are
// answered with null so servers that wait on them keep going.

#include "common/subprocess.h"

#include <json/json.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace crix {

std::string path_to_uri(const std::string &path);
bool read_text_file(const std::string &path, std::string &out);

class LspClient {
public:
  LspClient() = default;
  ~LspClient();
  LspClient(const LspClient &) = delete;
  LspClient &operator=(const LspClient &) = delete;

  // Spawns `server_cmd` (split on spaces) with `cwd` as working directory.
  bool start(const std::string &server_cmd, const std::string &cwd = "");

  // Sends a request and returns its id (-1 on write failure).
  int send(const std::string &method, const Json::Value &params);
  void notify(const std::string &method, const Json::Value &params);

  // Reads messages until the response to `id` arrives (true) or `timeout_ms`
  // passes without any message (false). Responses to other pending requests
  // are kept for later wait() calls; notifications go to on_notification.
  bool wait(int id, Json::Value &response, int timeout_ms);

  // Reads messages until `pred` accepts a notification (true) or `timeout_ms`
  // passes in total (false).
  bool wait_notification(const std::function<bool(const Json::Value &)> &pred, int timeout_ms);

  // shutdown + exit, then kills the process.
  void stop();

  bool running() const { return child_.ok(); }

private:
  bool read_message(Json::Value &msg, int timeout_ms);
  void handle(const Json::Value &msg);

  PipedChild child_;
  int next_id_ = 1;
  std::map<int, Json::Value> responses_;
  std::function<bool(const Json::Value &)> notification_pred_;
  bool notification_hit_ = false;
};

} // namespace crix

#endif // CRIX_LSP_CLIENT_H
