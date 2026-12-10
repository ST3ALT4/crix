#ifndef BEHAVIOR_ANALYZER_H
#define BEHAVIOR_ANALYZER_H

#include "common/trace_model.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>

enum class MutationAccessPattern {
  NONE,
  RANDOM,
  LIFO,          // Writes and reads concentrated at stack top index
  FIFO,          // Writes at tail index, reads at head index
  CONVERGING,    // Two indices moving inward toward each other
  STRIDED_2D     // Accesses with constant stride or nested array dimensions
};

struct PointerGraphMetrics {
  size_t node_count = 0;
  size_t edge_count = 0;
  int max_out_degree = 0;      // 1 = list, 2 = binary tree, >2 = general tree/graph
  int max_in_degree = 0;
  bool has_cycle = false;
  bool is_single_component = true;
};

struct BehavioralProfile {
  PointerGraphMetrics pointer_graph;
  MutationAccessPattern access_pattern = MutationAccessPattern::NONE;
  int self_referential_field_count = 0; // Number of fields of type T* inside struct T
  int call_stack_recursion_depth = 0;
  size_t collection_dimension = 0;      // 1 for 1D array, 2 for nested array
  size_t total_mutations = 0;
  size_t total_elements = 0;
};

struct VariableRoleProfile {
  std::string var_name;
  int is_composite = 0;
  int reachable_nodes = 0;
  int same_type_as_primary = 0;
  int addr_in_primary_subgraph = 0;
  int ptr_reassigned_steps = 0;
  int in_array_bounds = 0;
  int int_value_changes = 0;
  int monotonic_with_partner = 0;
  int step_persistence = 0;
  int mutation_ratio = 0;
};

class BehaviorAnalyzer {
public:
  // Analyzes pointer address graph and access behavior across execution steps
  static BehavioralProfile analyze(const StepRecord &step,
                                   const ExecutionTrace &trace,
                                   const std::string &varName);

  // Extracts zero-name relational and temporal role features for every variable in `step`
  static std::vector<VariableRoleProfile> analyze_roles(const StepRecord &step,
                                                        const ExecutionTrace &trace);

  // Helper to extract memory address (0x...) from string
  static std::string extract_address(const std::string &raw);
  static bool is_null_address(const std::string &addr);
};

#endif // BEHAVIOR_ANALYZER_H
