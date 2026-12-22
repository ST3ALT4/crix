#ifndef CRIX_PROGRAM_GRAPH_H
#define CRIX_PROGRAM_GRAPH_H

// A program's static symbol graph, built from the live language server that
// crix already runs (no LSIF dump or indexer needed, so LeetCode answers get one
// too). Same shape as model/bert/lsif_graph.py's Program, so the model sees the
// same input in training (via crix-features) and at runtime:
//
//   symbols      name, LSP SymbolKind, definition position, full line range,
//                hover text, owner (documentSymbol parent), enclosing function
//   occurrences  every highlighted range of every symbol, in document order
//
// Sources per server:
//   documentSymbol         functions, types, fields (and locals for pyright)
//   semanticTokens/full    variable / parameter declarations, incl. locals that
//                          documentSymbol leaves out (clangd, gopls, rust-analyzer)
//   function signatures    parameters, for servers without semantic tokens
//                          (pyright); assumes name-first parameters as in Python
//   documentHighlight      occurrences of each symbol (gives symbol identity)
//   hover                  type text at each definition
// rust-analyzer and gopls get a throwaway Cargo project / go module holding a
// copy of the file, since they analyse nothing outside a project.
//
// Lines are 0-based and columns are byte offsets into the line.

#include <string>
#include <vector>

struct StepRecord;

struct ProgramGraph {
  struct Symbol {
    std::string name;
    int kind = 0;          // LSP SymbolKind (13 = Variable for declarations found via semantic tokens)
    bool param = false;    // a parameter declaration (semantic token type "parameter")
    int def_line = -1;     // definition position
    int def_col = -1;
    int full_start = -1;   // line range of the definition's full extent (-1: unknown)
    int full_end = -1;
    std::string hover;     // plain text, code fences removed
    int owner = -1;        // documentSymbol parent, else the enclosing function
    int function = -1;     // innermost enclosing function symbol
  };
  struct Occurrence {
    int line = 0;
    int start = 0;
    int end = 0;
    int sym = -1;
    bool is_def = false;
  };

  std::string path;
  std::string language;    // LSP languageId; reporting only, never a model feature
  std::string source;
  std::vector<Symbol> symbols;
  std::vector<Occurrence> occurrences;

  bool empty() const { return symbols.empty(); }

  // The variable symbol a trace variable refers to: same name in the same
  // function (the latest declaration at or before `line`, 1-based as in
  // StepRecord), else a global of that name. Names shadowed by the debugger
  // ("i @ file.c:24") and qualified function names are normalized. -1 if none.
  int resolve(const std::string &function_name, const std::string &var_name, int line) const;

  // resolve() for a variable of a trace step. The debugger merges the caller
  // frame's locals into a step's variables, so the step's call stack is tried
  // innermost first (frame lines for callers).
  int resolve(const StepRecord &step, const std::string &var_name) const;

  // {"path", "language", "source", "symbols": [...], "occurrences": [[line, start, end, sym, is_def]]}
  std::string to_json() const;
};

struct ProgramGraphConfig {
  std::string server_cmd;         // empty = detect_lsp_server(path)
  int timeout_ms = 5000;          // per response
  int ready_timeout_ms = 30000;   // rust-analyzer: wait for the workspace to load
  bool verbose = false;
};

// Language server command for a file's language ("clangd", "pyright-langserver --stdio", ...).
std::string detect_lsp_server(const std::string &filepath);

// Runs the language server once over `path`. Returns an empty graph (and
// prints why with verbose) when the server is missing or fails.
ProgramGraph build_program_graph(const std::string &path, const ProgramGraphConfig &cfg = {});

#endif // CRIX_PROGRAM_GRAPH_H
