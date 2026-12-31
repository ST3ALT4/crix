#include "model/plan_model.h"
#include "common/value_utils.h"

#include <json/json.h>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>

// ── RenderPlan ───────────────────────────────────────────────────────────────

const char *layout_name(Layout l) {
  static const char *names[] = {"SCALAR", "ARRAY", "GRID",  "LINKED_LIST", "BINARY_TREE", "NARY_TREE",
                                "GRAPH",  "STACK", "QUEUE", "HEAP",        "MAP_SET"};
  return names[static_cast<int>(l)];
}

const char *display_name(Display d) {
  static const char *names[] = {"STRUCTURE", "NODE_MARKER", "INDEX_MARKER", "RANGE_BOUND", "WATCH", "HIDE"};
  return names[static_cast<int>(d)];
}

bool is_marker(Display d) {
  return d == Display::NODE_MARKER || d == Display::INDEX_MARKER || d == Display::RANGE_BOUND;
}

std::vector<int> RenderPlan::structures() const {
  std::vector<int> out;
  for (size_t i = 0; i < vars.size(); ++i)
    if (vars[i].display == Display::STRUCTURE) out.push_back(static_cast<int>(i));
  std::stable_sort(out.begin(), out.end(), [&](int a, int b) {
    if ((a == primary) != (b == primary)) return a == primary;
    return vars[a].primary_score > vars[b].primary_score;
  });
  return out;
}

std::vector<int> RenderPlan::markers_of(int index) const {
  std::vector<int> out;
  for (size_t i = 0; i < vars.size(); ++i)
    if (is_marker(vars[i].display) && vars[i].target == index) out.push_back(static_cast<int>(i));
  return out;
}

// ── PlanModel ────────────────────────────────────────────────────────────────

namespace {

const char *const FUNCTION_IN[] = {"var_own", "var_flags", "var_type", "snap_cat", "snap_seen", "rel"};
const char *const FUNCTION_OUT[] = {"layout", "display", "target", "primary"};

std::vector<int64_t> widen(const std::vector<int32_t> &v) { return {v.begin(), v.end()}; }

void softmax(const float *x, int n, float *out) {
  float m = x[0];
  for (int i = 1; i < n; ++i) m = std::max(m, x[i]);
  float s = 0;
  for (int i = 0; i < n; ++i) s += (out[i] = std::exp(x[i] - m));
  for (int i = 0; i < n; ++i) out[i] /= s;
}

}  // namespace

struct PlanModel::Impl {
  std::unique_ptr<Ort::Env> env;
  std::unique_ptr<Ort::Session> function;
};

PlanModel::PlanModel() : m_(std::make_unique<Impl>()) {}
PlanModel::~PlanModel() = default;

bool PlanModel::loaded() const { return m_->function != nullptr; }

std::string PlanModel::default_dir() {
  if (const char *env = std::getenv("CRIX_MODEL_DIR"); env && *env) return env;
  return crix::exe_dir() + "/../models/plan";
}

bool PlanModel::load(const std::string &model_dir, std::string &error) {
  const std::string dir = model_dir.empty() ? default_dir() : model_dir;
  std::ifstream meta_in(dir + "/plan.json");
  if (!meta_in) {
    error = "no render-plan model in '" + dir + "' (plan.json missing; train one with model/plan/train.py, "
            "export with model/plan/export_onnx.py, or set CRIX_MODEL_DIR)";
    return false;
  }
  Json::Value meta;
  Json::CharReaderBuilder rb;
  std::string jerr;
  if (!Json::parseFromStream(rb, meta_in, &meta, &jerr)) {
    error = dir + "/plan.json: " + jerr;
    return false;
  }
  if (meta["version"].asInt() != plan::VERSION) {
    error = dir + ": model features version " + std::to_string(meta["version"].asInt()) + ", this build computes " +
            std::to_string(plan::VERSION) + "; retrain the model";
    return false;
  }
  bool same = meta["layouts"].size() == NUM_LAYOUTS && meta["displays"].size() == NUM_DISPLAYS;
  for (int i = 0; same && i < NUM_LAYOUTS; ++i) same = meta["layouts"][i] == layout_name(static_cast<Layout>(i));
  for (int i = 0; same && i < NUM_DISPLAYS; ++i) same = meta["displays"][i] == display_name(static_cast<Display>(i));
  if (!same) {
    error = dir + ": label sets differ from this build";
    return false;
  }
  if (meta["kind"].asString() != "gcn") {
    error = dir + ": not a model this build can run (plan.json: kind is not \"gcn\")";
    return false;
  }
  try {
    if (!m_->env) m_->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "crix");
    Ort::SessionOptions opts;
    opts.SetIntraOpNumThreads(4);   // 2x faster than 2, 8 gains little
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    m_->function = std::make_unique<Ort::Session>(*m_->env, (dir + "/function.onnx").c_str(), opts);
  } catch (const Ort::Exception &e) {
    m_->function.reset();
    error = dir + ": " + e.what();
    return false;
  }
  return true;
}

PlanLogits PlanModel::run_function(const plan::FunctionInput &f) const {
  const int V = f.V;
  const std::vector<int> chosen = plan::run_snapshots(f.S);
  const int S = static_cast<int>(chosen.size());
  std::vector<int64_t> cat, seen;
  for (int k : chosen) {
    const auto c = f.snap_cat.begin() + static_cast<std::ptrdiff_t>(k) * V * plan::NUM_CAT;
    cat.insert(cat.end(), c, c + V * plan::NUM_CAT);
    const auto p = f.snap_seen.begin() + static_cast<std::ptrdiff_t>(k) * V;
    seen.insert(seen.end(), p, p + V);
  }
  std::vector<int64_t> own = widen(f.var_own), flags = widen(f.var_flags), type = widen(f.var_type);
  std::vector<float> rel(static_cast<size_t>(plan::NUM_RELATIONS) * V * V, 0.0f);
  for (const auto &r : f.rels) rel[(static_cast<size_t>(r.rel) * V + r.from) * V + r.to] = r.weight;

  auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  const int64_t sv[] = {1, V}, st[] = {1, V, plan::TYPE_LEN}, sc[] = {1, S, V, plan::NUM_CAT},
                ss[] = {1, S, V}, sr[] = {1, plan::NUM_RELATIONS, V, V};
  std::array<Ort::Value, 6> in = {
      Ort::Value::CreateTensor<int64_t>(mem, own.data(), own.size(), sv, 2),
      Ort::Value::CreateTensor<int64_t>(mem, flags.data(), flags.size(), sv, 2),
      Ort::Value::CreateTensor<int64_t>(mem, type.data(), type.size(), st, 3),
      Ort::Value::CreateTensor<int64_t>(mem, cat.data(), cat.size(), sc, 4),
      Ort::Value::CreateTensor<int64_t>(mem, seen.data(), seen.size(), ss, 3),
      Ort::Value::CreateTensor<float>(mem, rel.data(), rel.size(), sr, 4),
  };
  auto out = m_->function->Run(Ort::RunOptions{nullptr}, FUNCTION_IN, in.data(), in.size(), FUNCTION_OUT, 4);
  auto copy = [&](size_t i, size_t n) {
    const float *p = out[i].GetTensorData<float>();
    return std::vector<float>(p, p + n);
  };
  const size_t v = static_cast<size_t>(V);
  return {copy(0, v * NUM_LAYOUTS), copy(1, v * NUM_DISPLAYS), copy(2, v * (v + 1)), copy(3, v)};
}

std::vector<FunctionPlan> decode_functions(const std::vector<plan::FunctionInput> &inputs,
                                           const std::vector<PlanLogits> &logits) {
  std::vector<FunctionPlan> out;
  std::map<std::pair<std::string, std::string>, VarPlan> decided;   // (function, its variable)
  for (size_t k = 0; k < inputs.size(); ++k) {
    const plan::FunctionInput &f = inputs[k];
    const PlanLogits &l = logits[k];
    FunctionPlan fp;
    fp.function = f.function;
    for (int i = 0; i < f.V; ++i) {
      VarPlan vp;
      vp.name = f.names[static_cast<size_t>(i)];
      const float *lay = l.layout.data() + i * NUM_LAYOUTS;
      vp.layout = static_cast<Layout>(std::max_element(lay, lay + NUM_LAYOUTS) - lay);
      float pd[NUM_DISPLAYS];
      softmax(l.display.data() + i * NUM_DISPLAYS, NUM_DISPLAYS, pd);
      if (vp.layout == Layout::SCALAR)
        pd[static_cast<int>(Display::STRUCTURE)] = pd[static_cast<int>(Display::NODE_MARKER)] = -1.0f;
      const int d = static_cast<int>(std::max_element(pd, pd + NUM_DISPLAYS) - pd);
      vp.display = static_cast<Display>(d);
      vp.confidence = pd[d];
      vp.primary_score = l.primary[static_cast<size_t>(i)];
      fp.vars.push_back(vp);
      fp.own.push_back(f.var_own[static_cast<size_t>(i)] != 0);
      if (fp.own.back()) decided[{fp.function, vp.name}] = vp;
    }
    out.push_back(std::move(fp));
  }
  // A caller's variable is drawn as its own function decided, where that function was planned.
  for (size_t k = 0; k < out.size(); ++k)
    for (size_t i = 0; i < out[k].vars.size(); ++i) {
      if (out[k].own[i]) continue;
      auto it = decided.find({inputs[k].var_function[i], out[k].vars[i].name});
      if (it == decided.end()) continue;
      out[k].vars[i].layout = it->second.layout;
      out[k].vars[i].display = it->second.display;
      out[k].vars[i].confidence = it->second.confidence;
    }
  for (size_t k = 0; k < out.size(); ++k) {
    FunctionPlan &fp = out[k];
    const size_t V = fp.vars.size();
    for (size_t i = 0; i < V; ++i) {
      if (is_marker(fp.vars[i].display)) {
        const float *t = logits[k].target.data() + i * (V + 1);
        float best = t[V];
        for (size_t j = 0; j < V; ++j)
          if (j != i && fp.vars[j].display == Display::STRUCTURE && t[j] > best) {
            best = t[j];
            fp.vars[i].target = static_cast<int>(j);
          }
      }
      if (fp.vars[i].display == Display::STRUCTURE &&
          (fp.primary < 0 || fp.vars[i].primary_score > fp.vars[static_cast<size_t>(fp.primary)].primary_score))
        fp.primary = static_cast<int>(i);
    }
  }
  return out;
}

namespace {

// The layout a library type has whatever the code does with it, else SCALAR.
Layout layout_of_type(std::string t) {
  for (const char *prefix : {"const ", "std::", "__1::", "&", "alloc::collections::", "std::collections::"})
    if (t.rfind(prefix, 0) == 0) t.erase(0, std::string(prefix).size());
  const std::string head = t.substr(0, t.find_first_of("<[ "));
  const std::string name = head.substr(head.rfind(':') == std::string::npos ? 0 : head.rfind(':') + 1);
  if (name == "priority_queue" || name == "BinaryHeap") return Layout::HEAP;
  if (name == "stack" && t.find('<') != std::string::npos) return Layout::STACK;
  if (name == "queue" && t.find('<') != std::string::npos) return Layout::QUEUE;
  for (const char *m : {"map", "set", "unordered_map", "unordered_set", "multimap", "multiset", "HashMap", "HashSet", "BTreeMap",
                        "BTreeSet", "dict", "defaultdict", "Counter"})
    if (name == m) return Layout::MAP_SET;
  return Layout::SCALAR;
}

}  // namespace

void settle_layouts(const ExecutionTrace &trace, std::vector<FunctionPlan> &functions) {
  std::map<std::string, std::string> types;   // of a variable, by "function name"
  std::set<std::string> child_list;           // node types with a list of nodes of their own type
  for (const StepRecord &step : trace.steps) {
    for (const auto &[name, v] : step.variables) {
      if (v.type_name.empty() || v.type_name == "NoneType") continue;
      types.emplace(facts::base_function_name(step.function_name) + " " + name, v.type_name);
      for (const auto &[field, f] : v.fields)
        if (f.kind == ValueKind::ARRAY && !f.elements.empty() && f.elements[0].type_name == v.type_name) child_list.insert(v.type_name);
    }
  }
  for (FunctionPlan &fp : functions)
    for (VarPlan &v : fp.vars) {
      const auto t = types.find(fp.function + " " + v.name);
      if (t == types.end() || v.layout == Layout::SCALAR) continue;
      if (v.layout == Layout::BINARY_TREE && child_list.count(t->second)) v.layout = Layout::NARY_TREE;
      const Layout exact = layout_of_type(t->second);
      // A map from a vertex to its neighbours is a graph.
      if (exact != Layout::SCALAR && v.layout != Layout::GRAPH) v.layout = exact;
    }
}

std::vector<RenderPlan> step_plans(const ExecutionTrace &trace, const std::vector<FunctionPlan> &functions) {
  std::map<std::string, const FunctionPlan *> by_name;
  for (const auto &f : functions) by_name[f.function] = &f;
  auto find = [](const FunctionPlan *f, const std::string &name, bool own_only) {
    if (f)
      for (size_t i = 0; i < f->vars.size(); ++i)
        if (f->vars[i].name == name && (f->own[i] || !own_only)) return static_cast<int>(i);
    return -1;
  };

  std::vector<RenderPlan> out(trace.steps.size());
  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const StepRecord &step = trace.steps[si];
    RenderPlan &rp = out[si];
    std::map<std::string, int> at;
    for (size_t i = 0; i < step.variables.size(); ++i) at[step.variables[i].first] = static_cast<int>(i);
    auto it = by_name.find(facts::base_function_name(step.function_name));
    const FunctionPlan *top = it == by_name.end() ? nullptr : it->second;

    for (const auto &shown : step.variables) {
      const std::string &name = shown.first;
      // innermost frame that declares the variable, as the trace merges them
      const FunctionPlan *f = nullptr;
      int i = -1;
      for (const auto &frame : step.call_stack) {
        const bool declares = std::any_of(frame.variables.begin(), frame.variables.end(),
                                          [&](const auto &v) { return v.first == name; });
        if (!declares) continue;
        auto fit = by_name.find(facts::base_function_name(frame.name));
        f = fit == by_name.end() ? nullptr : fit->second;
        i = find(f, name, true);
        break;
      }
      if (i < 0) i = find(f = top, name, false);   // a caller that was never planned itself
      VarPlan vp;
      vp.display = Display::HIDE;                  // debugger internals, variables past MAX_VARS
      if (i >= 0) {
        vp = f->vars[static_cast<size_t>(i)];
        if (vp.target >= 0) {
          auto t = at.find(f->vars[static_cast<size_t>(vp.target)].name);
          vp.target = t == at.end() ? -1 : t->second;
        }
        const int here = find(top, name, false);   // how main it is while the running function is shown
        vp.primary_score = here >= 0 ? top->vars[static_cast<size_t>(here)].primary_score : -1e6f;
      }
      vp.name = name;
      rp.vars.push_back(std::move(vp));
    }
    for (size_t i = 0; i < rp.vars.size(); ++i)
      if (rp.vars[i].display == Display::STRUCTURE &&
          (rp.primary < 0 || rp.vars[i].primary_score > rp.vars[static_cast<size_t>(rp.primary)].primary_score))
        rp.primary = static_cast<int>(i);
  }
  return out;
}

std::vector<FunctionPlan> PlanModel::plan_functions(const ExecutionTrace &trace,
                                                    const std::vector<facts::StepFacts> &step_facts) const {
  if (!loaded()) return {};
  const std::vector<plan::FunctionInput> inputs = plan::function_inputs(trace, step_facts);
  std::vector<PlanLogits> logits;
  for (const auto &f : inputs) logits.push_back(run_function(f));
  return decode_functions(inputs, logits);
}
