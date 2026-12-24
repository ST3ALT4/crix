#include "static/lsp_client.h"

#include <sys/select.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <sstream>

namespace crix {

std::string path_to_uri(const std::string &path) {
  // Percent-encode the characters that are illegal in local URI path segments.
  std::string out = "file://";
  for (unsigned char c : path) {
    if (c == ' ')      out += "%20";
    else if (c == '#') out += "%23";
    else if (c == '?') out += "%3F";
    else               out += static_cast<char>(c);
  }
  return out;
}

namespace {

// Reads exactly `n` bytes from fd, with a per-read timeout. Returns the number
// of bytes read; fewer than `n` means timeout, EOF or error.
size_t read_exact(int fd, char *buf, size_t n, int timeout_ms) {
  size_t total = 0;
  while (total < n) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (select(fd + 1, &rfds, nullptr, nullptr, &tv) <= 0) return total;
    ssize_t got = read(fd, buf + total, n - total);
    if (got <= 0) return total;
    total += static_cast<size_t>(got);
  }
  return total;
}

bool write_message(int fd, const Json::Value &msg) {
  Json::StreamWriterBuilder builder;
  builder["indentation"] = "";
  builder["commentStyle"] = "None";
  const std::string body = Json::writeString(builder, msg);
  const std::string frame = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  const char *ptr = frame.c_str();
  size_t remaining = frame.size();
  while (remaining > 0) {
    ssize_t n = write(fd, ptr, remaining);
    if (n <= 0) return false;
    ptr += n;
    remaining -= static_cast<size_t>(n);
  }
  return true;
}

int id_of(const Json::Value &msg) {
  const Json::Value &id = msg["id"];
  if (id.isInt()) return id.asInt();
  if (id.isString()) {
    try { return std::stoi(id.asString()); } catch (...) {}
  }
  return -1;
}

} // namespace

LspClient::~LspClient() { stop(); }

bool LspClient::start(const std::string &server_cmd, const std::string &cwd) {
  std::vector<std::string> argv;
  std::istringstream ss(server_cmd);
  for (std::string tok; ss >> tok;) argv.push_back(tok);
  if (argv.empty()) return false;
  child_ = Subprocess::spawn(argv, /*silence_stderr=*/true, cwd);
  return child_.ok();
}

int LspClient::send(const std::string &method, const Json::Value &params) {
  if (!child_.ok()) return -1;
  Json::Value msg;
  msg["jsonrpc"] = "2.0";
  msg["id"] = next_id_;
  msg["method"] = method;
  msg["params"] = params;
  if (!write_message(child_.stdin_fd(), msg)) return -1;
  return next_id_++;
}

void LspClient::notify(const std::string &method, const Json::Value &params) {
  if (!child_.ok()) return;
  Json::Value msg;
  msg["jsonrpc"] = "2.0";
  msg["method"] = method;
  msg["params"] = params;
  write_message(child_.stdin_fd(), msg);
}

bool LspClient::read_message(Json::Value &msg, int timeout_ms) {
  const int fd = child_.stdout_fd();
  int content_length = -1;
  while (true) {  // headers up to the blank line
    std::string line;
    char c;
    bool got_nl = false;
    while (read_exact(fd, &c, 1, timeout_ms) == 1) {
      if (c == '\n') { got_nl = true; break; }
      if (c != '\r') line += c;
    }
    if (!got_nl) return false;
    if (line.empty()) {
      if (content_length >= 0) break;
      return false;
    }
    const std::string CL = "Content-Length: ";
    if (line.rfind(CL, 0) == 0) {
      try { content_length = std::stoi(line.substr(CL.size())); } catch (...) {}
    }
  }
  if (content_length <= 0) return false;
  std::string body(static_cast<size_t>(content_length), '\0');
  if (read_exact(fd, body.data(), body.size(), timeout_ms) != body.size()) return false;
  Json::CharReaderBuilder builder;
  std::string errors;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  return reader->parse(body.data(), body.data() + body.size(), &msg, &errors);
}

void LspClient::handle(const Json::Value &msg) {
  const bool has_method = msg.isMember("method");
  if (msg.isMember("id") && !has_method) {           // response
    responses_[id_of(msg)] = msg;
  } else if (msg.isMember("id") && has_method) {     // server -> client request
    Json::Value reply;
    reply["jsonrpc"] = "2.0";
    reply["id"] = msg["id"];
    if (msg["method"].asString() == "workspace/configuration") {
      reply["result"] = Json::arrayValue;            // one null per requested item
      for (Json::ArrayIndex i = 0; i < msg["params"]["items"].size(); ++i) reply["result"].append(Json::nullValue);
    } else {
      reply["result"] = Json::nullValue;
    }
    write_message(child_.stdin_fd(), reply);
  } else if (notification_pred_ && notification_pred_(msg)) {
    notification_hit_ = true;
  }
}

bool LspClient::wait(int id, Json::Value &response, int timeout_ms) {
  if (id < 0) return false;
  using clock = std::chrono::steady_clock;
  const auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    auto it = responses_.find(id);
    if (it != responses_.end()) {
      response = std::move(it->second);
      responses_.erase(it);
      return true;
    }
    Json::Value msg;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
    if (left <= 0 || !child_.ok() || !read_message(msg, static_cast<int>(left))) return false;
    handle(msg);
  }
}

bool LspClient::wait_notification(const std::function<bool(const Json::Value &)> &pred, int timeout_ms) {
  using clock = std::chrono::steady_clock;
  const auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);
  notification_pred_ = pred;
  notification_hit_ = false;
  while (!notification_hit_) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
    Json::Value msg;
    if (left <= 0 || !child_.ok() || !read_message(msg, static_cast<int>(left))) break;
    handle(msg);
  }
  notification_pred_ = nullptr;
  return notification_hit_;
}

void LspClient::stop() {
  if (!child_.ok()) return;
  send("shutdown", Json::nullValue);
  notify("exit", Json::nullValue);
  child_.kill();
  responses_.clear();
}

} // namespace crix
