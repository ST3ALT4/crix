#include "runtime/harness_generator.h"
#include <iostream>
#include <cassert>
#include <fstream>
#include <sstream>

int run_harness_gen_tests() {
  std::cout << "[Test] Running HarnessGenerator multi-language tests...\n";

  // Test 1: C harness
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::C;
    spec.function_name = "twoSum";
    spec.return_type = "int*";
    spec.function_body = "int* twoSum(int* nums, int numsSize, int target, int* returnSize) {\n"
                         "  int* res = malloc(2*sizeof(int));\n"
                         "  res[0]=0; res[1]=1; *returnSize=2; return res;\n"
                         "}";
    spec.inputs = {
      {"nums", "int[]", "[2, 7, 11, 15]"},
      {"numsSize", "int", "4"},
      {"target", "int", "9"},
      {"returnSize", "int*", "0"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    assert(!h.source_path.empty());
    std::cout << "  C harness generated: " << h.source_path << "\n";

    // Read and verify contents
    std::ifstream f(h.source_path);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    assert(s.find("int main(void)") != std::string::npos);
    assert(s.find("nums[] = {2, 7, 11, 15}") != std::string::npos);
    assert(s.find("twoSum(nums, numsSize, target, returnSize)") != std::string::npos);
  }

  // Test 2: C++ harness
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::CPP;
    spec.function_name = "twoSum";
    spec.return_type = "std::vector<int>";
    spec.function_body = "std::vector<int> twoSum(std::vector<int>& nums, int target) {\n"
                         "  return {0, 1};\n"
                         "}";
    spec.inputs = {
      {"nums", "vector<int>", "[2, 7, 11, 15]"},
      {"target", "int", "9"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    assert(!h.source_path.empty());
    std::cout << "  C++ harness generated: " << h.source_path << "\n";

    std::ifstream f(h.source_path);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    assert(s.find("class Solution") != std::string::npos);
    assert(s.find("sol.twoSum(nums, target)") != std::string::npos);
  }

  // Test 3: Python harness
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::PYTHON;
    spec.function_name = "twoSum";
    spec.function_body = "def twoSum(self, nums: list[int], target: int) -> list[int]:\n"
                         "    return [0, 1]";
    spec.inputs = {
      {"nums", "list", "[2, 7, 11, 15]"},
      {"target", "int", "9"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    std::cout << "  Python harness generated: " << h.source_path << "\n";

    std::ifstream f(h.source_path);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    assert(s.find("class Solution:") != std::string::npos);
    assert(s.find("sol.twoSum(nums, target)") != std::string::npos);
    assert(s.find("__CRIX_OUTPUT__:") != std::string::npos);
    assert(s.find("class ListNode:") != std::string::npos);
  }

  // Test 4: Rust harness
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::RUST;
    spec.function_name = "two_sum";
    spec.function_body = "fn two_sum(nums: &[i32], target: i32) -> Vec<i32> {\n"
                         "  vec![0, 1]\n"
                         "}";
    spec.inputs = {
      {"nums", "&[i32]", "&[2, 7, 11, 15]"},
      {"target", "i32", "9"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    std::cout << "  Rust harness generated: " << h.source_path << "\n";
  }

  // Test 5: Go harness
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::GO;
    spec.function_name = "twoSum";
    spec.function_body = "func twoSum(nums []int, target int) []int {\n"
                         "  return []int{0, 1}\n"
                         "}";
    spec.inputs = {
      {"nums", "[]int", "[]int{2, 7, 11, 15}"},
      {"target", "int", "9"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    std::cout << "  Go harness generated: " << h.source_path << "\n";
  }

  // Test 6: Java harness + language detection
  {
    std::string java_src =
        "public class Solution {\n"
        "  public int[] twoSum(int[] nums, int target) {\n"
        "    return new int[]{0, 1};\n"
        "  }\n"
        "}";
    assert(detect_harness_language(java_src) == HarnessLanguage::JAVA);

    HarnessSpec spec;
    spec.language = HarnessLanguage::JAVA;
    spec.function_name = "twoSum";
    spec.function_body = java_src;
    spec.inputs = {
      {"nums", "int[]", "[2,7,11,15]"},
      {"target", "int", "9"}
    };

    GeneratedHarness h = generate_harness(spec);
    assert(h.success);
    std::ifstream f(h.source_path);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    assert(s.find("public class Main") != std::string::npos);
    assert(s.find("sol.twoSum(nums, target)") != std::string::npos);
    assert(s.find("__CRIX_OUTPUT__:") != std::string::npos);
    std::cout << "  Java harness generated: " << h.source_path << "\n";
  }

  std::cout << "[Test] All HarnessGenerator tests passed successfully!\n";
  return 0;
}
