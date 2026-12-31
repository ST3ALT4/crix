#include "common/language.h"
#include "common/subprocess.h"
#include "common/value_utils.h"

namespace crix {

SourceLanguage language_from_path(const std::string &path) {
  auto dot = path.rfind('.');
  if (dot == std::string::npos) return SourceLanguage::UNKNOWN;
  const std::string ext = path.substr(dot + 1);
  if (ext == "c")                                                 return SourceLanguage::C;
  if (ext == "cpp" || ext == "cc" || ext == "cxx" ||
      ext == "h"   || ext == "hpp")                               return SourceLanguage::CPP;
  if (ext == "rs")                                                return SourceLanguage::RUST;
  if (ext == "go")                                                return SourceLanguage::GO;
  if (ext == "py")                                                return SourceLanguage::PYTHON;
  return SourceLanguage::UNKNOWN;
}

bool language_from_name(const std::string &name, SourceLanguage &out) {
  const std::string l = to_lower(name);
  if (l == "c")                          out = SourceLanguage::C;
  else if (l == "cpp" || l == "c++")     out = SourceLanguage::CPP;
  else if (l == "python" || l == "py")   out = SourceLanguage::PYTHON;
  else if (l == "rust" || l == "rs")     out = SourceLanguage::RUST;
  else if (l == "go")                    out = SourceLanguage::GO;
  else return false;
  return true;
}

const char *language_id(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::C:          return "c";
    case SourceLanguage::CPP:        return "cpp";
    case SourceLanguage::RUST:       return "rust";
    case SourceLanguage::GO:         return "go";
    case SourceLanguage::PYTHON:     return "python";
    case SourceLanguage::UNKNOWN:    break;
  }
  return "plaintext";
}

const char *default_lsp_server(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::RUST:       return "rust-analyzer";
    case SourceLanguage::PYTHON:
    case SourceLanguage::GO:         return "";
    default:                         return "clangd";
  }
}

std::string lldb_dap() {
#ifdef __APPLE__   // Xcode's tools have it, but not on $PATH
  if (!program_exists("lldb-dap")) {
    std::string path = Subprocess::spawn({"xcrun", "-f", "lldb-dap"}, true).read_all();
    while (!path.empty() && path.back() == '\n') path.pop_back();
    if (!path.empty()) return path;
  }
#endif
  return "lldb-dap";
}

std::string default_dap_adapter(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::PYTHON: return "debugpy";
    case SourceLanguage::GO:     return program_exists("dlv") ? "dlv-dap" : lldb_dap();
    default:                     return lldb_dap();
  }
}

} // namespace crix
