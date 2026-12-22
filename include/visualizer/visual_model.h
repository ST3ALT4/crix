#ifndef VISUAL_MODEL_H
#define VISUAL_MODEL_H

#include "visualizer/structure_graph.h"
#include <cstdint>
#include <string>
#include <vector>

// Generic node kinds supported by the modular visualizer
enum class VisualNodeKind {
  SCALAR,
  ARRAY_CELL,
  STRUCT_RECORD,
  POINTER_LINK
};

// Key-value property for composite types (e.g. struct fields)
struct VisualProperty {
  std::string name;
  std::string value;
  std::string prev_value;
  std::string type;
  bool is_mutated = false;
};

// Pointer / iterator indicator (e.g. loop index 'i' or 'j', or pointer arrow)
struct VisualPointer {
  std::string label;        // e.g. "i", "j", "head"
  int64_t target_index = 0; // index in array or target node ID
};

// Generic visual node representation
struct VisualNode {
  int64_t id = 0;
  std::string label;
  std::string value;
  std::string prev_value;
  std::string type;
  VisualNodeKind kind = VisualNodeKind::SCALAR;
  std::vector<VisualProperty> properties; // for structs / records
  bool is_mutated = false;
};

// A complete decoupled visual scene ready for rendering: the main structure,
// the other structures of the step (drawn below it) and the watched values.
struct VisualScene {
  std::string title;
  std::string type_name;
  std::string narration;
  std::string compare_summary;
  std::string scope_source;
  StructureGraph graph;
  std::vector<VisualNode> nodes;
  std::vector<VisualPointer> pointers;
  std::vector<VisualScene> companions;     // other STRUCTURE variables
  std::vector<VisualProperty> watches;     // WATCH variables (name, value)
  bool is_empty = true;
};

#endif // VISUAL_MODEL_H
