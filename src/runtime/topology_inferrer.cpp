#include "topology_inferrer.h"
#include "topology_detector.h"
#include "runtime/behavior_analyzer.h"
#include <iostream>
#include <sstream>
#include <cctype>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <cstring>
#include <unordered_map>
#include <json/json.h>

int TopologyInferrer::s_child_pid = -1;
int TopologyInferrer::s_pipe_to_child[2] = {-1, -1};
int TopologyInferrer::s_pipe_from_child[2] = {-1, -1};
bool TopologyInferrer::s_initialized = false;

static std::unordered_map<std::string, StepAnalysisResult> s_step_cache;

static std::string send_sidecar_request(int pipe_to_child, int pipe_from_child, const Json::Value &req) {
  Json::FastWriter writer;
  std::string json_line = writer.write(req);

  ssize_t written = write(pipe_to_child, json_line.c_str(), json_line.size());
  if (written <= 0) {
    std::cerr << "[TopologyInferrer] Fatal error: failed to write request to model sidecar pipe!\n";
    std::exit(EXIT_FAILURE);
  }

  std::string resp_str;
  char buf[2];
  while (true) {
    ssize_t n = read(pipe_from_child, buf, 1);
    if (n <= 0) {
      std::cerr << "[TopologyInferrer] Fatal error: model sidecar closed output pipe or encountered error!\n";
      std::exit(EXIT_FAILURE);
    }
    if (buf[0] == '\n') break;
    resp_str += buf[0];
  }
  return resp_str;
}

void TopologyInferrer::init(const std::string& script_path, bool verbose) {
  if (s_initialized) return;

  if (pipe(s_pipe_to_child) < 0 || pipe(s_pipe_from_child) < 0) {
    std::cerr << "[TopologyInferrer] Error: pipe creation failed: " << strerror(errno) << "\n";
    std::exit(EXIT_FAILURE);
  }

  pid_t pid = fork();
  if (pid < 0) {
    std::cerr << "[TopologyInferrer] Error: fork failed: " << strerror(errno) << "\n";
    std::exit(EXIT_FAILURE);
  }

  if (pid == 0) {
    // Child process: wire pipes to stdin and stdout
    close(s_pipe_to_child[1]);
    close(s_pipe_from_child[0]);

    dup2(s_pipe_to_child[0], STDIN_FILENO);
    dup2(s_pipe_from_child[1], STDOUT_FILENO);

    close(s_pipe_to_child[0]);
    close(s_pipe_from_child[1]);

    setenv("CRIX_VERBOSE", verbose ? "1" : "0", 1);

    const char* py_bin = ".venv/bin/python";
    if (access(py_bin, X_OK) != 0) {
      py_bin = "python3";
    }

    execlp(py_bin, py_bin, script_path.c_str(), nullptr);
    std::cerr << "[TopologyInferrer] Error: execlp failed: " << strerror(errno) << "\n";
    _exit(EXIT_FAILURE);
  }

  // Parent process
  close(s_pipe_to_child[0]);
  close(s_pipe_from_child[1]);
  s_child_pid = pid;

  // Verify child did not immediately exit
  usleep(150000); // 150ms
  int status = 0;
  pid_t res = waitpid(s_child_pid, &status, WNOHANG);
  if (res > 0) {
    std::cerr << "[TopologyInferrer] Fatal error: topology inference sidecar exited prematurely with code "
              << WEXITSTATUS(status) << "\n";
    std::exit(EXIT_FAILURE);
  }

  s_initialized = true;
  if (verbose) {
    std::cerr << "[TopologyInferrer] Topology inference model sidecar active (PID: " << s_child_pid << ")\n";
  }
}

void TopologyInferrer::shutdown() {
  if (!s_initialized) return;
  if (s_pipe_to_child[1] != -1) {
    close(s_pipe_to_child[1]);
    s_pipe_to_child[1] = -1;
  }
  if (s_pipe_from_child[0] != -1) {
    close(s_pipe_from_child[0]);
    s_pipe_from_child[0] = -1;
  }
  if (s_child_pid > 0) {
    kill(s_child_pid, SIGTERM);
    int status = 0;
    waitpid(s_child_pid, &status, 0);
    s_child_pid = -1;
  }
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

static Json::Value send_and_parse_sidecar_json(int pipe_to_child,
                                             int pipe_from_child,
                                             const Json::Value &req) {
  std::string resp_str = send_sidecar_request(pipe_to_child, pipe_from_child, req);
  Json::Reader reader;
  Json::Value resp;
  if (!reader.parse(resp_str, resp)) {
    std::cerr << "[TopologyInferrer] Fatal error: failed to parse JSON from model sidecar: " << resp_str << "\n";
    std::exit(EXIT_FAILURE);
  }
  if (resp.isMember("error")) {
    std::cerr << "[TopologyInferrer] Fatal error returned from model sidecar: " << resp["error"].asString() << "\n";
    std::exit(EXIT_FAILURE);
  }
  return resp;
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

  Json::Value resp = send_and_parse_sidecar_json(s_pipe_to_child[1], s_pipe_from_child[0], req);

  int primary_id = resp.get("primary_id", 0).asInt();
  if (resp.isMember("variables") && resp["variables"].isArray()) {
    for (const auto &v : resp["variables"]) {
      int vid = v.get("id", -1).asInt();
      if (vid < 0 || static_cast<size_t>(vid) >= step.variables.size()) continue;
      VariableRoleResult res;
      res.name = step.variables[vid].first;
      res.topology = label_to_topology(v.get("topology", "GENERIC_SCALAR").asString());
      res.role = label_to_role(v.get("role", "SCRATCH_OR_ACCUM").asString());
      res.topo_confidence = v.get("topo_conf", 1.0).asFloat();
      res.role_confidence = v.get("role_conf", 1.0).asFloat();
      if (vid == primary_id) {
        out.primary_var = res.name;
        out.primary_topology = res.topology;
      }
      out.variables.push_back(std::move(res));
    }
  }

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
    Json::Value req(Json::objectValue);
    req["input"] = serialize_features(step, trace, varName);
    Json::Value resp = send_and_parse_sidecar_json(s_pipe_to_child[1], s_pipe_from_child[0], req);
    if (!resp.isMember("label")) {
      std::cerr << "[TopologyInferrer] Fatal error: sidecar response missing 'label' field\n";
      std::exit(EXIT_FAILURE);
    }
    topo = label_to_topology(resp["label"].asString());
  }

  return TopologyDetector::buildGraph(step, trace, varName, topo, &step_res);
}
