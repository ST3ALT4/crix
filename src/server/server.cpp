#include "server/server.h"
#include "common/subprocess.h"
#include "server/engine.h"

#include <arpa/inet.h>
#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <cstdlib>
#include <fstream>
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
  int fd = -1;
  std::string in, out;
  bool page = false;          // an open event stream
  bool close_after = false;   // once `out` is sent
};

std::string exe_path() {
  char p[PATH_MAX];
  const ssize_t n = readlink("/proc/self/exe", p, sizeof p);
  return n > 0 ? std::string(p, static_cast<size_t>(n)) : "crix";
}

// Built by ui/build.ts: one file, script and styles included.
std::string load_page() {
  const std::string exe = exe_path();
  std::vector<std::string> tries = {exe.substr(0, exe.rfind('/') + 1) + "../ui/dist/index.html", "ui/dist/index.html"};
  if (const char *dir = std::getenv("CRIX_UI_DIR"); dir && *dir) tries = {std::string(dir) + "/index.html"};
  for (const std::string &t : tries) {
    std::ifstream f(t);
    if (!f) continue;
    std::ostringstream text;
    text << f.rdbuf();
    return text.str();
  }
  return "";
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
       "connect-src 'self'; img-src data:; frame-ancestors 'none'\r\nConnection: close\r\n\r\n" << body;
  return o.str();
}

// Opens the address in the default browser, which outlives crix.
void open_in_browser(const std::string &url) {
#ifdef __APPLE__
  const char *opener = "open";
#else
  const char *opener = "xdg-open";
#endif
  const pid_t child = fork();
  if (child == 0) {
    if (fork() != 0) _exit(0);   // the browser's parent is init: nobody has to wait for it
    setsid();
    const int null_fd = open("/dev/null", O_RDWR);
    for (int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) dup2(null_fd, fd);
    execlp(opener, opener, url.c_str(), static_cast<char *>(nullptr));
    _exit(127);
  }
  if (child > 0) waitpid(child, nullptr, 0);
}

class Server {
public:
  explicit Server(const ServerConfig &cfg) : m_cfg(cfg) {}

  int run() {
    signal(SIGPIPE, SIG_IGN);
    for (int s : {SIGINT, SIGTERM, SIGHUP}) signal(s, [](int) { g_stop = 1; });   // stop the engine first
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
      to_editor(json_line(m));
    } else {
      std::cout << "CRIX is at " << url << "\nPress Ctrl+C to stop.\n" << std::flush;
      if (m_cfg.open) open_in_browser(url);
    }
    if (!m_cfg.first_run.empty()) {
      parse_message(m_cfg.first_run, m_run);
      start(m_cfg.first_run);
    }
    while (!g_stop && step()) {}
    stop_engine();
    return EXIT_SUCCESS;
  }

private:
  bool listen_local() {
    m_listen = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    if (m_listen < 0 || bind(m_listen, reinterpret_cast<sockaddr *>(&a), len) != 0 || listen(m_listen, 16) != 0 ||
        getsockname(m_listen, reinterpret_cast<sockaddr *>(&a), &len) != 0)
      return false;
    m_host = "127.0.0.1:" + std::to_string(ntohs(a.sin_port));
    return true;
  }

  // One round of the event loop. False when the editor has gone.
  bool step() {
    std::vector<pollfd> fds = {{m_listen, POLLIN, 0},
                               {m_cfg.editor ? STDIN_FILENO : -1, POLLIN, 0},
                               {m_engine.stdout_fd, POLLIN, 0}};
    for (const Client &c : m_clients)
      fds.push_back({c.fd, static_cast<short>(c.out.empty() ? POLLIN : POLLIN | POLLOUT), 0});
    // The timeout covers a signal that arrives just before poll().
    const int ready = poll(fds.data(), fds.size(), 1000);
    if (ready <= 0) return ready == 0 || errno == EINTR;

    size_t i = 3;
    for (Client &c : m_clients) {
      const short got = fds[i++].revents;
      if (got & (POLLIN | POLLHUP | POLLERR)) read_client(c);
      if (c.fd >= 0 && !c.out.empty()) write_client(c);
    }
    m_clients.remove_if([](const Client &c) { return c.fd < 0; });

    if (fds[2].revents) read_engine();
    if (fds[0].revents & POLLIN) {
      Client c;
      c.fd = accept4(m_listen, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
      if (c.fd >= 0) m_clients.push_back(std::move(c));
    }
    if (fds[1].revents) return read_editor();
    return true;
  }

  static void drop(Client &c) {
    close(c.fd);
    c.fd = -1;
  }

  void read_client(Client &c) {
    char chunk[16384];
    const ssize_t n = read(c.fd, chunk, sizeof chunk);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) return drop(c);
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
    const ssize_t n = write(c.fd, c.out.data(), c.out.size());
    if (n < 0 && errno != EAGAIN && errno != EINTR) return drop(c);
    if (n > 0) c.out.erase(0, static_cast<size_t>(n));
    if (c.out.empty() && c.close_after) drop(c);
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
      push(c, json_line(hello));
      if (!m_last.empty()) push(c, m_last);
      if (!m_last_step.empty()) push(c, m_last_step);
    } else if (r.method == "POST" && r.path == "/message") {
      Json::Value m;
      const bool ok = parse_message(r.body, m);
      if (ok) from_page(m);
      c.out = ok ? http_response("200 OK", "application/json", "{}")
                 : http_response("400 Bad Request", "text/plain", "not a JSON message\n");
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
      if (c.page && c.fd >= 0) push(c, line);
  }

  void to_editor(const std::string &line) {
    if (m_cfg.editor) std::cout << line << "\n" << std::flush;
  }

  void from_page(const Json::Value &m) {
    if (m["type"] == "step") {
      m_last_step = json_line(m);
      to_editor(m_last_step);
    } else if (m["type"] == "cancel") {
      cancel();
    } else if (m["type"] == "rerun") {
      rerun(m);
    }
  }

  // The page chooses the input and the edits, never the code.
  void rerun(const Json::Value &m) {
    if (!m_run.isObject()) return;
    Json::Value run = m_run;
    if (m["input"].isString() && !m["input"].asString().empty()) run["input"] = m["input"];
    run["edits"] = m["edits"].isArray() ? m["edits"] : Json::Value(Json::arrayValue);
    start(json_line(run));
  }

  void from_editor(const std::string &line) {
    Json::Value m;
    if (!parse_message(line, m)) {
      std::cerr << "[crix] not a JSON message on stdin\n";
      return;
    }
    if (m["type"] == "run") {
      m_run = m;
      start(json_line(m));
    } else if (m["type"] == "rerun") {   // from a page inside the editor
      rerun(m);
    } else if (m["type"] == "cancel") {
      cancel();
    } else if (m["type"] == "move") {
      const std::string move = json_line(m);   // not part of the state a new page gets
      for (Client &c : m_clients)
        if (c.page && c.fd >= 0) push(c, move);
    } else if (m["type"] == "show") {
      Json::Value out;
      out["type"] = "pages";
      int n = 0;
      for (const Client &c : m_clients) n += c.page && c.fd >= 0;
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

  void start(const std::string &run) {
    if (m_busy) stop_engine();   // the new run replaces it
    if (!m_engine.ok()) {
      std::vector<std::string> argv = {exe_path()};
      argv.insert(argv.end(), m_cfg.engine_args.begin(), m_cfg.engine_args.end());
      m_engine = crix::spawn_piped(argv);
    }
    const std::string line = run + "\n";
    size_t at = 0;
    while (m_engine.ok() && at < line.size()) {
      const ssize_t n = write(m_engine.stdin_fd, line.data() + at, line.size() - at);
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
    const ssize_t n = read(m_engine.stdout_fd, chunk, sizeof chunk);
    if (n < 0 && errno == EINTR) return;
    if (n <= 0) return engine_died();
    size_t from = m_engine_in.size();   // a result is megabytes: look for the newline in what is new
    m_engine_in.append(chunk, static_cast<size_t>(n));
    size_t nl;
    while ((nl = m_engine_in.find('\n', from)) != std::string::npos) {
      const std::string line = m_engine_in.substr(0, nl);
      m_engine_in.erase(0, nl + 1);
      from = 0;
      if (line.find("\"type\":\"stage\"") == std::string::npos) m_busy = false;   // result or error ends the run
      to_pages(line);
      to_editor(line);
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
    const std::string line = json_line(m);
    to_pages(line);
    to_editor(line);
  }

  void stop_engine() {
    if (m_engine.ok()) {
      kill(m_engine.pid, SIGTERM);   // it removes its temporary files
      for (int i = 0; i < 50; ++i) {
        if (waitpid(m_engine.pid, nullptr, WNOHANG) != 0) {
          m_engine.pid = -1;
          break;
        }
        usleep(5000);
      }
      crix::kill_and_reap(m_engine);
    }
    m_engine_in.clear();
    m_busy = false;
  }

  const ServerConfig &m_cfg;
  std::string m_html, m_token, m_host;
  int m_listen = -1;
  std::list<Client> m_clients;
  crix::PipedChild m_engine;
  Json::Value m_run;   // the last `run` from the editor or the command line
  bool m_busy = false;
  std::string m_engine_in, m_editor_in;
  std::string m_last, m_last_step;
};

}  // namespace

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
