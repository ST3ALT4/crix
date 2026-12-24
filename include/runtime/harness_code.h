#pragma once
#include "runtime/harness_generator.h"

#include <json/json.h>

#include <string>
#include <vector>

// Reading a pasted answer without a compiler: its functions, their parameters
// and their types. Used by the harness generator only.
namespace crix::harness {

std::string trim(const std::string& s);
bool is_ident_char(char c);

// Comments and string/char literal contents replaced by spaces (same length), so
// scanning for declarations never matches inside them.
std::string blank_comments(const std::string& s, HarnessLanguage lang);

// Splits on `sep` at nesting depth 0 ((), [], {}, and <> except in "->"), outside "strings".
std::vector<std::string> split_top(const std::string& s, char sep);

// Lower case without underscores: "numsSize" and "nums_size" are the same name.
std::string normalize_name(const std::string& n);

// A type without const, mut, std::, struct and references.
std::string strip_type(std::string t);

// How often `w` occurs in `s`.
int count_of(const std::string& s, const std::string& w);

struct Param {
  std::string name;
  std::string type;  // declared type text, as written ("" when unannotated)
};

struct FuncSig {
  std::string name;
  std::string ret;
  std::vector<Param> params;
  bool method = false;   // Python: takes self
  size_t pos = 0;
};

std::vector<FuncSig> find_functions(const std::string& code, HarnessLanguage lang);

enum class Base { INT, LONG, DOUBLE, BOOL, CHAR, STRING, LIST, TREE, UNKNOWN };

struct VType {
  Base base = Base::UNKNOWN;
  int dims = 0;
};

Base scalar_base(const std::string& t);

// Canonical type of a declared parameter type (not C: see emit_c).
VType canonical(const std::string& declared, HarnessLanguage lang);

// Type from a TestInput.type ("int[]", "int[][]", "string", "ListNode", ...).
VType canonical_spec(const std::string& t);

// Type guessed from a value (unannotated Python).
VType infer_type(const Json::Value& v);

}  // namespace crix::harness
