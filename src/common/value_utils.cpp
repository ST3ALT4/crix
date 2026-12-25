#include "common/value_utils.h"
#include <climits>
#include <cstdlib>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <cctype>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unistd.h>

namespace crix {

std::string extract_hex_address(const std::string &raw) {
  size_t pos = 0;
  while ((pos = raw.find("0x", pos)) != std::string::npos) {
    size_t start = pos;
    size_t i = pos + 2;
    while (i < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i]))) {
      ++i;
    }
    if (i > pos + 2) {
      return raw.substr(start, i - start);
    }
    pos += 2;
  }
  return "";
}

bool is_null_address(const std::string &addr) {
  if (addr.empty() || addr == "0" || addr == "NULL" ||
      addr == "nullptr" || addr == "nil" || addr == "None") {
    return true;
  }
  if (addr.rfind("0x", 0) == 0 || addr.rfind("0X", 0) == 0) {
    for (size_t i = 2; i < addr.size(); ++i) {
      if (addr[i] != '0') return false;
    }
    return true;
  }
  return false;
}

bool has_dap_error(const std::string &val) {
  return val.find("error:") != std::string::npos ||
         val.find("read memory") != std::string::npos ||
         val.find("<unavailable>") != std::string::npos;
}

std::string bare_type_name(const std::string &type_name) {
  std::string r;
  r.reserve(type_name.size());
  for (char c : type_name.rfind("const ", 0) == 0 ? type_name.substr(6) : type_name) {
    if (c == '*' || c == '&' || c == ' ') continue;
    r += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  auto pos = r.rfind(':');
  if (pos != std::string::npos) r = r.substr(pos + 1);
  return r;
}

bool parse_strict_int64(const std::string &raw, int64_t &out) {
  if (raw.empty() || (raw[0] != '-' && !std::isdigit(static_cast<unsigned char>(raw[0])))) return false;   // stoll skips spaces
  try {
    size_t pos = 0;
    int64_t v = std::stoll(raw, &pos);
    if (pos == raw.size()) {
      out = v;
      return true;
    }
  } catch (...) {}
  return false;
}

std::string to_lower(std::string s) {
  for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string exe_path() {
  char buf[PATH_MAX];
#ifdef __APPLE__
  uint32_t size = sizeof buf;
  char real[PATH_MAX];
  return _NSGetExecutablePath(buf, &size) == 0 && realpath(buf, real) ? real : "";
#else
  const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf);
  return n > 0 ? std::string(buf, static_cast<size_t>(n)) : "";
#endif
}

std::string exe_dir() {
  const std::string p = exe_path();
  return p.substr(0, p.rfind('/'));
}

std::string path_basename(const std::string &path) {
  size_t idx = path.find_last_of("/\\");
  return (idx == std::string::npos) ? path : path.substr(idx + 1);
}

std::string json_escape(const std::string &s) {
  std::ostringstream o;
  for (char c : s) {
    switch (c) {
    case '"': o << "\\\""; break;
    case '\\': o << "\\\\"; break;
    case '\b': o << "\\b"; break;
    case '\f': o << "\\f"; break;
    case '\n': o << "\\n"; break;
    case '\r': o << "\\r"; break;
    case '\t': o << "\\t"; break;
    default:
      if ('\x00' <= c && c <= '\x1f') {
        o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
      } else {
        o << c;
      }
    }
  }
  return o.str();
}

bool read_text_file(const std::string &path, std::string &out) {
  std::ifstream f(path);
  if (!f.is_open()) return false;
  std::ostringstream text;
  text << f.rdbuf();
  out = text.str();
  return true;
}

} // namespace crix
