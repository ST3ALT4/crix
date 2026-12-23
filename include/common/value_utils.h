#ifndef CRIX_VALUE_UTILS_H
#define CRIX_VALUE_UTILS_H

#include <cstdint>
#include <string>

namespace crix {

// Extracts the first 0x<hex> memory address token from a debugger string.
std::string extract_hex_address(const std::string &raw);

// Returns true for empty, zero, NULL/nullptr/nil/None, or all-zero 0x0... addresses.
bool is_null_address(const std::string &addr);

// Returns true if a debugger value contains a memory read or evaluation error.
bool has_dap_error(const std::string &val);

// Normalizes a C/C++/Rust/Go type name to a bare lowercase identifier.
std::string bare_type_name(const std::string &type_name);

// Parses a full string strictly as a signed 64-bit integer.
bool parse_strict_int64(const std::string &raw, int64_t &out);

// Escapes `s` for embedding inside a JSON string literal (no surrounding quotes).
std::string json_escape(const std::string &s);

// Relation between two displayed values: "<", ">", "==" when both parse fully
// as numbers, otherwise "==" / "!=" by string equality.
std::string compare_relation(const std::string &a, const std::string &b);

// ASCII lower-case copy of `s`.
std::string to_lower(std::string s);

// Folder of the running program ("" if unknown): the model, the page and the
// Python environment are looked up from it, wherever crix was started.
std::string exe_dir();

// Final path component (after the last '/' or '\\').
std::string path_basename(const std::string &path);

} // namespace crix

#endif // CRIX_VALUE_UTILS_H
