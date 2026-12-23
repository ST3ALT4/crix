#ifndef VISUAL_MODEL_H
#define VISUAL_MODEL_H

#include "visualizer/structure_graph.h"
#include <cstdint>
#include <string>
#include <vector>

// A named value: a watched variable, or a field of a struct.
struct VisualProperty {
  std::string name;
  std::string value;
  bool is_mutated = false;
};

// A marker on a cell, such as a loop index.
struct VisualPointer {
  std::string label;
  int64_t target_index = 0;
};

// A cell of an array-like structure, or a single value.
struct VisualNode {
  std::string label;
  std::string value;
  std::string prev_value;                 // before this step wrote it
  std::vector<VisualProperty> properties; // a struct's fields
  bool is_mutated = false;
};

// What to draw at one step: the main structure, the other structures (drawn
// below it) and the watched values.
struct VisualScene {
  std::string title;
  std::string type_name;
  StructureGraph graph;
  std::vector<VisualNode> nodes;
  std::vector<VisualPointer> pointers;
  std::vector<VisualScene> companions;     // other STRUCTURE variables
  std::vector<VisualProperty> watches;     // WATCH variables
  bool is_empty = true;
  bool recursion = false;                  // no structure: the calls under way are the scene
};

#endif // VISUAL_MODEL_H
