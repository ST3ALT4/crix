#ifndef CRIX_LANGUAGE_H
#define CRIX_LANGUAGE_H

#include <string>

namespace crix {

enum class SourceLanguage {
  UNKNOWN,
  C,
  CPP,
  RUST,
  GO,
  PYTHON,
};

// Classifies a source file by its extension (case-sensitive, like compilers).
SourceLanguage language_from_path(const std::string &path);

// Language from a name for it ("c", "cpp"/"c++", "python"/"py", "rust"/"rs", "go";
// case-insensitive). False if unknown.
bool language_from_name(const std::string &name, SourceLanguage &out);

// Its name in messages, also LSP's `languageId` ("plaintext" when unknown).
const char *language_id(SourceLanguage lang);

// Default LSP server command for a language (clangd when unknown).
const char *default_lsp_server(SourceLanguage lang);

// Default DAP adapter for a language (lldb-dap when unknown). Go prefers
// dlv-dap when `dlv` is on PATH.
std::string default_dap_adapter(SourceLanguage lang);
// lldb's debug adapter: a name on $PATH, or the path of Xcode's.
std::string lldb_dap();

} // namespace crix

#endif // CRIX_LANGUAGE_H
