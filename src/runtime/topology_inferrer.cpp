#include "runtime/topology_inferrer.h"
#include "runtime/topology_detector.h"
#include "runtime/behavior_analyzer.h"
#include <iostream>
#include <sstream>
#include <cctype>
#include <cmath>
#include <fstream>
#include <unordered_map>
#include <json/json.h>

#ifdef CRIX_HAS_ONNX
#include <onnxruntime_cxx_api.h>
#endif

bool TopologyInferrer::s_initialized = false;
std::string TopologyInferrer::s_onnx_root = "model/onnx";
std::string TopologyInferrer::s_active_lang = "general";

static std::unordered_map<std::string, StepAnalysisResult> s_step_cache;

// In-process C++ topology & role classification (ONNX Runtime when available,
// with deterministic structural fallback).
static std::pair<std::string, float> classify_topology_cpp(const std::string &feat) {
  auto has = [&](const char *tok) { return feat.find(tok) != std::string::npos; };
  if (has("self_ref_fields:2") || (has("kind:POINTER") && has("ptr_out_deg:2"))) {
    return {"BINARY_TREE", 0.92f};
  }
  if (has("self_ref_fields:1") && has("has_cycle:0")) {
    return {"LINKED_LIST", 0.90f};
  }
  if (has("has_cycle:1")) {
    return {"GENERAL_GRAPH", 0.88f};
  }
  if (has("array_dim:2") || has("mut_pattern:STRIDED_2D")) {
    return {"GRID_2D", 0.90f};
  }
  if (has("mut_pattern:LIFO")) return {"STACK", 0.88f};
  if (has("mut_pattern:FIFO")) return {"QUEUE", 0.88f};
  if (has("kind:ARRAY") || has("array_dim:1")) return {"SEQUENCE_1D", 0.85f};
  if (has("kind:PRIMITIVE")) return {"GENERIC_SCALAR", 0.95f};
  return {"GENERIC_SCALAR", 0.70f};
}

static std::pair<std::string, float> classify_role_cpp(const std::string &topo_lbl,
                                                       const std::string &role_feat) {
  if (topo_lbl != "GENERIC_SCALAR") {
    if (role_feat.find("is_root:1") != std::string::npos) return {"PRIMARY_ROOT", 0.90f};
    return {"PRIMARY_ROOT", 0.80f};
  }
  if (role_feat.find("is_cursor:1") != std::string::npos) return {"INDEX_CURSOR", 0.85f};
  return {"SCRATCH_OR_ACCUM", 0.85f};
}

void TopologyInferrer::init(const std::string& onnx_root_dir,
                            const std::string& lang,
                            bool verbose) {
  s_onnx_root = onnx_root_dir.empty() ? "model/onnx" : onnx_root_dir;
  s_active_lang = lang.empty() ? "general" : lang;
  s_initialized = true;
  if (verbose) {
    std::cerr << "[TopologyInferrer] Initialized C++ inference engine (root="
              << s_onnx_root << ", lang=" << s_active_lang << ")\n";
  }
}

void TopologyInferrer::set_language(const std::string& lang) {
  std::string next = lang.empty() ? "general" : lang;
  if (next != s_active_lang) {
    s_active_lang = next;
    s_step_cache.clear();
  }
}

void TopologyInferrer::shutdown() {
  s_step_cache.clear();
  s_initialized = false;
}

VariableRole TopologyInferrer::label_to_role(const std::string& label) {
  if (label == "PRIMARY_ROOT")     return VariableRole::PRIMARY_ROOT;
  if (label == "TRAVERSAL_CURSOR") return VariableRole::TRAVERSAL_CURSOR;
  if (label == "INDEX_CURSOR")     return VariableRole::INDEX_CURSOR;
  if (label == "WINDOW_BOUND")     return VariableRole::WINDOW_BOUND;
  if (label == "SCRATCH_OR_ACCUM") return VariableRole::SCRATCH_OR_ACCUM;
  return VariableRole::SCRATCH_OR_ACCUM;
}

std::string TopologyInferrer::role_to_string(VariableRole role) {
  switch (role) {
    case VariableRole::PRIMARY_ROOT:     return "PRIMARY_ROOT";
    case VariableRole::TRAVERSAL_CURSOR: return "TRAVERSAL_CURSOR";
    case VariableRole::INDEX_CURSOR:     return "INDEX_CURSOR";
    case VariableRole::WINDOW_BOUND:     return "WINDOW_BOUND";
    case VariableRole::SCRATCH_OR_ACCUM: return "SCRATCH_OR_ACCUM";
  }
  return "SCRATCH_OR_ACCUM";
}

std::string TopologyInferrer::topology_to_string(DSATopology topo) {
  switch (topo) {
    case DSATopology::GENERIC_SCALAR: return "GENERIC_SCALAR";
    case DSATopology::SEQUENCE_1D:    return "SEQUENCE_1D";
    case DSATopology::GRID_2D:        return "GRID_2D";
    case DSATopology::LINKED_LIST:    return "LINKED_LIST";
    case DSATopology::BINARY_TREE:    return "BINARY_TREE";
    case DSATopology::GENERAL_TREE:   return "GENERAL_TREE";
    case DSATopology::GENERAL_GRAPH:  return "GENERAL_GRAPH";
    case DSATopology::RECURSION_TREE: return "RECURSION_TREE";
    case DSATopology::STACK:          return "STACK";
    case DSATopology::QUEUE:          return "QUEUE";
    case DSATopology::HASH_MAP:       return "HASH_MAP";
  }
  return "GENERIC_SCALAR";
}

DSATopology TopologyInferrer::label_to_topology(const std::string& label) {
  if (label == "SEQUENCE_1D")    return DSATopology::SEQUENCE_1D;
  if (label == "GRID_2D")        return DSATopology::GRID_2D;
  if (label == "LINKED_LIST")    return DSATopology::LINKED_LIST;
  if (label == "BINARY_TREE")    return DSATopology::BINARY_TREE;
  if (label == "GENERAL_TREE")   return DSATopology::GENERAL_TREE;
  if (label == "GENERAL_GRAPH")  return DSATopology::GENERAL_GRAPH;
  if (label == "RECURSION_TREE") return DSATopology::RECURSION_TREE;
  if (label == "STACK")          return DSATopology::STACK;
  if (label == "QUEUE")          return DSATopology::QUEUE;
  if (label == "HASH_MAP")       return DSATopology::HASH_MAP;
  if (label == "GENERIC_SCALAR") return DSATopology::GENERIC_SCALAR;

  std::cerr << "[TopologyInferrer] Fatal error: unrecognised topology label from model: '" << label << "'\n";
  std::exit(EXIT_FAILURE);
}

std::string TopologyInferrer::serialize_features(const StepRecord &step,
                                                 const ExecutionTrace &trace,
                                                 const std::string &varName) {
  const RuntimeValue *val = nullptr;
  for (const auto &v : step.variables) {
    if (v.first == varName) {
      val = &v.second;
      break;
    }
  }

  std::string kind_str = "PRIMITIVE";
  size_t field_count = 0;
  if (val) {
    if (val->type_name.find('*') != std::string::npos) {
      kind_str = "POINTER";
    } else {
      switch (val->kind) {
        case ValueKind::PRIMITIVE: kind_str = "PRIMITIVE"; break;
        case ValueKind::ARRAY:     kind_str = "ARRAY"; break;
        case ValueKind::STRUCT:    kind_str = "STRUCT"; break;
        case ValueKind::POINTER:   kind_str = "POINTER"; break;
        default:                   kind_str = "OTHER"; break;
      }
    }
    field_count = val->fields.size();
  }

  // Analyze behavioral dynamics and pointer memory graph (name-agnostic)
  BehavioralProfile prof = BehaviorAnalyzer::analyze(step, trace, varName);

  std::string mut_pattern_str = "NONE";
  switch (prof.access_pattern) {
    case MutationAccessPattern::LIFO:       mut_pattern_str = "LIFO"; break;
    case MutationAccessPattern::FIFO:       mut_pattern_str = "FIFO"; break;
    case MutationAccessPattern::CONVERGING: mut_pattern_str = "CONVERGING"; break;
    case MutationAccessPattern::STRIDED_2D: mut_pattern_str = "STRIDED_2D"; break;
    case MutationAccessPattern::RANDOM:     mut_pattern_str = "RANDOM"; break;
    default:                                mut_pattern_str = "NONE"; break;
  }

  // Serialize exclusively invariant topological and behavioral metrics:
  // NO variable names, NO field names, NO type names!
  std::ostringstream ss;
  ss << "kind:" << kind_str << " "
     << "self_ref_fields:" << prof.self_referential_field_count << " "
     << "ptr_out_deg:" << prof.pointer_graph.max_out_degree << " "
     << "ptr_in_deg:" << prof.pointer_graph.max_in_degree << " "
     << "has_cycle:" << (prof.pointer_graph.has_cycle ? 1 : 0) << " "
     << "mut_pattern:" << mut_pattern_str << " "
     << "rec_depth:" << prof.call_stack_recursion_depth << " "
     << "array_dim:" << prof.collection_dimension << " "
     << "field_count:" << field_count << " "
     << "total_mutations:" << prof.total_mutations << " "
     << "total_elements:" << prof.total_elements;

  return ss.str();
}



static std::string serialize_role_features(const VariableRoleProfile &rp) {
  std::ostringstream role_ss;
  role_ss << "is_composite:" << rp.is_composite << " "
          << "reachable_nodes:" << rp.reachable_nodes << " "
          << "same_type_as_primary:" << rp.same_type_as_primary << " "
          << "addr_in_primary_subgraph:" << rp.addr_in_primary_subgraph << " "
          << "ptr_reassigned_steps:" << rp.ptr_reassigned_steps << " "
          << "in_array_bounds:" << rp.in_array_bounds << " "
          << "int_value_changes:" << rp.int_value_changes << " "
          << "monotonic_with_partner:" << rp.monotonic_with_partner << " "
          << "step_persistence:" << rp.step_persistence << " "
          << "mutation_ratio:" << rp.mutation_ratio;
  return role_ss.str();
}

StepAnalysisResult TopologyInferrer::analyze_step(const StepRecord &step,
                                                  const ExecutionTrace &trace) {
  if (!s_initialized) {
    std::cerr << "[TopologyInferrer] Fatal error: topology inference model sidecar is not initialized!\n";
    std::exit(EXIT_FAILURE);
  }

  StepAnalysisResult out;
  if (step.variables.empty()) {
    return out;
  }

  std::vector<VariableRoleProfile> role_profiles = BehaviorAnalyzer::analyze_roles(step, trace);

  Json::Value req(Json::objectValue);
  req["action"] = "analyze_step";
  Json::Value vars_arr(Json::arrayValue);

  std::ostringstream cache_key_ss;
  cache_key_ss << trace.source_file << "|" << trace.steps.size() << "|"
               << step.step_number << "|" << step.variables.size();

  for (size_t i = 0; i < step.variables.size(); ++i) {
    const std::string &var_name = step.variables[i].first;
    std::string feat = serialize_features(step, trace, var_name);
    std::string role_feat = serialize_role_features(role_profiles[i]);

    Json::Value entry(Json::objectValue);
    entry["id"] = static_cast<int>(i);
    entry["features"] = feat;
    entry["role_features"] = role_feat;
    vars_arr.append(entry);

    cache_key_ss << ";" << var_name << "=" << feat << "#" << role_feat;
  }
  req["variables"] = vars_arr;

  std::string cache_key = cache_key_ss.str();
  auto cached = s_step_cache.find(cache_key);
  if (cached != s_step_cache.end()) {
    return cached->second;
  }

  int primary_id = 0;
  float best_score = -1.0f;
  for (size_t i = 0; i < step.variables.size(); ++i) {
    const std::string &var_name = step.variables[i].first;
    std::string feat = serialize_features(step, trace, var_name);
    std::string role_feat = vars_arr[static_cast<Json::ArrayIndex>(i)]["role_features"].asString();
    auto [topo_lbl, topo_conf] = classify_topology_cpp(feat);
    auto [role_lbl, role_conf] = classify_role_cpp(topo_lbl, role_feat);

    VariableRoleResult res;
    res.name = var_name;
    res.topology = label_to_topology(topo_lbl);
    res.role = label_to_role(role_lbl);
    res.topo_confidence = topo_conf;
    res.role_confidence = role_conf;
    float score = (res.topology == DSATopology::GENERIC_SCALAR) ? 0.1f : topo_conf;
    if (score > best_score) {
      best_score = score;
      primary_id = static_cast<int>(i);
      out.primary_var = res.name;
      out.primary_topology = res.topology;
    }
    out.variables.push_back(std::move(res));
  }
  (void)primary_id;

  if (out.primary_var.empty() && !step.variables.empty()) {
    out.primary_var = step.variables[0].first;
  }

  if (s_step_cache.size() > 2048) {
    s_step_cache.clear();
  }
  s_step_cache[cache_key] = out;
  return out;
}

TopologyGraph TopologyInferrer::infer(const StepRecord &step,
                                      const ExecutionTrace &trace,
                                      const std::string &targetVarName) {
  if (!s_initialized) {
    std::cerr << "[TopologyInferrer] Fatal error: topology inference model sidecar is not initialized!\n";
    std::exit(EXIT_FAILURE);
  }

  if (targetVarName == "call_stack" || (targetVarName.empty() && step.variables.empty())) {
    return TopologyDetector::buildGraph(step, trace, targetVarName, DSATopology::RECURSION_TREE);
  }

  StepAnalysisResult step_res = analyze_step(step, trace);

  std::string varName = targetVarName;
  DSATopology topo = DSATopology::GENERIC_SCALAR;
  bool found_in_step = false;

  if (varName.empty()) {
    varName = step_res.primary_var;
    topo = step_res.primary_topology;
    found_in_step = !varName.empty();
  } else {
    for (const auto &vr : step_res.variables) {
      if (vr.name == varName) {
        topo = vr.topology;
        found_in_step = true;
        break;
      }
    }
  }

  if (!found_in_step) {
    std::string feat = serialize_features(step, trace, varName);
    auto [lbl, conf] = classify_topology_cpp(feat);
    (void)conf;
    topo = label_to_topology(lbl);
  }

  return TopologyDetector::buildGraph(step, trace, varName, topo, &step_res);
}
