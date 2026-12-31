#include "server/server.h"
#include "common/scoped_signals.h"
#include "common/subprocess.h"
#include "common/unique_fd.h"
#include "common/value_utils.h"
#include "server/engine.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <cstdlib>
#include <iostream>
#include <list>
#include <netinet/in.h>
#include <poll.h>
#include <random>
#include <signal.h>
#include <sstream>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr size_t MAX_REQUEST = 1 << 20;

volatile sig_atomic_t g_stop = 0;

struct Client {
  crix::UniqueFd fd;
  std::string in, out;
  bool page = false;          // an open event stream
  bool close_after = false;   // once `out` is sent
};

// Not passed on to children, and never waited for.
int prepared(int fd) {
  if (fd >= 0) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  }
  return fd;
}

// Built by ui/build.ts: one file, script and styles included.
std::string load_page() {
  std::string page;
  crix::read_text_file(page_path(), page);
  return page;
}

std::string random_token() {
  std::random_device rd;   // the kernel's generator
  std::string out;
  for (int i = 0; i < 32; ++i) out += "0123456789abcdef"[rd() & 15];
  return out;
}

std::string http_response(const char *status, const char *type, const std::string &body) {
  std::ostringstream o;
  o << "HTTP/1.1 " << status << "\r\nContent-Type: " << type << "\r\nContent-Length: " << body.size()
    << "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
    << "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
       "connect-src 'self'; img-src data:; font-src data:; frame-ancestors 'none'\r\nConnection: close\r\n\r\n" << body;
  return o.str();
}

// Opens the address in the default browser, which outlives crix.
void open_in_browser(const std::string &url) {
  std::vector<const char *> argv = {"xdg-open", url.c_str(), nullptr};
#ifdef __APPLE__
  argv[0] = "open";
#else
  if (std::getenv("WSL_DISTRO_NAME")) argv = {"rundll32.exe", "url.dll,FileProtocolHandler", url.c_str(), nullptr};   // Windows' own browser
#endif
  const pid_t child = fork();
  if (child == 0) {
    if (fork() != 0) _exit(0);   // the browser's parent is init: nobody has to wait for it
    setsid();
    const int null_fd = open("/dev/null", O_RDWR);
    for (int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) dup2(null_fd, fd);
    execvp(argv[0], const_cast<char *const *>(argv.data()));
    _exit(127);
  }
  if (child > 0) waitpid(child, nullptr, 0);
}

class Server {
public:
  explicit Server(const ServerConfig &cfg) : m_cfg(cfg) {}
  ~Server() { stop_engine(); }
  Server(const Server &) = delete;
  Server &operator=(const Server &) = delete;

  int run() {
    signal(SIGPIPE, SIG_IGN);
    const crix::ScopedSignals stopping({SIGINT, SIGTERM, SIGHUP}, [](int) { g_stop = 1; });   // stop the engine first
    m_exe = crix::exe_path();   // now: once crix is rebuilt, the link names a deleted file
    m_html = load_page();
    if (m_html.empty()) {
      std::cerr << "Error: the web page is not built. Install bun and rebuild, or run: cd ui && bun install && bun build.ts\n";
      return EXIT_FAILURE;
    }
    if (!listen_local()) {
      std::cerr << "Error: could not open a port on 127.0.0.1\n";
      return EXIT_FAILURE;
    }
    m_token = random_token();
    const std::string url = "http://" + m_host + "/?token=" + m_token;
    if (m_cfg.editor) {
      Json::Value m;
      m["type"] = "ready";
      m["url"] = url;
      m["version"] = CRIX_VERSION;
      to_editor(json_line(m));
    } else {
      std::cout << "CRIX is at " << url << "\nPress Ctrl+C to stop.\n" << std::flush;
      if (m_cfg.open) open_in_browser(url);
    }
    if (m_cfg.first_run.isObject()) new_code(m_cfg.first_run);
    while (!g_stop && step()) {}
    stop_engine();   // while a signal still only asks for it
    return EXIT_SUCCESS;
  }

private:
  bool listen_local() {
    m_listen.reset(prepared(socket(AF_INET, SOCK_STREAM, 0)));
    const int fd = m_listen.get();
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr *>(&a), len) != 0 || listen(fd, 16) != 0 ||
        getsockname(fd, reinterpret_cast<sockaddr *>(&a), &len) != 0)
      return false;
    m_host = "127.0.0.1:" + std::to_string(ntohs(a.sin_port));
    return true;
  }

  // One round of the event loop. False when the editor has gone.
  bool step() {
    std::vector<pollfd> fds = {{m_listen.get(), POLLIN, 0},
                               {m_cfg.editor ? STDIN_FILENO : -1, POLLIN, 0},
                               {m_engine.stdout_fd(), POLLIN, 0},
                               {m_editor_out.empty() ? -1 : STDOUT_FILENO, POLLOUT, 0}};
    for (const Client &c : m_clients)
      fds.push_back({c.fd.get(), static_cast<short>(c.out.empty() ? POLLIN : POLLIN | POLLOUT), 0});
    // The timeout covers a signal that arrives just before poll().
    const int ready = poll(fds.data(), fds.size(), 1000);
    if (ready <= 0) return ready == 0 || errno == EINTR;

    if (fds[3].revents) write_editor();
    size_t i = 4;
    for (Client &c : m_clients) {
      const short got = fds[i++].revents;
      if (got & (POLLIN | POLLHUP | POLLERR)) read_client(c);
      if (c.fd && !c.out.empty()) write_client(c);
    }
    m_clients.remove_if([](const Client &c) { return !c.fd; });

    if (fds[2].revents) read_engine();
    if (fds[0].revents & POLLIN) {
      Client c;
      c.fd.reset(prepared(accept(m_listen.get(), nullptr, nullptr)));
      if (c.fd) m_clients.push_back(std::move(c));
    }
    if (fds[1].revents) return read_editor();
    return true;
  }

  void read_client(Client &c) {
    char chunk[16384];
    const ssize_t n = read(c.fd.get(), chunk, sizeof chunk);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) return c.fd.reset();
    if (c.page || c.close_after) return;   // nothing more is expected
    c.in.append(chunk, static_cast<size_t>(n));
    HttpRequest r;
    const int got = parse_http_request(c.in, r);
    if (got < 0) {
      c.out = http_response("400 Bad Request", "text/plain", "bad request\n");
      c.close_after = true;
    } else if (got > 0) {
      answer(c, r);
    }
  }

  static void write_client(Client &c) {
    const ssize_t n = write(c.fd.get(), c.out.data(), c.out.size());
    if (n < 0 && errno != EAGAIN && errno != EINTR) return c.fd.reset();
    if (n > 0) c.out.erase(0, static_cast<size_t>(n));
    if (c.out.empty() && c.close_after) c.fd.reset();
  }

  void answer(Client &c, const HttpRequest &r) {
    c.close_after = true;
    // The Host check stops a foreign site whose name was pointed at 127.0.0.1.
    if (r.host != m_host || r.token != m_token) {
      c.out = http_response("403 Forbidden", "text/plain", "Open the address CRIX printed.\n");
    } else if (r.method == "GET" && r.path == "/") {
      c.out = http_response("200 OK", "text/html; charset=utf-8", m_html);
    } else if (r.method == "GET" && r.path == "/events") {
      c.close_after = false;
      c.page = true;
      c.out = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n\r\n";
      Json::Value hello;
      hello["type"] = "hello";
      hello["editor"] = m_cfg.editor;
      if (m_code.isObject()) hello["answer"] = joined(m_code, m_input);
      push(c, json_line(hello));
      if (!m_last.empty()) push(c, m_last);
      if (!m_last_step.empty()) push(c, m_last_step);
    } else if (r.method == "POST" && r.path == "/message") {
      Json::Value m;
      if (!parse_message(r.body, m)) {
        c.out = http_response("400 Bad Request", "text/plain", "not a JSON message\n");
      } else {
        const std::string refused = from_page(m);
        c.out = refused.empty() ? http_response("200 OK", "application/json", "{}")
                                : http_response("409 Conflict", "text/plain", refused);
      }
    } else {
      c.out = http_response("404 Not Found", "text/plain", "not found\n");
    }
  }

  static void push(Client &c, const std::string &line) { c.out += "data: " + line + "\n\n"; }

  // To every page; the last state is kept for pages that open later.
  void to_pages(const std::string &line) {
    m_last = line;
    m_last_step.clear();
    for (Client &c : m_clients)
      if (c.page && c.fd) push(c, line);
  }

  void to_editor(const std::string &line) {
    if (m_cfg.editor) m_editor_out += line + "\n";
  }

  // Only what fits: an editor that does not read must not hold up the page.
  void write_editor() {
    size_t at = 0;
    pollfd p = {STDOUT_FILENO, POLLOUT, 0};
    do {   // a pipe that is ready takes this much without blocking
      const ssize_t n = write(STDOUT_FILENO, m_editor_out.data() + at, std::min<size_t>(m_editor_out.size() - at, 4096));
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) {   // it has gone; stdin will tell
        at = m_editor_out.size();
        break;
      }
      at += static_cast<size_t>(n);
    } while (at < m_editor_out.size() && poll(&p, 1, 0) > 0);
    m_editor_out.erase(0, at);
  }

  // Whether a message is about the code CRIX has now, not about an older run a page still shows.
  bool is_current(const Json::Value &m) const { return m["run"].isUInt() && m["run"].asUInt() == m_run_number; }

  // The parts of a `run` or `check` message.
  static Json::Value fields(const Json::Value &m, std::initializer_list<const char *> keys) {
    Json::Value out(Json::objectValue);
    for (const char *key : keys)
      if (m.isMember(key) && !(m[key].isString() && m[key].asString().empty())) out[key] = m[key];
    return out;
  }
  static Json::Value code_of(const Json::Value &m) { return fields(m, {"language", "code", "function"}); }
  static Json::Value example_of(const Json::Value &m) {
    Json::Value out = fields(m, {"input"});
    if (m["stdin"].isString()) out["stdin"] = m["stdin"];   // may be empty
    return out;
  }
  static Json::Value options_of(const Json::Value &m) { return fields(m, {"reference", "generator", "expected", "any_order", "strict"}); }

  static Json::Value joined(Json::Value a, const Json::Value &b) {
    for (const std::string &key : b.getMemberNames()) a[key] = b[key];
    return a;
  }

  // Whether a message has an answer of its own. Others are about the one CRIX has.
  static bool brings_code(const Json::Value &m) { return m["type"] == "run" || (m["type"] == "check" && m["code"].isString()); }

  // Why it is refused; empty if it is not.
  std::string from_page(const Json::Value &m) {
    if (brings_code(m)) {
      if (m_cfg.editor) return "The code comes from your editor.\n";
      Json::Value run = joined(code_of(m), example_of(m));
      run["type"] = m["type"];
      new_code(joined(run, options_of(m)));
    } else if (m["type"] == "cancel") {
      cancel();
    } else if (m["type"] == "step" || m["type"] == "rerun" || m["type"] == "check") {
      if (!is_current(m)) return "The code has changed since this run.\n";
      if (m["type"] == "step") to_editor(m_last_step = json_line(m));
      else if (m["type"] == "rerun") rerun(m);
      else check_again(m);
    }
    return "";
  }

  // A `run`, or a `check`.
  void new_code(Json::Value message) {
    message["run"] = ++m_run_number;
    m_code = code_of(message);
    m_example = m_input = example_of(message);
    m_options = options_of(message);
    m_editor_wants_result = message["result"] == true;
    start(message);
  }

  // The code CRIX has, again.
  void same_code(const char *type, const Json::Value &example, const Json::Value &more) {
    Json::Value m = joined(joined(m_code, example), more);
    m["type"] = type;
    m["run"] = m_run_number;
    start(m);
  }

  // Searches for a failing input. Starts from the example, not from the input found last.
  void check_again(const Json::Value &m) {
    if (!m_code.isObject() || !is_current(m)) return;
    m_options = joined(m_options, options_of(m));
    same_code("check", m_example, m_options);
  }

  // With another input and edits.
  void rerun(const Json::Value &m) {
    if (!m_code.isObject() || !is_current(m)) return;
    if (const Json::Value given = example_of(m); !given.empty() && given != m_input) m_example = m_input = given;
    Json::Value more;
    more["edits"] = m["edits"].isArray() ? m["edits"] : Json::Value(Json::arrayValue);
    same_code("run", m_input, more);
  }

  void from_editor(const std::string &line) {
    Json::Value m;
    if (!parse_message(line, m)) {
      std::cerr << "[crix] not a JSON message on stdin\n";
      return;
    }
    if (brings_code(m)) {
      new_code(m);
    } else if (m["type"] == "check") {   // these from a page inside the editor
      check_again(m);
    } else if (m["type"] == "rerun") {
      rerun(m);
    } else if (m["type"] == "cancel") {
      cancel();
    } else if (m["type"] == "move") {
      const std::string move = json_line(m);   // not part of the state a new page gets
      for (Client &c : m_clients)
        if (c.page && c.fd) push(c, move);
    } else if (m["type"] == "page") {   // for an editor that shows it itself
      Json::Value out;
      out["type"] = "page";
      out["html"] = m_html;
      to_editor(json_line(out));
    } else if (m["type"] == "show") {
      Json::Value out;
      out["type"] = "pages";
      int n = 0;
      for (const Client &c : m_clients) n += c.page && c.fd;
      out["open"] = n;
      to_editor(json_line(out));
    }
  }

  bool read_editor() {
    char chunk[65536];
    const ssize_t n = read(STDIN_FILENO, chunk, sizeof chunk);
    if (n < 0 && errno == EINTR) return true;
    if (n <= 0) return false;
    m_editor_in.append(chunk, static_cast<size_t>(n));
    size_t nl;
    while ((nl = m_editor_in.find('\n')) != std::string::npos) {
      const std::string line = m_editor_in.substr(0, nl);
      m_editor_in.erase(0, nl + 1);
      if (!line.empty()) from_editor(line);
    }
    return true;
  }

  void start(const Json::Value &message) {
    if (m_busy) stop_engine();   // the new run replaces it
    if (!m_engine.ok()) {
      std::vector<std::string> argv = {m_exe};
      argv.insert(argv.end(), m_cfg.engine_args.begin(), m_cfg.engine_args.end());
      m_engine = crix::Subprocess::spawn(argv);
    }
    const std::string line = json_line(message) + "\n";
    size_t at = 0;
    while (m_engine.ok() && at < line.size()) {
      const ssize_t n = write(m_engine.stdin_fd(), line.data() + at, line.size() - at);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      at += static_cast<size_t>(n);
    }
    m_busy = true;
    if (at < line.size()) engine_died();
  }

  void cancel() {
    if (!m_busy) return;
    stop_engine();
    broadcast_error("cancelled", "Stopped.");
  }

  void read_engine() {
    char chunk[65536];
    const ssize_t n = read(m_engine.stdout_fd(), chunk, sizeof chunk);
    if (n < 0 && errno == EINTR) return;
    if (n <= 0) return engine_died();
    size_t from = m_engine_in.size();   // a result is megabytes: look for the newline in what is new
    m_engine_in.append(chunk, static_cast<size_t>(n));
    size_t nl;
    while ((nl = m_engine_in.find('\n', from)) != std::string::npos) {
      const std::string line = m_engine_in.substr(0, nl);
      m_engine_in.erase(0, nl + 1);
      from = 0;
      if (line.find("\"type\":\"stage\"") == std::string::npos) {
        m_busy = false;   // result or error ends the run
      } else if (Json::Value m; parse_message(line, m) && m["stage"] == "found") {
        m_input = example_of(m);
        continue;
      }
      to_pages(line);
      // Large, and most editors leave it to the page.
      if (line.find("\"type\":\"result\"") == std::string::npos || m_editor_wants_result) to_editor(line);
    }
  }

  void engine_died() {
    const bool busy = m_busy;
    stop_engine();
    if (busy) broadcast_error("engine", "CRIX stopped while tracing this answer.");
  }

  void broadcast_error(const char *stage, const std::string &text) {
    Json::Value m;
    m["type"] = "error";
    m["stage"] = stage;
    m["message"] = text;
    m["run"] = m_run_number;
    const std::string line = json_line(m);
    to_pages(line);
    to_editor(line);
  }

  void stop_engine() {
    m_engine.terminate(std::chrono::milliseconds(250));   // it removes its temporary files
    m_engine_in.clear();
    m_busy = false;
  }

  const ServerConfig &m_cfg;
  std::string m_exe, m_html, m_token, m_host;
  crix::UniqueFd m_listen;
  std::list<Client> m_clients;
  crix::Subprocess m_engine;
  // The answer CRIX has, from the editor, the command line or the page; null = none yet.
  Json::Value m_code;      // its language, code and function
  Json::Value m_example;   // the `input` or `stdin` it was given, by a rerun too
  Json::Value m_input;     // that of the last run: the example, or an input that a check found
  Json::Value m_options;   // of a check of it
  bool m_editor_wants_result = false;
  unsigned m_run_number = 0;   // its number; reruns and checks of it keep it
  bool m_busy = false;
  std::string m_engine_in, m_editor_in, m_editor_out;
  std::string m_last, m_last_step;
};

}  // namespace

std::string page_path() {
  const char *dir = std::getenv("CRIX_UI_DIR");
  return (dir && *dir ? dir : crix::exe_dir() + "/../ui/dist") + "/index.html";
}

int parse_http_request(std::string &buf, HttpRequest &out) {
  const size_t end = buf.find("\r\n\r\n");
  if (end == std::string::npos) return buf.size() > MAX_REQUEST ? -1 : 0;
  std::istringstream head(buf.substr(0, end));
  std::string line, target;
  std::getline(head, line);
  std::istringstream first(line);
  if (!(first >> out.method >> target)) return -1;
  size_t length = 0;
  while (std::getline(head, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t colon = line.find(':');
    if (colon == std::string::npos) return -1;
    const std::string key = line.substr(0, colon);
    const size_t v = line.find_first_not_of(" \t", colon + 1);
    const std::string value = v == std::string::npos ? "" : line.substr(v);
    if (strcasecmp(key.c_str(), "host") == 0) out.host = value;
    if (strcasecmp(key.c_str(), "x-crix-token") == 0) out.token = value;
    if (strcasecmp(key.c_str(), "content-length") == 0) {
      if (value.empty() || value.size() > 7 || value.find_first_not_of("0123456789") != std::string::npos) return -1;
      length = static_cast<size_t>(std::atoi(value.c_str()));
      if (length > MAX_REQUEST) return -1;
    }
  }
  if (buf.size() < end + 4 + length) return 0;
  const size_t q = target.find('?');
  out.path = target.substr(0, q);
  // Pages and event streams cannot send headers: their token is in the address.
  // Messages need the header, which another site's page cannot set.
  if (q != std::string::npos && out.method == "GET" && target.compare(q + 1, 6, "token=") == 0)
    out.token = target.substr(q + 7);
  out.body = buf.substr(end + 4, length);
  buf.erase(0, end + 4 + length);
  return 1;
}

int run_server(const ServerConfig &cfg) { return Server(cfg).run(); }
