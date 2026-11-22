#include "topology_detector.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

// ─── string helpers ───────────────────────────────────────────────────────────

static std::string toLower(const std::string &s) {
  std::string r = s;
  for (char &c : r)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return r;
}

// Strip C++ pointer/ref/const decorators and namespace qualifiers to get the
// bare type name.  e.g. "const ListNode *" → "listnode"
static std::string bareTypeName(const std::string &t) {
  std::string r;
  r.reserve(t.size());
  for (char c : t) {
    if (c == '*' || c == '&' || c == ' ') continue;
    r += c;
  }
  // Strip leading 'const'
  if (r.size() > 5 && r.substr(0, 5) == "const")
    r = r.substr(5);
  // Strip namespace prefix up to last ':'
  auto pos = r.rfind(':');
  if (pos != std::string::npos) r = r.substr(pos + 1);
  return toLower(r);
}

// Similarity: does `name` contain or begin with `token`?  Returns a 0-3 score.
static int nameSim(const std::string &lName, const char *token) {
  size_t tlen = std::strlen(token);
  if (lName == token)                              return 3; // exact
  if (lName.size() >= tlen && lName.substr(0, tlen) == token) return 2; // prefix
  if (lName.find(token) != std::string::npos)      return 1; // contains
  return 0;
}

// ─── struct-shape analysis ────────────────────────────────────────────────────

struct StructShape {
  int next_score   = 0; // "next" / "prev" / "nxt" family
  int left_score   = 0; // "left" / "lft" family
  int right_score  = 0; // "right" / "rgt" family
  int child_score  = 0; // "child" / "children" / "kids" family
  int data_field   = 0; // "val" / "data" / "key" / "value" field present
  int key_score    = 0; // "key" / "k" field (hash-map signal)
  int value_score  = 0; // "val" / "value" / "v" field (hash-map partner)
  int self_ptr_cnt = 0; // fields whose bare type == parent bare type
};

static StructShape scoreShape(
    const std::string &parentType,
    const std::vector<std::pair<std::string, RuntimeValue>> &fields) {

  StructShape sh;
  std::string bareParent = bareTypeName(parentType);

  for (const auto &f : fields) {
    std::string lo = toLower(f.first);

    // Self-pointer detection (language-agnostic)
    std::string bareField = bareTypeName(f.second.type_name);
    if (!bareParent.empty() && !bareField.empty() &&
        bareField == bareParent &&
        (f.second.kind == ValueKind::POINTER ||
         f.second.raw_value.find("0x") != std::string::npos)) {
      sh.self_ptr_cnt++;
    }

    // "next"-family → linked-list forward pointer
    sh.next_score += nameSim(lo, "next");
    sh.next_score += nameSim(lo, "nxt");
    sh.next_score += nameSim(lo, "prev");
    sh.next_score += nameSim(lo, "prv");
    sh.next_score += nameSim(lo, "link");

    // "left"-family → binary tree
    sh.left_score += nameSim(lo, "left");
    sh.left_score += nameSim(lo, "lft");
    sh.left_score += nameSim(lo, "lchild");

    // "right"-family → binary tree
    sh.right_score += nameSim(lo, "right");
    sh.right_score += nameSim(lo, "rgt");
    sh.right_score += nameSim(lo, "rchild");

    // "children"-family → general tree
    sh.child_score += nameSim(lo, "child");
    sh.child_score += nameSim(lo, "children");
    sh.child_score += nameSim(lo, "kids");
    sh.child_score += nameSim(lo, "nodes");
    // children field is itself an array → stronger signal
    if (sh.child_score > 0 && f.second.kind == ValueKind::ARRAY)
      sh.child_score += 2;

    // data payload
    if (lo == "val" || lo == "data" || lo == "key" || lo == "value" ||
        lo == "datum" || lo == "payload")
      sh.data_field++;

    // hash-map key/value pair
    sh.key_score   += nameSim(lo, "key");
    sh.value_score += nameSim(lo, "value");
    sh.value_score += nameSim(lo, "val");
  }
  return sh;
}

// Classify struct shape into a DSATopology (or GENERIC_SCALAR if unknown)
static DSATopology classifyShape(const StructShape &sh) {
  // Binary tree: needs both left and right pointer-like fields
  if (sh.left_score >= 2 && sh.right_score >= 2)
    return DSATopology::BINARY_TREE;

  // General tree: children array field
  if (sh.child_score >= 3)
    return DSATopology::GENERAL_TREE;

  // Linked list: next-like field OR at least one self-ptr + multiple fields
  if (sh.next_score >= 2 || (sh.self_ptr_cnt >= 1 && sh.data_field >= 1))
    return DSATopology::LINKED_LIST;

  // Hash-map: key+value pair fields
  if (sh.key_score >= 2 && sh.value_score >= 2)
    return DSATopology::HASH_MAP;

  return DSATopology::GENERIC_SCALAR;
}

// ─── stack / queue detection from array variables ─────────────────────────────

// Returns STACK, QUEUE, or GENERIC_SCALAR depending on iterator names visible
// alongside the array in this step.
static DSATopology detectContainerKind(const StepRecord &step) {
  for (const auto &v : step.variables) {
    std::string lo = toLower(v.first);
    // Stack signals
    if (lo == "top" || lo == "sp" || lo.find("stack") != std::string::npos)
      return DSATopology::STACK;
    // Queue signals
    if (lo == "front" || lo == "rear" || lo == "head" || lo == "tail" ||
        lo.find("queue") != std::string::npos)
      return DSATopology::QUEUE;
  }
  return DSATopology::GENERIC_SCALAR;
}

// ─── TopologyDetector::discover ───────────────────────────────────────────────

TopologyGraph TopologyDetector::discover(const StepRecord &step,
                                         const ExecutionTrace &trace,
                                         const std::string &targetVarName) {
  (void)trace;
  TopologyGraph g;
  g.topology = DSATopology::GENERIC_SCALAR;

  if (step.variables.empty()) return g;

  // ── 1. Recursion-tree check ──────────────────────────────────────────────
  int recursionDepth = 0;
  std::string recFunc;
  for (size_t i = 0; i < step.call_stack.size(); ++i) {
    for (size_t j = i + 1; j < step.call_stack.size(); ++j) {
      if (!step.call_stack[i].name.empty() &&
          step.call_stack[i].name == step.call_stack[j].name) {
        recursionDepth++;
        recFunc = step.call_stack[i].name;
      }
    }
  }

  if (recursionDepth >= 1 &&
      (targetVarName == "call_stack" || targetVarName.empty())) {
    bool hasCollection = false;
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::ARRAY && !v.second.elements.empty()) {
        hasCollection = true;
        break;
      }
    }
    if (!hasCollection || targetVarName == "call_stack") {
      g.topology = DSATopology::RECURSION_TREE;
      g.description = "Recursion Tree (" + recFunc + "(), depth " +
                      std::to_string(step.call_stack.size()) + ")";
      for (size_t i = 0; i < step.call_stack.size(); ++i) {
        const auto &frame = step.call_stack[i];
        TopologyNode node;
        node.id   = std::to_string(i);
        node.type = "Frame " + std::to_string(i);
        std::string summary = frame.name + "()";
        if (!frame.variables.empty()) {
          summary += " [";
          for (size_t vi = 0; vi < frame.variables.size() && vi < 3; ++vi) {
            if (vi > 0) summary += ", ";
            summary += frame.variables[vi].first + "=" +
                       frame.variables[vi].second.to_string();
          }
          summary += "]";
        }
        node.label      = summary;
        node.is_mutated = (i == 0);
        g.nodes.push_back(node);
        if (i + 1 < step.call_stack.size()) {
          TopologyEdge edge;
          edge.from_id = std::to_string(i + 1);
          edge.to_id   = std::to_string(i);
          edge.label   = "calls";
          g.edges.push_back(edge);
        }
      }
      return g;
    }
  }

  // ── 2. Select target variable ────────────────────────────────────────────
  const std::pair<std::string, RuntimeValue> *chosen = nullptr;
  if (!targetVarName.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == targetVarName) { chosen = &v; break; }
    }
  }
  // Fallback priority: array → struct/pointer → first var
  if (!chosen) {
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::ARRAY && !v.second.elements.empty()) {
        chosen = &v; break;
      }
    }
  }
  if (!chosen) {
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::POINTER || v.second.kind == ValueKind::STRUCT) {
        chosen = &v; break;
      }
    }
  }
  if (!chosen && !step.variables.empty()) chosen = &step.variables[0];
  if (!chosen) return g;

  const std::string   &varName = chosen->first;
  const RuntimeValue  &val     = chosen->second;

  // ── 3. 2D Grid / Matrix / DP Table ──────────────────────────────────────
  if (val.kind == ValueKind::ARRAY && !val.elements.empty() &&
      val.elements[0].kind == ValueKind::ARRAY) {
    g.topology  = DSATopology::GRID_2D;
    g.grid_rows = static_cast<int>(val.elements.size());
    g.grid_cols = static_cast<int>(val.elements[0].elements.size());
    g.description = "2D Grid / Matrix (" + std::to_string(g.grid_rows) + "x" +
                    std::to_string(g.grid_cols) + ")";

    for (const auto &v : step.variables) {
      std::string lo = toLower(v.first);
      if (lo == "r" || lo == "row" || lo == "i") {
        try { g.window_start = std::stoll(v.second.raw_value); } catch (...) {}
      }
      if (lo == "c" || lo == "col" || lo == "j") {
        try { g.window_end = std::stoll(v.second.raw_value); } catch (...) {}
      }
    }

    for (int r = 0; r < g.grid_rows; ++r) {
      for (int c = 0; c < g.grid_cols; ++c) {
        TopologyNode node;
        node.id   = std::to_string(r) + "," + std::to_string(c);
        node.type = "[" + std::to_string(r) + "][" + std::to_string(c) + "]";
        node.label = (c < static_cast<int>(val.elements[r].elements.size()))
                         ? val.elements[r].elements[c].to_string()
                         : "0";
        node.is_mutated = (r == g.window_start && c == g.window_end);
        g.nodes.push_back(node);
      }
    }
    return g;
  }

  // ── 4. Struct / pointer — agnostic shape analysis ────────────────────────
  const std::vector<std::pair<std::string, RuntimeValue>> *fields = nullptr;
  if (val.kind == ValueKind::STRUCT)
    fields = &val.fields;
  else if (val.kind == ValueKind::POINTER && !val.fields.empty())
    fields = &val.fields;

  if (fields) {
    StructShape sh = scoreShape(val.type_name, *fields);
    DSATopology detected = classifyShape(sh);

    // ── Binary Tree ───────────────────────────────────────────────────────
    if (detected == DSATopology::BINARY_TREE) {
      g.topology    = DSATopology::BINARY_TREE;
      g.description = "Binary Tree / BST (node: " + varName + ")";

      TopologyNode root;
      root.id   = varName;
      root.type = val.type_name;
      root.label = varName;
      for (const auto &f : *fields) {
        std::string lo = toLower(f.first);
        if (lo == "val" || lo == "data" || lo == "key" || lo == "value") {
          root.label = f.second.to_string();
          break;
        }
      }
      root.pointer_labels.push_back(varName);
      g.nodes.push_back(root);

      for (const auto &f : *fields) {
        std::string lo = toLower(f.first);
        // Pick up any left-like or right-like child pointer
        bool isLeft  = (nameSim(lo, "left")  >= 2 || nameSim(lo, "lchild") >= 2 ||
                        nameSim(lo, "lft")   >= 2);
        bool isRight = (nameSim(lo, "right") >= 2 || nameSim(lo, "rchild") >= 2 ||
                        nameSim(lo, "rgt")   >= 2);
        if ((isLeft || isRight) && !f.second.raw_value.empty() &&
            f.second.raw_value != "0x0" && f.second.raw_value != "NULL" &&
            f.second.raw_value != "0") {
          TopologyNode child;
          child.id    = f.second.raw_value;
          std::string side = isLeft ? "left" : "right";
          child.label = side + " (" +
                        (f.second.raw_value.size() > 6
                             ? f.second.raw_value.substr(0, 6)
                             : f.second.raw_value) +
                        ")";
          child.type = f.second.type_name;
          g.nodes.push_back(child);

          TopologyEdge edge;
          edge.from_id = root.id;
          edge.to_id   = child.id;
          edge.label   = f.first; // keep original field name
          g.edges.push_back(edge);
        }
      }
      return g;
    }

    // ── General Tree ──────────────────────────────────────────────────────
    if (detected == DSATopology::GENERAL_TREE) {
      g.topology    = DSATopology::GENERAL_TREE;
      g.description = "General Tree (node: " + varName + ")";

      TopologyNode root;
      root.id    = varName;
      root.type  = val.type_name;
      root.label = varName;
      for (const auto &f : *fields) {
        std::string lo = toLower(f.first);
        if (lo == "val" || lo == "data" || lo == "key") {
          root.label = f.second.to_string(); break;
        }
      }
      root.pointer_labels.push_back(varName);
      g.nodes.push_back(root);

      for (const auto &f : *fields) {
        if (f.second.kind != ValueKind::ARRAY) continue;
        std::string lo = toLower(f.first);
        if (nameSim(lo, "child") >= 1 || nameSim(lo, "children") >= 1 ||
            nameSim(lo, "nodes") >= 1) {
          for (size_t ci = 0; ci < f.second.elements.size(); ++ci) {
            const auto &elem = f.second.elements[ci];
            TopologyNode child;
            child.id    = varName + "_c" + std::to_string(ci);
            child.label = elem.to_string();
            child.type  = elem.type_name;
            g.nodes.push_back(child);

            TopologyEdge edge;
            edge.from_id = root.id;
            edge.to_id   = child.id;
            edge.label   = f.first + "[" + std::to_string(ci) + "]";
            g.edges.push_back(edge);
          }
          break;
        }
      }
      return g;
    }

    // ── Hash Map ─────────────────────────────────────────────────────────
    if (detected == DSATopology::HASH_MAP) {
      g.topology    = DSATopology::HASH_MAP;
      g.description = "Hash Map / Dictionary (node: " + varName + ")";

      TopologyNode node;
      node.id    = varName;
      node.type  = val.type_name;
      node.label = varName;
      for (const auto &f : *fields) {
        node.label += "\n" + f.first + ": " + f.second.to_string();
      }
      g.nodes.push_back(node);
      return g;
    }

    // ── Linked List ───────────────────────────────────────────────────────
    if (detected == DSATopology::LINKED_LIST) {
      g.topology    = DSATopology::LINKED_LIST;
      g.description = "Linked List (head: " + varName + ")";

      TopologyNode node;
      node.id   = varName;
      node.type = val.type_name;
      node.label = varName;
      for (const auto &f : *fields) {
        std::string lo = toLower(f.first);
        if (lo == "val" || lo == "data" || lo == "value" || lo == "datum") {
          node.label = f.second.to_string(); break;
        }
      }
      node.pointer_labels.push_back(varName);

      // Collect other pointer cursors pointing to the same address
      for (const auto &v : step.variables) {
        if (v.first != varName && v.second.kind == ValueKind::POINTER &&
            !val.raw_value.empty() && v.second.raw_value == val.raw_value) {
          node.pointer_labels.push_back(v.first);
        }
      }
      g.nodes.push_back(node);

      // Trace the "next"-family field
      for (const auto &f : *fields) {
        std::string lo = toLower(f.first);
        bool isNext = (nameSim(lo, "next") >= 2 || nameSim(lo, "nxt") >= 2 ||
                       nameSim(lo, "link") >= 2);
        if (isNext && !f.second.raw_value.empty() &&
            f.second.raw_value != "0x0" && f.second.raw_value != "NULL" &&
            f.second.raw_value != "0") {
          TopologyNode nextNode;
          nextNode.id   = f.second.raw_value;
          nextNode.type = f.second.type_name;
          std::string addrShort = f.second.raw_value.size() > 6
                                      ? f.second.raw_value.substr(0, 6)
                                      : f.second.raw_value;
          nextNode.label = f.first + " (" + addrShort + ")";
          g.nodes.push_back(nextNode);

          TopologyEdge edge;
          edge.from_id = node.id;
          edge.to_id   = nextNode.id;
          edge.label   = f.first;
          g.edges.push_back(edge);
          break;
        }
      }
      return g;
    }
  } // end struct/pointer branch

  // ── 5. 1D Sequence (array) with Stack / Queue / Window detection ─────────
  if (val.kind == ValueKind::ARRAY) {
    // Check for explicit stack/queue container before defaulting to SEQUENCE_1D
    DSATopology containerKind = detectContainerKind(step);
    g.topology = (containerKind != DSATopology::GENERIC_SCALAR)
                     ? containerKind
                     : DSATopology::SEQUENCE_1D;

    const size_t count = val.elements.size();

    // Collect all integer index-like variables using loose name matching
    int64_t leftVal = -1, rightVal = -1, midVal = -1,
            iVal = -1, jVal = -1, topVal = -1, frontVal = -1;

    for (const auto &v : step.variables) {
      if (v.second.kind != ValueKind::PRIMITIVE) continue;
      std::string lo = toLower(v.first);
      try {
        int64_t num = std::stoll(v.second.raw_value);
        if (lo == "left"  || lo == "low"  || lo == "lo")     leftVal  = num;
        else if (lo == "right" || lo == "high" || lo == "hi") rightVal = num;
        else if (lo == "mid"   || lo == "pivot")              midVal   = num;
        else if (lo == "i")                                   iVal     = num;
        else if (lo == "j")                                   jVal     = num;
        else if (lo == "top"   || lo == "sp")                 topVal   = num;
        else if (lo == "front" || lo == "head")               frontVal = num;
      } catch (...) {}
    }

    if (g.topology == DSATopology::STACK) {
      g.description = "Stack (top=" +
                      (topVal >= 0 ? std::to_string(topVal) : "?") + ")";
    } else if (g.topology == DSATopology::QUEUE) {
      g.description = "Queue (front=" +
                      (frontVal >= 0 ? std::to_string(frontVal) : "?") + ")";
    } else if (leftVal != -1 && rightVal != -1) {
      g.window_start = std::clamp<int64_t>(leftVal, 0,
                                           count > 0 ? (int64_t)count - 1 : 0);
      g.window_end   = std::clamp<int64_t>(rightVal, 0,
                                           count > 0 ? (int64_t)count - 1 : 0);
      g.focus_index  = midVal;
      g.description  = "Converging Search Window [" +
                       std::to_string(g.window_start) + ".." +
                       std::to_string(g.window_end) + "]";
    } else if (iVal != -1 && jVal != -1) {
      g.compare_a   = iVal;
      g.compare_b   = jVal;
      g.description = "Multi-Pointer Sequence (i=" + std::to_string(iVal) +
                      ", j=" + std::to_string(jVal) + ")";
    } else {
      g.description = "Sequence (" + std::to_string(count) + " elements)";
    }

    // Identify mutated indices
    std::unordered_set<size_t> mutatedIdx;
    for (const auto &mut : step.delta.array_mutations) {
      if (mut.variable_name == varName) mutatedIdx.insert(mut.index);
    }

    for (size_t idx = 0; idx < count; ++idx) {
      TopologyNode node;
      node.id         = std::to_string(idx);
      node.label      = val.elements[idx].to_string();
      node.type       = "[" + std::to_string(idx) + "]";
      node.is_mutated = (mutatedIdx.count(idx) > 0);

      if (static_cast<int64_t>(idx) == leftVal)  node.pointer_labels.push_back("left");
      if (static_cast<int64_t>(idx) == rightVal) node.pointer_labels.push_back("right");
      if (static_cast<int64_t>(idx) == midVal)   node.pointer_labels.push_back("mid");
      if (static_cast<int64_t>(idx) == iVal)     node.pointer_labels.push_back("i");
      if (static_cast<int64_t>(idx) == jVal)     node.pointer_labels.push_back("j");
      if (static_cast<int64_t>(idx) == topVal)   node.pointer_labels.push_back("top");
      if (static_cast<int64_t>(idx) == frontVal) node.pointer_labels.push_back("front");
      g.nodes.push_back(node);
    }
    return g;
  }

  // ── 6. Fallback: Generic Scalar ──────────────────────────────────────────
  g.topology    = DSATopology::GENERIC_SCALAR;
  g.description = "Scalar / Record (" + varName + ")";
  TopologyNode node;
  node.id   = varName;
  node.label = val.to_string();
  node.type = val.type_name;
  node.is_mutated =
      std::find(step.delta.modified_vars.begin(), step.delta.modified_vars.end(),
                varName) != step.delta.modified_vars.end();
  g.nodes.push_back(node);
  return g;
}
