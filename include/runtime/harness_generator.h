#pragma once
#include <string>
#include <vector>

enum class HarnessLanguage { C, CPP, PYTHON, RUST, GO, JAVA };

// Auto-detect language from source text heuristics
HarnessLanguage detect_harness_language(const std::string& src);
// Return DAP adapter path for a language
std::string adapter_for_language(HarnessLanguage lang);

struct TestInput {
  std::string name;    // e.g. "nums"
  std::string type;    // e.g. "int[]", "string", "int"
  std::string value;   // e.g. "[2,7,11,15]", "9", "\"hello\""
};

struct HarnessSpec {
  HarnessLanguage        language      = HarnessLanguage::C;
  std::string            function_body; // user-pasted function code (complete definition)
  std::string            function_name; // e.g. "twoSum"
  std::string            return_type;   // e.g. "int*", "void", "bool"
  std::vector<TestInput> inputs;
};

struct GeneratedHarness {
  bool        success = false;
  std::string error;
  std::string source_path; // /tmp/crix_arena_XXXX.c (or .cpp/.py/.rs/.go)
};

GeneratedHarness generate_harness(const HarnessSpec& spec);
