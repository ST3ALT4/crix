#ifndef CRIX_TESTS_CRIX_PROCESS_H
#define CRIX_TESTS_CRIX_PROCESS_H

#include "common/sandbox.h"
#include "common/subprocess.h"
#include "common/value_utils.h"
#include "server/engine.h"

#include <chrono>
#include <iostream>
#include <optional>
#include <poll.h>
#include <set>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

// A running crix, spoken to in lines of JSON.
class Crix {
public:
  // `variable`: NAME=VALUE to add to its environment.
  explicit Crix(std::vector<std::string> args, const std::string &variable = "") {
    static const bool boxed = crix::sandbox_problem().empty();
    if (!boxed) args.push_back("--no-sandbox");
    args.insert(args.begin(), crix::exe_dir() + "/crix");
    if (!variable.empty()) args.insert(args.begin(), {"env", variable});
    m_child = crix::Subprocess::spawn(args, true);
  }

  void send(const std::string &line) {
    const std::string text = line + "\n";
    if (write(m_child.stdin_fd(), text.data(), text.size()) != static_cast<ssize_t>(text.size())) std::cerr << "  crix does not listen\n";
  }
  void send(const char *line) { send(std::string(line)); }
  void send(const Json::Value &m) { send(json_line(m)); }

  // The next message of one of these types; null when it ends or takes too long.
  Json::Value next(const std::set<std::string> &types, int seconds = 60) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    for (;;) {
      for (size_t nl; (nl = m_in.find('\n')) != std::string::npos;) {
        Json::Value m;
        const bool ok = parse_message(m_in.substr(0, nl), m);
        m_in.erase(0, nl + 1);
        if (!ok) return Json::Value();   // only messages may be printed
        if (types.count(m["type"].asString())) return m;
      }
      if (!read_more(until)) return Json::Value();
    }
  }

  // The first line of plain output with `text` in it, from `text` on; "" when it ends or takes too long.
  std::string line(const std::string &text, int seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    for (;;) {
      for (size_t nl; (nl = m_in.find('\n')) != std::string::npos;) {
        const std::string l = m_in.substr(0, nl);
        m_in.erase(0, nl + 1);
        if (const size_t at = l.find(text); at != std::string::npos) return l.substr(at);
      }
      if (!read_more(until)) return "";
    }
  }

  void hang_up() { m_child.close_stdin(); }
  void signal(int s) { kill(m_child.pid(), s); }
  // The exit status, -1 if it is still there after a while.
  int wait(std::chrono::milliseconds time = std::chrono::seconds(10)) {
    const std::optional<int> status = m_child.wait_for_exit(time);
    if (!status) return -1;
    return WIFEXITED(*status) ? WEXITSTATUS(*status) : 256;
  }

private:
  // False when it ends or `until` has passed.
  bool read_more(std::chrono::steady_clock::time_point until) {
    pollfd p = {m_child.stdout_fd(), POLLIN, 0};
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
    if (left <= 0 || poll(&p, 1, static_cast<int>(left)) <= 0) return false;
    char buf[65536];
    const ssize_t n = read(m_child.stdout_fd(), buf, sizeof buf);
    if (n <= 0) return false;
    m_in.append(buf, static_cast<size_t>(n));
    return true;
  }

  crix::Subprocess m_child;
  std::string m_in;
};

#endif // CRIX_TESTS_CRIX_PROCESS_H
