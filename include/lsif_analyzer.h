#ifndef LSIF_ANALYZER_H
#define LSIF_ANALYZER_H

#include "lsp_analyzer.h"
#include <string>

// Configuration for LSIF index ingestion
struct LsifConfig {
  std::string lsif_path;        // Path to the .lsif JSONL dump
  std::string target_file;      // Target source file to filter symbols for
};

// Analyzes an LSIF (.lsif) dump file for symbols associated with filepath.
// Returns a flat list of symbols (variables, parameters, functions, fields)
// compatible with annotate_trace() and VarScorer.
// On any error or if the file cannot be read, prints a diagnostic and returns an empty list.
SymbolList lsif_analyze(const std::string& filepath, const std::string& lsif_path);

// Auto-detect an adjacent LSIF file for the given source file.
// Checks:
// 1. <filepath>.lsif (e.g. tests/bubble_sort.c.lsif)
// 2. <stem>.lsif     (e.g. tests/bubble_sort.lsif)
// 3. <dir>/dump.lsif (e.g. tests/dump.lsif)
// 4. ./dump.lsif in current working directory
// Returns the path if found, or empty string otherwise.
std::string detect_lsif_file(const std::string& filepath);

#endif // LSIF_ANALYZER_H
