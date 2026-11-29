#ifndef GRAPH_SNAPSHOT_H
#define GRAPH_SNAPSHOT_H

#include <string>
#include <vector>

struct SnapshotNode {
  std::string id;                          // Memory address (e.g. "0x555555559010") or array index ("[0]")
  std::string value;                       // Formatted value/payload (e.g. "10", "val=10")
  std::string type_name;                   // Struct / primitive type name
  bool is_new = false;                     // Newly allocated/observed in this step
  bool is_modified = false;                // Value altered in this step
  std::vector<std::string> pointer_labels; // Attached cursors/pointers (e.g. "head", "curr", "new_node")
};

struct SnapshotEdge {
  std::string from_id;
  std::string to_id;
  std::string label;                       // e.g. "next", "left", "right"
  bool is_modified = false;                // Edge redirected in this step
};

struct TrackedVariableValue {
  std::string name;                        // e.g. "i", "curr"
  std::string value;                       // e.g. "0", "0x555555559030"
  std::string role;                        // e.g. "cursor", "index"
};

struct GraphSnapshot {
  std::string structure_name;
  std::string topology;                    // "list", "tree", "array", "grid", "graph"
  std::vector<SnapshotNode>         nodes;
  std::vector<SnapshotEdge>         edges;
  std::vector<TrackedVariableValue> variables;

  // Formats human-readable summary for terminal
  std::string to_string() const;
};

// Computes diff flags (is_new, is_modified) between prev and curr snapshots
void diff_snapshots(const std::vector<GraphSnapshot> &prev_snaps,
                    std::vector<GraphSnapshot> &curr_snaps);

#endif // GRAPH_SNAPSHOT_H
