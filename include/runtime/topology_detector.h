#ifndef TOPOLOGY_DETECTOR_H
#define TOPOLOGY_DETECTOR_H

#include "common/trace_model.h"
#include <cstdint>
#include <string>
#include <vector>

// Universal Data Structure Topologies — covers the common DSA set
enum class DSATopology {
  GENERIC_SCALAR = 0,
  SEQUENCE_1D,       // Array, vector, sliding window, two-pointer
  GRID_2D,           // 2D array, matrix, DP table
  LINKED_LIST,       // Singly / doubly linked list
  BINARY_TREE,       // Binary tree, BST, binary heap
  GENERAL_TREE,      // N-ary tree (children[] field detected)
  GENERAL_GRAPH,     // Adjacency list / matrix
  RECURSION_TREE,    // Backtracking / call-stack state tree
  STACK,             // LIFO — single advancing top index or push/pop naming
  QUEUE,             // FIFO — front/rear/head/tail naming
  HASH_MAP,          // Key-value pairs — fields named key+value or map-like
};

struct TopologyNode {
  std::string id;            // Memory address, node index, or identifier
  std::string label;         // Display value / text
  std::string type;
  bool is_mutated = false;
  std::vector<std::string> pointer_labels; // Cursors pointing to this node (e.g. "head", "curr", "prev", "slow")
};

struct TopologyEdge {
  std::string from_id;
  std::string to_id;
  std::string label;         // e.g. "next", "prev", "left", "right"
  bool is_mutated = false;   // edge re-linked in active step
};

struct TopologyGraph {
  DSATopology topology = DSATopology::GENERIC_SCALAR;
  std::string description;   // Human-readable description
  std::vector<TopologyNode> nodes;
  std::vector<TopologyEdge> edges;

  // Topological layout metadata
  int grid_rows = 0;
  int grid_cols = 0;
  int64_t window_start = -1; // e.g. left / low
  int64_t window_end = -1;   // e.g. right / high
  int64_t focus_index = -1;  // e.g. mid / pivot
  int64_t compare_a = -1;    // active comparison pair index a
  int64_t compare_b = -1;    // active comparison pair index b

  // Heuristic complexity badge — filled by ComplexityEstimator
  std::string complexity_hint; // e.g. "O(n²)"
};

enum class VariableRole {
  PRIMARY_ROOT = 0,
  TRAVERSAL_CURSOR,
  INDEX_CURSOR,
  WINDOW_BOUND,
  SCRATCH_OR_ACCUM
};

struct VariableRoleResult {
  std::string name;
  DSATopology topology = DSATopology::GENERIC_SCALAR;
  VariableRole role = VariableRole::SCRATCH_OR_ACCUM;
  float topo_confidence = 0.0f;
  float role_confidence = 0.0f;
};

struct StepAnalysisResult {
  std::string primary_var;
  DSATopology primary_topology = DSATopology::GENERIC_SCALAR;
  std::vector<VariableRoleResult> variables;
};

class TopologyDetector {
public:
  // Analyze active execution step and trace history to discover DSA topology
  static TopologyGraph discover(const StepRecord &step,
                                const ExecutionTrace &trace,
                                const std::string &targetVarName);

  // Layout nodes and edges for the target variable according to specified/inferred topology
  static TopologyGraph buildGraph(const StepRecord &step,
                                  const ExecutionTrace &trace,
                                  const std::string &targetVarName,
                                  DSATopology topology,
                                  const StepAnalysisResult *analysis = nullptr);
};

#endif // TOPOLOGY_DETECTOR_H
