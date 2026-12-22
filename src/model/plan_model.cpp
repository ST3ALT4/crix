#include "model/plan_model.h"

#include "common/language.h"
#include "model/plan_features.h"

#include <json/json.h>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>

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

const char *const PROGRAM_IN[] = {"tok_lex", "tok_sym", "tok_role", "node_kind", "node_param", "node_hover"};
const char *const PROGRAM_OUT[] = {"node_emb"};
const char *const FUNCTION_IN[] = {"node_emb", "var_node", "var_own", "var_flags", "var_type", "snap_cat", "snap_seen",
                                   "rel"};
const char *const FUNCTION_OUT[] = {"layout", "display", "target", "primary"};
const char *const *const GCN_IN = FUNCTION_IN + 2;   // no node_emb, var_node
constexpr size_t GCN_INPUTS = 6;

std::vector<int64_t> widen(const std::vector<int32_t> &v) { return {v.begin(), v.end()}; }

void softmax(const float *x, int n, float *out) {
  float m = x[0];
  for (int i = 1; i < n; ++i) m = std::max(m, x[i]);
  float s = 0;
  for (int i = 0; i < n; ++i) s += (out[i] = std::exp(x[i] - m));
  for (int i = 0; i < n; ++i) out[i] /= s;
}

std::string exe_dir() {
  char buf[4096];
  const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return "";
  std::string p(buf, static_cast<size_t>(n));
  return p.substr(0, p.rfind('/'));
}

bool exists(const std::string &p) { return access(p.c_str(), R_OK) == 0; }

}  // namespace

struct PlanModel::Impl {
  std::unique_ptr<Ort::Env> env;
  std::unique_ptr<Ort::Session> program, function;
  bool reads_code = true;   // "bert": program.onnx + node embeddings; "gcn": trace only
  int d = 0;
};

PlanModel::PlanModel() : m_(std::make_unique<Impl>()) {}
PlanModel::~PlanModel() = default;

bool PlanModel::loaded() const { return m_->function && (m_->program || !m_->reads_code); }

std::string PlanModel::default_dir() {
  if (const char *env = std::getenv("CRIX_MODEL_DIR"); env && *env) return env;
  const std::string beside = exe_dir() + "/../models/plan";
  if (exists(beside + "/plan.json")) return beside;
  return "models/plan";
}

bool PlanModel::load(const std::string &dir, std::string &error) {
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
  if (meta["layouts"].size() != NUM_LAYOUTS || meta["displays"].size() != NUM_DISPLAYS) {
    error = dir + ": label sets differ from this build";
    return false;
  }
  const std::string kind = meta.get("kind", "bert").asString();
  if (kind != "bert" && kind != "gcn") {
    error = dir + ": unknown model kind '" + kind + "'";
    return false;
  }
  m_->reads_code = kind == "bert";
  m_->d = meta["d"].asInt();
  try {
    if (!m_->env) m_->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "crix");
    Ort::SessionOptions opts;
    opts.SetIntraOpNumThreads(4);   // 2x faster than 2, 8 gains little
    opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    m_->program.reset();
    if (m_->reads_code) m_->program = std::make_unique<Ort::Session>(*m_->env, (dir + "/program.onnx").c_str(), opts);
    m_->function = std::make_unique<Ort::Session>(*m_->env, (dir + "/function.onnx").c_str(), opts);
  } catch (const Ort::Exception &e) {
    m_->program.reset();
    m_->function.reset();
    error = dir + ": " + e.what();
    return false;
  }
  return true;
}

std::vector<float> PlanModel::encode_program(const ProgramGraph &graph, int &num_nodes) const {
  num_nodes = 0;
  if (!m_->reads_code) return {};
  plan::ProgramInput p = plan::program_input(graph);
  num_nodes = p.N;
  if (p.N == 0 || p.T == 0) return {};
  auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  std::vector<int64_t> lex = widen(p.tok_lex), sym = widen(p.tok_sym), role = widen(p.tok_role),
                       kind = widen(p.node_kind), param = widen(p.node_param), hover = widen(p.node_hover);
  const int64_t st[] = {1, p.T}, sn[] = {1, p.N}, sh[] = {1, p.N, plan::HOVER_LEN};
  std::array<Ort::Value, 6> in = {
      Ort::Value::CreateTensor<int64_t>(mem, lex.data(), lex.size(), st, 2),
      Ort::Value::CreateTensor<int64_t>(mem, sym.data(), sym.size(), st, 2),
      Ort::Value::CreateTensor<int64_t>(mem, role.data(), role.size(), st, 2),
      Ort::Value::CreateTensor<int64_t>(mem, kind.data(), kind.size(), sn, 2),
      Ort::Value::CreateTensor<int64_t>(mem, param.data(), param.size(), sn, 2),
      Ort::Value::CreateTensor<int64_t>(mem, hover.data(), hover.size(), sh, 3),
  };
  auto out = m_->program->Run(Ort::RunOptions{nullptr}, PROGRAM_IN, in.data(), in.size(), PROGRAM_OUT, 1);
  const float *e = out[0].GetTensorData<float>();
  return std::vector<float>(e, e + static_cast<size_t>(p.N) * m_->d);
}

PlanLogits PlanModel::run_function(const plan::FunctionInput &f, const std::vector<float> &node_emb,
                                   int num_nodes) const {
  const int V = f.V;
  // A program the language server gave nothing for still runs: one dummy node, no variable points at it.
  std::vector<float> emb = node_emb;
  std::vector<int64_t> node = widen(f.var_node);
  int N = num_nodes;
  if (N == 0 || emb.empty()) {
    N = 1;
    emb.assign(static_cast<size_t>(m_->d), 0.0f);
    std::fill(node.begin(), node.end(), -1);
  }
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
  const int64_t se[] = {1, N, m_->d}, sv[] = {1, V}, st[] = {1, V, plan::TYPE_LEN}, sc[] = {1, S, V, plan::NUM_CAT},
                ss[] = {1, S, V}, sr[] = {1, plan::NUM_RELATIONS, V, V};
  std::array<Ort::Value, 8> in = {
      Ort::Value::CreateTensor<float>(mem, emb.data(), emb.size(), se, 3),
      Ort::Value::CreateTensor<int64_t>(mem, node.data(), node.size(), sv, 2),
      Ort::Value::CreateTensor<int64_t>(mem, own.data(), own.size(), sv, 2),
      Ort::Value::CreateTensor<int64_t>(mem, flags.data(), flags.size(), sv, 2),
      Ort::Value::CreateTensor<int64_t>(mem, type.data(), type.size(), st, 3),
      Ort::Value::CreateTensor<int64_t>(mem, cat.data(), cat.size(), sc, 4),
      Ort::Value::CreateTensor<int64_t>(mem, seen.data(), seen.size(), ss, 3),
      Ort::Value::CreateTensor<float>(mem, rel.data(), rel.size(), sr, 4),
  };
  auto out = m_->reads_code
                 ? m_->function->Run(Ort::RunOptions{nullptr}, FUNCTION_IN, in.data(), in.size(), FUNCTION_OUT, 4)
                 : m_->function->Run(Ort::RunOptions{nullptr}, GCN_IN, in.data() + 2, GCN_INPUTS, FUNCTION_OUT, 4);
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

std::vector<FunctionPlan> PlanModel::plan_functions(const ExecutionTrace &trace, const ProgramGraph &graph,
                                                    const std::vector<facts::StepFacts> &step_facts) const {
  if (!loaded()) return {};
  int N = 0;
  const std::vector<float> emb = encode_program(graph, N);
  const std::vector<plan::FunctionInput> inputs = plan::function_inputs(trace, graph, step_facts);
  std::vector<PlanLogits> logits;
  for (const auto &f : inputs) logits.push_back(run_function(f, emb, N));
  return decode_functions(inputs, logits);
}

PlanInputs compute_plan_inputs(const ExecutionTrace &trace, const std::string &source_path,
                               const ProgramGraph *prebuilt_graph) {
  PlanInputs in;
  if (prebuilt_graph) in.graph = *prebuilt_graph;
  else in.graph = build_program_graph(source_path, ProgramGraphConfig{});
  std::ifstream f(source_path);
  std::stringstream text;
  text << f.rdbuf();
  const facts::ProgramFacts pf = facts::extract_static(text.str(), crix::language_from_path(source_path), trace);
  in.step_facts = facts::compute_step_facts(pf, trace);
  return in;
}
