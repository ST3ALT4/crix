#include "runtime/answer_lines.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace {

std::vector<std::string> trimmed_lines(const std::string &text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const size_t a = line.find_first_not_of(" \t\r");
    out.push_back(a == std::string::npos ? "" : line.substr(a, line.find_last_not_of(" \t\r") - a + 1));
  }
  return out;
}

}  // namespace

AnswerLines::AnswerLines(const std::string &program, const std::string &answer) {
  const std::vector<std::string> p = trimmed_lines(program), a = trimmed_lines(answer);
  m_count = static_cast<int>(a.size());
  if (const auto it = std::search(p.begin(), p.end(), a.begin(), a.end()); !a.empty() && it != p.end()) m_before = static_cast<int>(it - p.begin());
}

int AnswerLines::line(int program_line) const {
  const int l = program_line - m_before;
  return found() && l >= 1 && l <= m_count ? l : 0;
}

std::string AnswerLines::text(std::string message, const std::string &path) const {
  size_t at = 0;
  while (!path.empty() && (at = message.find(path, at)) != std::string::npos) {
    size_t end = at + path.size();
    std::string with = "harness";
    if (end < message.size() && message[end] == ':') {
      size_t d = end + 1;
      while (d < message.size() && isdigit(static_cast<unsigned char>(message[d]))) ++d;
      if (d > end + 1 && d - end < 9) {
        const int l = line(std::atoi(message.c_str() + end + 1));
        if (l > 0) {
          with = "line " + std::to_string(l);
          end = d;
        }
      }
    }
    message.replace(at, end - at, with);
    at += with.size();
  }
  return message;
}

// The line numbers clang and rustc print beside the code: "   54 |     return best".
std::string AnswerLines::compiler_text(const std::string &message, const std::string &path) const {
  const std::string named = text(message, path);
  std::string out;
  std::istringstream in(named);
  for (std::string l; std::getline(in, l);) {
    const size_t d = l.find_first_not_of(' ');
    const size_t end = d == std::string::npos ? d : l.find_first_not_of("0123456789", d);
    if (end != std::string::npos && end > d && end - d < 9 && l.compare(end, 2, " |") == 0) {
      const int own = line(std::atoi(l.c_str() + d));
      const std::string number = own > 0 ? std::to_string(own) : "";   // the harness's own lines get none
      if (number.size() <= end) l.replace(0, end, std::string(end - number.size(), ' ') + number);
    }
    out += l + "\n";
  }
  if (!out.empty() && (named.empty() || named.back() != '\n')) out.pop_back();
  return out;
}
