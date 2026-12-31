#pragma once
#include "common/temp_files.h"

#include <map>
#include <string>
#include <vector>

// Harnesses: wrap a pasted LeetCode-style answer (a `class Solution`, an
// `impl Solution`, or plain functions) in a runnable program that calls it with
// the example inputs ("nums = [2,7,11,15], target = 9").
//
// The entry function is the one whose parameter names best match the input
// names (or `function_name` when given). Parameter types come from its
// signature, so inputs need only a name and a value; values are JSON-like as on
// LeetCode: numbers, "strings", true/false, [arrays], and level-order trees /
// lists with null ("[3,9,20,null,null,15,7]"). Helpers the harness adds to
// build lists and trees are named crix_h_*; the tracer steps over them.

enum class HarnessLanguage { C, CPP, PYTHON, RUST, GO };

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
  // A program with its own main, as for Codeforces or CSES: it runs as it is, no
  // harness around it, and reads `stdin_text`. No function and no inputs then.
  bool                   program = false;
  std::string            stdin_text;
};

// The example as text: what a program reads, or "nums = [2,7,11,15], target = 9". And back.
std::string example_text(const HarnessSpec& answer);
void set_example(HarnessSpec& answer, const std::string& text);

// Decides whether the answer is a function or a program, and takes its example: `input` if
// it is given, else the "input:" or "stdin:" comment, else the inputs it has.
void choose_example(HarnessSpec& answer, const std::string& input);

struct GeneratedHarness {
  bool        success = false;
  std::string error;
  std::string source_path;   // a temporary file, or the requested path
  std::string function_name; // the entry function that was called
  crix::TempFile temp;       // the /tmp file, deleted with this; none at a requested path
};

// Harness source text; `function_name` receives the entry function. Empty
// result with `error` set on failure (no entry function, unsupported type, ...).
std::string build_harness_source(const HarnessSpec& spec, std::string& function_name, std::string& error);

// What a harness prints before the result.
constexpr const char *OUTPUT_MARK = "__CRIX_OUTPUT__:";

// One program for many inputs, to run and not to debug: `program 3` calls the function
// with inputs[3] and prints what it returns as JSON after OUTPUT_MARK. "" with `error` set on failure.
std::string build_batch_source(const HarnessSpec& spec, const std::vector<std::vector<TestInput>>& inputs, std::string& error);

// Writes the harness to `out_path`, or to a new temporary file when empty.
GeneratedHarness generate_harness(const HarnessSpec& spec, const std::string& out_path = "");

// File extension (".c", ".cpp", ".py", ".rs", ".go") for a language.
const char* harness_extension(HarnessLanguage lang);

// Language from a testcase's name for it ("c", "cpp"/"c++", "python"/"py",
// "rust"/"rs", "go"; case-insensitive). False if unknown.
bool harness_language_from_name(const std::string& name, HarnessLanguage& out);
// The same from a file's extension (.c, .cpp, .cc, .cxx, .py, .rs, .go).
bool harness_language_from_path(const std::string& path, HarnessLanguage& out);

// Reads a testcase file:
//   {"language", "function_name"?, "code", "inputs": [{"name", "value", "type"?}]}
// or, instead of "inputs", "example": "nums = [2,7,11,15], target = 9".
// Missing fields keep `spec`'s values. On failure returns false with `error` set.
bool load_harness_spec(const std::string& path, HarnessSpec& spec, std::string& error);

// Reads an answer: a testcase .json (as above), or a source file (.c, .cpp, .py,
// .rs, .go) whose inputs may stand in a comment line: "// input: nums = [2,7], target = 9".
// Keeps `spec`'s inputs when the file has none. False with `error` set on failure.
bool load_answer(const std::string& path, HarnessSpec& spec, std::string& error);

// Return type of each function defined in `code`, by name ("" where none is written).
std::map<std::string, std::string> function_return_types(const std::string& code, HarnessLanguage lang);

// "nums = [2,7,11,15], target = 9" -> inputs (LeetCode example input syntax).
std::vector<TestInput> parse_example_inputs(const std::string& text);

// The example input of a "// input: nums = [2,7], target = 9" (or "# input: ...")
// comment line in an answer, "" if there is none.
std::string example_in_comment(const std::string& code);

// What the example should give: a "// output: [0,1]" line. "" if there is none.
std::string expected_in_comment(const std::string& code);

// The lines after a "// stdin:" comment line (or "# stdin:") up to the end of the
// comment: what a program reads. "" if there is none.
std::string stdin_in_comment(const std::string& code);

// Whether the code runs by itself: it has a main or, in Python, statements outside
// functions and classes that do more than define a constant.
bool is_program(const std::string& code, HarnessLanguage lang);
