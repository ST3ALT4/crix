#ifndef TRACK_SPEC_H
#define TRACK_SPEC_H

#include <string>
#include <vector>
#include <optional>

struct StructureSpec {
  std::string name;                          // e.g. "head", "data"
  std::string type = "auto";                 // "list", "tree", "array", "grid", "graph", "auto"
  std::string root;                          // e.g. "head", "*head", "data"
  std::vector<std::string> edge_fields;      // e.g. ["next"], ["left", "right"] (empty = auto-detect pointer fields)
  std::vector<std::string> value_fields;     // e.g. ["val"], ["key", "value"] (empty = auto-detect scalar fields)
};

struct VariableSpec {
  std::string name;                          // e.g. "curr", "new_node", "i", "j"
  std::string role;                          // e.g. "cursor", "index", "scratch", "boundary"
};

struct TrackSpec {
  std::vector<StructureSpec> structures;
  std::vector<VariableSpec>  variables;
  std::vector<std::string>   focus_functions; // optional functions to limit trace depth

  static std::optional<TrackSpec> from_json(const std::string &json_str, std::string *error_msg = nullptr);
  static std::optional<TrackSpec> from_file(const std::string &file_path, std::string *error_msg = nullptr);
};

#endif // TRACK_SPEC_H
