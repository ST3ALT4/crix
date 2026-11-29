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
#include <json/json.h>

int TopologyInferrer::s_child_pid = -1;
int TopologyInferrer::s_pipe_to_child[2] = {-1, -1};
int TopologyInferrer::s_pipe_from_child[2] = {-1, -1};
bool TopologyInferrer::s_initialized = false;

void TopologyInferrer::init(const std::string& script_path) {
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
  std::cerr << "[TopologyInferrer] Topology inference model sidecar active (PID: " << s_child_pid << ")\n";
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
  s_initialized = false;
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

TopologyGraph TopologyInferrer::infer(const StepRecord &step,
                                      const ExecutionTrace &trace,
                                      const std::string &targetVarName) {
  if (!s_initialized) {
    std::cerr << "[TopologyInferrer] Fatal error: topology inference model sidecar is not initialized!\n";
    std::exit(EXIT_FAILURE);
  }

  std::string varName = targetVarName;
  if (varName.empty() && !step.variables.empty()) {
    varName = step.variables[0].first;
  }

  if (varName == "call_stack" || (varName.empty() && step.variables.empty())) {
    return TopologyDetector::buildGraph(step, trace, varName, DSATopology::RECURSION_TREE);
  }

  std::string feat = serialize_features(step, trace, varName);

  Json::Value req(Json::objectValue);
  req["input"] = feat;
  Json::FastWriter writer;
  std::string json_line = writer.write(req);

  ssize_t written = write(s_pipe_to_child[1], json_line.c_str(), json_line.size());
  if (written <= 0) {
    std::cerr << "[TopologyInferrer] Fatal error: failed to write request to model sidecar pipe!\n";
    std::exit(EXIT_FAILURE);
  }

  std::string resp_str;
  char buf[2];
  while (true) {
    ssize_t n = read(s_pipe_from_child[0], buf, 1);
    if (n <= 0) {
      std::cerr << "[TopologyInferrer] Fatal error: model sidecar closed output pipe or encountered error!\n";
      std::exit(EXIT_FAILURE);
    }
    if (buf[0] == '\n') break;
    resp_str += buf[0];
  }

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

  if (!resp.isMember("label")) {
    std::cerr << "[TopologyInferrer] Fatal error: sidecar response missing 'label' field: " << resp_str << "\n";
    std::exit(EXIT_FAILURE);
  }

  std::string label = resp["label"].asString();
  DSATopology topo = label_to_topology(label);

  return TopologyDetector::buildGraph(step, trace, varName, topo);
}
