#ifndef CRIX_PROGRAM_GRAPH_H
#define CRIX_PROGRAM_GRAPH_H

// The variables of a C, C++ or Rust program and where they are declared, from the
// live language server. The tracer uses it to know which locals have a value yet.
//
//   documentSymbol         functions, types, fields
//   semanticTokens/full    variable and parameter declarations, which
//                          documentSymbol leaves out inside functions
// rust-analyzer gets a throwaway Cargo project holding a copy of the file, since
// it analyses nothing outside a project.
//
// Lines are 0-based and columns are byte offsets into the line.

#include <string>
#include <vector>

struct ProgramGraph {
  struct Symbol {
    std::string name;
    int kind = 0;          // LSP SymbolKind (13 = Variable for declarations found via semantic tokens)
    bool param = false;    // a parameter declaration (semantic token type "parameter")
    int def_line = -1;     // definition position
    int def_col = -1;
    int full_start = -1;   // line range of the definition's full extent (-1: unknown)
    int full_end = -1;
    int function = -1;     // innermost enclosing function symbol
  };
  std::string source;
  std::vector<Symbol> symbols;

  bool empty() const { return symbols.empty(); }
};

struct ProgramGraphConfig {
  std::string server_cmd;         // empty = detect_lsp_server(path)
  int timeout_ms = 5000;          // per response
  int ready_timeout_ms = 30000;   // rust-analyzer: wait for the workspace to load
  bool verbose = false;
};

// Language server command for a file's language; "" for those that need none.
std::string detect_lsp_server(const std::string &filepath);

// Runs the language server once over `path`. Returns an empty graph (and
// prints why with verbose) when the server is missing or fails.
ProgramGraph build_program_graph(const std::string &path, const ProgramGraphConfig &cfg = {});

#endif // CRIX_PROGRAM_GRAPH_H
