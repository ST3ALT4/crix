#include "common/track_spec.h"
#include <json/json.h>
#include <fstream>
#include <sstream>

std::optional<TrackSpec> TrackSpec::from_json(const std::string &json_str, std::string *error_msg) {
  Json::CharReaderBuilder builder;
  Json::Value root;
  std::string errs;
  std::istringstream s(json_str);

  if (!Json::parseFromStream(builder, s, &root, &errs)) {
    if (error_msg) *error_msg = "JSON parse error: " + errs;
    return std::nullopt;
  }

  TrackSpec spec;

  // 1. Structures
  if (root.isMember("structures") && root["structures"].isArray()) {
    for (const auto &item : root["structures"]) {
      StructureSpec st;
      if (item.isMember("name") && item["name"].isString()) st.name = item["name"].asString();
      if (item.isMember("type") && item["type"].isString()) st.type = item["type"].asString();
      if (item.isMember("root") && item["root"].isString()) st.root = item["root"].asString();

      if (item.isMember("edge_fields") && item["edge_fields"].isArray()) {
        for (const auto &ef : item["edge_fields"]) {
          if (ef.isString()) st.edge_fields.push_back(ef.asString());
        }
      }

      if (item.isMember("value_fields") && item["value_fields"].isArray()) {
        for (const auto &vf : item["value_fields"]) {
          if (vf.isString()) st.value_fields.push_back(vf.asString());
        }
      }

      if (!st.root.empty()) {
        if (st.name.empty()) st.name = st.root;
        spec.structures.push_back(st);
      }
    }
  }

  // 2. Variables
  if (root.isMember("variables") && root["variables"].isArray()) {
    for (const auto &item : root["variables"]) {
      VariableSpec var;
      if (item.isMember("name") && item["name"].isString()) var.name = item["name"].asString();
      if (item.isMember("role") && item["role"].isString()) var.role = item["role"].asString();

      if (!var.name.empty()) {
        spec.variables.push_back(var);
      }
    }
  }

  // 3. Focus functions
  if (root.isMember("hints") && root["hints"].isObject()) {
    const auto &hints = root["hints"];
    if (hints.isMember("focus_functions") && hints["focus_functions"].isArray()) {
      for (const auto &fn : hints["focus_functions"]) {
        if (fn.isString()) spec.focus_functions.push_back(fn.asString());
      }
    }
  }

  return spec;
}

std::optional<TrackSpec> TrackSpec::from_file(const std::string &file_path, std::string *error_msg) {
  std::ifstream f(file_path);
  if (!f.is_open()) {
    if (error_msg) *error_msg = "Could not open file: " + file_path;
    return std::nullopt;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return from_json(ss.str(), error_msg);
}
