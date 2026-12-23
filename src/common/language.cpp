#include "common/language.h"
#include "common/subprocess.h"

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

const char *lsp_language_id(SourceLanguage lang) {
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
    case SourceLanguage::PYTHON:     return "pyright-langserver --stdio";
    case SourceLanguage::GO:         return "gopls";
    default:                         return "clangd";
  }
}

std::string default_dap_adapter(SourceLanguage lang) {
  switch (lang) {
    case SourceLanguage::PYTHON: return "debugpy";
    case SourceLanguage::GO:     return program_exists("dlv") ? "dlv-dap" : "lldb-dap";
    default:                     return "lldb-dap";
  }
}

} // namespace crix
