#include "runtime/harness_generator.h"
#include "common/compiler_helper.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <sstream>
#include <unistd.h>

// ─────────────────────────────────────────────────────────────────────────────
// Language detection
// ─────────────────────────────────────────────────────────────────────────────
HarnessLanguage detect_harness_language(const std::string& src) {
  if (src.find("fn ") != std::string::npos &&
      src.find("let ") != std::string::npos) return HarnessLanguage::RUST;
  if (src.find("def ") != std::string::npos &&
      src.find("self") != std::string::npos) return HarnessLanguage::PYTHON;
  if (src.find("func ") != std::string::npos &&
      src.find("package") != std::string::npos) return HarnessLanguage::GO;
  if (src.find("class ") != std::string::npos &&
      (src.find("public ") != std::string::npos ||
       src.find("private ") != std::string::npos ||
       src.find("::") != std::string::npos)) return HarnessLanguage::CPP;
  if (src.find("class ") != std::string::npos ||
      src.find("template") != std::string::npos ||
      src.find("std::") != std::string::npos) return HarnessLanguage::CPP;
  return HarnessLanguage::C; // default
}

std::string adapter_for_language(HarnessLanguage lang) {
  switch (lang) {
    case HarnessLanguage::PYTHON: return detect_dap_adapter("harness.py");
    case HarnessLanguage::GO:     return detect_dap_adapter("harness.go");
    case HarnessLanguage::RUST:
    case HarnessLanguage::C:
    case HarnessLanguage::CPP:
    default:                      return "lldb-dap";
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Helpers: parse "[2,7,11,15]" array value into C/C++ initializer
// ─────────────────────────────────────────────────────────────────────────────
static std::string array_value_to_c_init(const std::string& val) {
  // "[2,7,11,15]" → "{2,7,11,15}"
  std::string s = val;
  if (!s.empty() && s.front() == '[') s.front() = '{';
  if (!s.empty() && s.back()  == ']') s.back()  = '}';
  return s;
}

static bool is_array_type(const std::string& type) {
  return type.find("[]") != std::string::npos ||
         type.find("*")  != std::string::npos;
}

// Count elements in a JSON-style array string "[a,b,c]"
static int count_array_elements(const std::string& val) {
  if (val.empty() || val == "[]" || val == "{}") return 0;
  int depth = 0, count = 1;
  for (char c : val) {
    if (c == '[' || c == '{') depth++;
    else if (c == ']' || c == '}') depth--;
    else if (c == ',' && depth == 1) count++;
  }
  return count;
}

// ─────────────────────────────────────────────────────────────────────────────
// C harness
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_c_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (C)\n";
  out << "#include <stdio.h>\n";
  out << "#include <stdlib.h>\n";
  out << "#include <string.h>\n\n";

  // User function
  out << "// ── User function ────────────────────────────────────────\n";
  out << spec.function_body << "\n\n";

  // main driver
  out << "// ── Test driver ──────────────────────────────────────────\n";
  out << "int main(void) {\n";

  for (const auto& inp : spec.inputs) {
    bool arr = is_array_type(inp.type);
    if (arr) {
      std::string base_type = inp.type;
      // Strip [] or * to get element type
      size_t bracket = base_type.find("[]");
      if (bracket != std::string::npos) base_type = base_type.substr(0, bracket);
      std::string star = base_type;
      size_t starpos = star.find("*");
      if (starpos != std::string::npos) star = star.substr(0, starpos);
      std::string elem_type = base_type.empty() ? "int" : base_type;
      std::string cinit = array_value_to_c_init(inp.value);
      int sz = count_array_elements(inp.value);
      out << "  " << elem_type << " " << inp.name << "[] = " << cinit << ";\n";
      out << "  int " << inp.name << "Size = " << sz << ";\n";
      (void)sz;
    } else {
      std::string type = inp.type.empty() ? "int" : inp.type;
      // Handle pointer types (like int* returnSize → int returnSize = 0)
      if (!type.empty() && type.back() == '*') {
        std::string base = type.substr(0, type.size() - 1);
        out << "  " << base << " " << inp.name << "_val = " << inp.value << ";\n";
        out << "  " << type << " " << inp.name << " = &" << inp.name << "_val;\n";
      } else {
        out << "  " << type << " " << inp.name << " = " << inp.value << ";\n";
      }
    }
  }

  // Call the function
  out << "\n  // Call user function\n";
  std::string ret = spec.return_type.empty() ? "void" : spec.return_type;
  if (ret == "void") {
    out << "  " << spec.function_name << "(";
  } else {
    out << "  " << ret << " _result = " << spec.function_name << "(";
  }

  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ");\n";

  if (ret != "void") {
    out << "  (void)_result;\n";
  }

  out << "  return 0;\n";
  out << "}\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// C++ harness — class Solution wrapper
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_cpp_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (C++)\n";
  out << "#include <iostream>\n";
  out << "#include <vector>\n";
  out << "#include <string>\n";
  out << "#include <unordered_map>\n\n";

  out << "class Solution {\npublic:\n";
  // Indent user function
  std::istringstream ss(spec.function_body);
  std::string line;
  while (std::getline(ss, line)) {
    out << "  " << line << "\n";
  }
  out << "};\n\n";

  out << "int main() {\n";
  out << "  Solution sol;\n";

  for (const auto& inp : spec.inputs) {
    bool arr = inp.type.find("[]") != std::string::npos ||
               inp.type.find("vector") != std::string::npos;
    if (arr) {
      std::string base = inp.type;
      size_t b = base.find("[]");
      if (b != std::string::npos) base = base.substr(0, b);
      if (base.empty()) base = "int";
      std::string cinit = array_value_to_c_init(inp.value);
      out << "  std::vector<" << base << "> " << inp.name << " = " << cinit << ";\n";
    } else {
      std::string type = inp.type.empty() ? "int" : inp.type;
      out << "  " << type << " " << inp.name << " = " << inp.value << ";\n";
    }
  }

  out << "\n  auto _result = sol." << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ");\n";
  out << "  (void)_result;\n";
  out << "  return 0;\n}\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Python harness — class Solution + __main__
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_python_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "# CRIX Arena Harness — auto-generated (Python)\n\n";
  out << "class Solution:\n";
  std::istringstream ss(spec.function_body);
  std::string line;
  while (std::getline(ss, line)) {
    out << "    " << line << "\n";
  }
  out << "\n\nif __name__ == \"__main__\":\n";
  out << "    sol = Solution()\n";
  for (const auto& inp : spec.inputs) {
    out << "    " << inp.name << " = " << inp.value << "\n";
  }
  out << "    _result = sol." << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ")\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Rust harness
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_rust_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (Rust)\n\n";
  out << spec.function_body << "\n\n";
  out << "fn main() {\n";
  for (const auto& inp : spec.inputs) {
    std::string type = inp.type.empty() ? "i32" : inp.type;
    out << "  let " << inp.name << ": " << type << " = " << inp.value << ";\n";
  }
  out << "  let _result = " << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ");\n";
  out << "}\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Go harness
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_go_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (Go)\npackage main\n\nimport \"fmt\"\n\n";
  out << spec.function_body << "\n\n";
  out << "func main() {\n";
  for (const auto& inp : spec.inputs) {
    std::string type = inp.type.empty() ? "int" : inp.type;
    out << "  " << inp.name << " := " << inp.value << "\n";
    (void)type;
  }
  out << "  _result := " << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ")\n";
  out << "  _ = _result\n";
  out << "  fmt.Println(\"CRIX Arena done\")\n";
  out << "}\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Main entry
// ─────────────────────────────────────────────────────────────────────────────
GeneratedHarness generate_harness(const HarnessSpec& spec) {
  GeneratedHarness result;

  if (spec.function_body.empty()) {
    result.error = "function_body is empty";
    return result;
  }
  if (spec.function_name.empty()) {
    result.error = "function_name is empty";
    return result;
  }

  // Build source text
  std::string source;
  const char* ext = ".c";
  switch (spec.language) {
    case HarnessLanguage::CPP:    source = build_cpp_harness(spec);    ext = ".cpp"; break;
    case HarnessLanguage::PYTHON: source = build_python_harness(spec); ext = ".py";  break;
    case HarnessLanguage::RUST:   source = build_rust_harness(spec);   ext = ".rs";  break;
    case HarnessLanguage::GO:     source = build_go_harness(spec);     ext = ".go";  break;
    default:                      source = build_c_harness(spec);      ext = ".c";   break;
  }

  // Write to temp file
  char tmpl[64];
  snprintf(tmpl, sizeof(tmpl), "/tmp/crix_arena_XXXXXX");
  int fd = mkstemp(tmpl);
  if (fd < 0) {
    result.error = "mkstemp failed";
    return result;
  }
  close(fd);

  // Rename with correct extension
  std::string path = std::string(tmpl) + ext;
  if (rename(tmpl, path.c_str()) != 0) {
    // fall back to no-extension temp file
    path = tmpl;
  }

  FILE* f = fopen(path.c_str(), "w");
  if (!f) {
    result.error = "Could not open " + path + " for writing";
    return result;
  }
  fwrite(source.data(), 1, source.size(), f);
  fclose(f);

  result.success     = true;
  result.source_path = path;
  return result;
}
