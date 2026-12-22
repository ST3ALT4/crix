#include "common/language.h"
#include <cstdlib>

namespace crix {

namespace {
bool command_exists(const char *cmd) {
  std::string probe = std::string("command -v ") + cmd + " >/dev/null 2>&1";
  return std::system(probe.c_str()) == 0;
}
} // namespace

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
  if (ext == "java")                                              return SourceLanguage::JAVA;
  if (ext == "js"  || ext == "jsx")                               return SourceLanguage::JAVASCRIPT;
  if (ext == "ts"  || ext == "tsx")                               return SourceLanguage::TYPESCRIPT;
  return SourceLanguage::UNKNOWN;
}

const char *lsp_language_id(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::C:          return "c";
    case SourceLanguage::CPP:        return "cpp";
    case SourceLanguage::RUST:       return "rust";
    case SourceLanguage::GO:         return "go";
    case SourceLanguage::PYTHON:     return "python";
    case SourceLanguage::JAVA:       return "java";
    case SourceLanguage::JAVASCRIPT: return "javascript";
    case SourceLanguage::TYPESCRIPT: return "typescript";
    case SourceLanguage::UNKNOWN:    break;
  }
  return "plaintext";
}

const char *default_lsp_server(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::RUST:       return "rust-analyzer";
    case SourceLanguage::PYTHON:     return "pyright-langserver --stdio";
    case SourceLanguage::GO:         return "gopls";
    case SourceLanguage::JAVASCRIPT:
    case SourceLanguage::TYPESCRIPT: return "typescript-language-server --stdio";
    default:                         return "clangd";
  }
}

std::string default_dap_adapter(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::PYTHON: return "debugpy";
    case SourceLanguage::GO:     return command_exists("dlv") ? "dlv-dap" : "lldb-dap";
    case SourceLanguage::JAVA:   return "java-debug";
    default:                     return "lldb-dap";
  }
}

} // namespace crix
