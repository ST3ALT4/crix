#pragma once
#include <string>
#include <vector>

// Arena harnesses: wrap a pasted LeetCode-style answer (a `class Solution`, an
// `impl Solution`, or plain functions) in a runnable program that calls it with
// the example inputs ("nums = [2,7,11,15], target = 9").
//
// The entry function is the one whose parameter names best match the input
// names (or `function_name` when given). Parameter types come from its
// signature, so inputs need only a name and a value; values are JSON-like as on
// LeetCode: numbers, "strings", true/false, [arrays], and level-order trees /
// lists with null ("[3,9,20,null,null,15,7]"). Helpers the harness adds to
// build lists and trees are named crix_h_*; the tracer steps over them.

enum class HarnessLanguage { C, CPP, PYTHON, RUST, GO, JAVA };

// Auto-detect language from source text heuristics
HarnessLanguage detect_harness_language(const std::string& src);

struct TestInput {
  std::string name;    // e.g. "nums"
  std::string type;    // optional: used only when the signature has no type (unannotated Python)
  std::string value;   // e.g. "[2,7,11,15]", "9", "\"hello\""
};

struct HarnessSpec {
  HarnessLanguage        language      = HarnessLanguage::C;
  std::string            function_body; // the pasted answer
  std::string            function_name; // optional: entry function; empty = match by input names
  std::vector<TestInput> inputs;
};

struct GeneratedHarness {
  bool        success = false;
  std::string error;
  std::string source_path;   // /tmp/crix_arena_XXXX.c (or .cpp/.py/.rs/.go), or the requested path
  std::string function_name; // the entry function that was called
};

// Harness source text; `function_name` receives the entry function. Empty
// result with `error` set on failure (no entry function, unsupported type, ...).
std::string build_harness_source(const HarnessSpec& spec, std::string& function_name, std::string& error);

// Writes the harness to `out_path`, or to a fresh /tmp/crix_arena_* file when empty.
GeneratedHarness generate_harness(const HarnessSpec& spec, const std::string& out_path = "");

// File extension (".c", ".cpp", ".py", ".rs", ".go", ".java") for a language.
const char* harness_extension(HarnessLanguage lang);

// Language from an Arena spec name ("c", "cpp"/"c++", "python"/"py",
// "rust"/"rs", "go", "java"; case-insensitive). False if unknown.
bool harness_language_from_name(const std::string& name, HarnessLanguage& out);

// Reads an Arena testcase / spec file:
//   {"language", "function_name"?, "code", "inputs": [{"name", "value", "type"?}]}
// or, instead of "inputs", "example": "nums = [2,7,11,15], target = 9".
// Missing fields keep `spec`'s values. On failure returns false with `error` set.
bool load_harness_spec(const std::string& path, HarnessSpec& spec, std::string& error);

// "nums = [2,7,11,15], target = 9" -> inputs (LeetCode example input syntax).
std::vector<TestInput> parse_example_inputs(const std::string& text);
