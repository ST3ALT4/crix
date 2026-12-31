#pragma once
#include "runtime/harness_generator.h"

#include <json/json.h>

#include <map>
#include <set>
#include <string>
#include <vector>

// Reading a pasted answer without a compiler: its functions, their parameters
// and their types. Used by the harness generator only.
namespace crix::harness {

std::string trim(const std::string& s);
bool is_ident_char(char c);

// Comments and string/char literal contents replaced by spaces (same length), so
// scanning for declarations never matches inside them. `literals` = false keeps those.
std::string blank_comments(const std::string& s, crix::SourceLanguage lang, bool literals = true);

// Whether `w` occurs in `s` as a whole word.
bool contains_word(const std::string& s, const std::string& w);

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
  bool optional = false;   // it has a default value
};

struct FuncSig {
  std::string name;
  std::string ret;
  std::vector<Param> params;
  bool method = false;     // Python: takes self
  bool solution = false;   // directly in `class Solution` / `impl Solution`
  bool entry = false;      // LeetCode could call it: public there or, without a Solution, not inside anything
  size_t pos = 0, body = 0, end = 0;   // body: after the parameters; end: past its last character
};

std::vector<FuncSig> find_functions(const std::string& code, crix::SourceLanguage lang);

// Variables outside all functions that each function uses, itself or through the
// functions it calls. "" stands for a function that is not in the code by name (a lambda).
class GlobalNames {
public:
  GlobalNames() = default;
  GlobalNames(const std::string& code, crix::SourceLanguage lang);
  bool used_by(const std::string& function, const std::string& global) const;
  // Python only: names that statements outside functions and classes set.
  const std::vector<std::string>& set_at_top() const { return m_top; }

private:
  std::map<std::string, std::set<std::string>> m_words;
  std::vector<std::string> m_top;
};

// The first line inside each C++ lambda that is in a function and whose body has
// lines of its own, from 1.
std::vector<int> lambda_lines(const std::string& code);

enum class Base { INT, LONG, DOUBLE, BOOL, CHAR, STRING, LIST, TREE, UNKNOWN };

struct VType {
  Base base = Base::UNKNOWN;
  int dims = 0;
};

Base scalar_base(const std::string& t);

// Canonical type of a declared parameter type (not C: see emit_c).
VType canonical(const std::string& declared, crix::SourceLanguage lang);

// Type from a TestInput.type ("int[]", "int[][]", "string", "ListNode", ...).
VType canonical_spec(const std::string& t);

// Type guessed from a value (unannotated Python).
VType infer_type(const Json::Value& v);

}  // namespace crix::harness
