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
  if (src.find("public class Solution") != std::string::npos ||
      src.find("import java.util.") != std::string::npos ||
      (src.find("int[]") != std::string::npos && src.find("public ") != std::string::npos)) {
    return HarnessLanguage::JAVA;
  }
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
    case HarnessLanguage::JAVA:   return detect_dap_adapter("harness.java");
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
  out << "# CRIX Arena Harness — auto-generated (Python)\n"
      << "import json\n"
      << "from typing import List, Optional, Dict, Tuple, Set\n\n"
      << "class ListNode:\n"
      << "    def __init__(self, val=0, next=None):\n"
      << "        self.val = val\n"
      << "        self.next = next\n\n"
      << "class TreeNode:\n"
      << "    def __init__(self, val=0, left=None, right=None):\n"
      << "        self.val = val\n"
      << "        self.left = left\n"
      << "        self.right = right\n\n";
  if (spec.function_body.find("class Solution") != std::string::npos) {
    out << spec.function_body << "\n\n";
  } else {
    out << "class Solution:\n";
    std::istringstream ss(spec.function_body);
    std::string line;
    while (std::getline(ss, line)) {
      out << "    " << line << "\n";
    }
    out << "\n";
  }
  out << "if __name__ == \"__main__\":\n";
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
  out << "    print(\"__CRIX_OUTPUT__:\" + json.dumps(_result, default=str))\n";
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
  out << "// CRIX Arena Harness — auto-generated (Go)\npackage main\n\n"
      << "import (\n\t\"encoding/json\"\n\t\"fmt\"\n)\n\n"
      << "type ListNode struct {\n\tVal  int\n\tNext *ListNode\n}\n\n"
      << "type TreeNode struct {\n\tVal   int\n\tLeft  *TreeNode\n\tRight *TreeNode\n}\n\n";
  out << spec.function_body << "\n\n";
  out << "func main() {\n";
  for (const auto& inp : spec.inputs) {
    std::string val = inp.value;
    // Convert JSON-style "[2,7,11,15]" to Go slice literal "[]int{2,7,11,15}" if type is int[]
    if (!val.empty() && val.front() == '[' && val.back() == ']') {
      std::string inner = val.substr(1, val.size() - 2);
      if (inp.type.find("int[]") != std::string::npos || inp.type.find("[]int") != std::string::npos) {
        val = "[]int{" + inner + "}";
      }
    }
    out << "  " << inp.name << " := " << val << "\n";
  }
  out << "  _result := " << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ")\n";
  out << "  _b, _ := json.Marshal(_result)\n";
  out << "  fmt.Println(\"__CRIX_OUTPUT__:\" + string(_b))\n";
  out << "}\n";
  return out.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Java harness
// ─────────────────────────────────────────────────────────────────────────────
static std::string build_java_harness(const HarnessSpec& spec) {
  std::ostringstream out;
  out << "// CRIX Arena Harness — auto-generated (Java)\n"
      << "import java.util.*;\n\n"
      << "class ListNode {\n"
      << "    int val;\n    ListNode next;\n"
      << "    ListNode() {}\n    ListNode(int val) { this.val = val; }\n"
      << "    ListNode(int val, ListNode next) { this.val = val; this.next = next; }\n"
      << "}\n\n"
      << "class TreeNode {\n"
      << "    int val;\n    TreeNode left;\n    TreeNode right;\n"
      << "    TreeNode() {}\n    TreeNode(int val) { this.val = val; }\n"
      << "    TreeNode(int val, TreeNode left, TreeNode right) { this.val = val; this.left = left; this.right = right; }\n"
      << "}\n\n";
  if (spec.function_body.find("class Solution") != std::string::npos) {
    // Strip 'public ' from 'public class Solution' so it can coexist with public class Main
    std::string body = spec.function_body;
    size_t pos = body.find("public class Solution");
    if (pos != std::string::npos) {
      body.replace(pos, 21, "class Solution");
    }
    out << body << "\n\n";
  } else {
    out << "class Solution {\n" << spec.function_body << "\n}\n\n";
  }
  out << "public class Main {\n"
      << "    public static void main(String[] args) {\n"
      << "        Solution sol = new Solution();\n";
  for (const auto& inp : spec.inputs) {
    std::string jtype = inp.type.empty() ? "int" : inp.type;
    std::string val = inp.value;
    if (jtype == "string" || jtype == "String") jtype = "String";
    if (!val.empty() && val.front() == '[' && val.back() == ']') {
      val.front() = '{';
      val.back()  = '}';
      val = "new " + jtype + val;
    }
    out << "        " << jtype << " " << inp.name << " = " << val << ";\n";
  }
  out << "        Object _result = sol." << spec.function_name << "(";
  bool first = true;
  for (const auto& inp : spec.inputs) {
    if (!first) out << ", ";
    first = false;
    out << inp.name;
  }
  out << ");\n"
      << "        if (_result instanceof int[]) {\n"
      << "            System.out.println(\"__CRIX_OUTPUT__:\" + Arrays.toString((int[]) _result).replace(\" \", \"\"));\n"
      << "        } else {\n"
      << "            System.out.println(\"__CRIX_OUTPUT__:\" + String.valueOf(_result));\n"
      << "        }\n"
      << "    }\n"
      << "}\n";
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
    case HarnessLanguage::GO:     source = build_go_harness(spec);     ext = ".go";   break;
    case HarnessLanguage::JAVA:   source = build_java_harness(spec);   ext = ".java"; break;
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
