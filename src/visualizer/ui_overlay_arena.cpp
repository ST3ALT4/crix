#include "visualizer/ui_overlay.h"
#include "common/compiler_helper.h"
#include "static/lsp_analyzer.h"
#include "runtime/runtime_analyze.h"
#include "runtime/harness_generator.h"

#include <imgui.h>
#include <json/json.h>
#include <fstream>
#include <regex>
#include <sstream>
#include <thread>
#include <cstring>

static void populate_two_sum_demo(ArenaState& arena) {
  arena.language_idx = 0; // C
  strncpy(arena.func_name, "twoSum", sizeof(arena.func_name) - 1);
  strncpy(arena.return_type, "int*", sizeof(arena.return_type) - 1);

  const char* demo_code =
      "int* twoSum(int* nums, int numsSize, int target, int* returnSize) {\n"
      "    int* res = (int*)malloc(2 * sizeof(int));\n"
      "    for (int i = 0; i < numsSize; i++) {\n"
      "        for (int j = i + 1; j < numsSize; j++) {\n"
      "            if (nums[i] + nums[j] == target) {\n"
      "                res[0] = i;\n"
      "                res[1] = j;\n"
      "                *returnSize = 2;\n"
      "                return res;\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    *returnSize = 0;\n"
      "    return NULL;\n"
      "}";
  strncpy(arena.code_buf, demo_code, sizeof(arena.code_buf) - 1);

  arena.inputs.clear();
  ArenaInputRow r1, r2, r3, r4;
  strncpy(r1.name, "nums", sizeof(r1.name) - 1);
  strncpy(r1.type, "int[]", sizeof(r1.type) - 1);
  strncpy(r1.value, "[2, 7, 11, 15]", sizeof(r1.value) - 1);

  strncpy(r2.name, "numsSize", sizeof(r2.name) - 1);
  strncpy(r2.type, "int", sizeof(r2.type) - 1);
  strncpy(r2.value, "4", sizeof(r2.value) - 1);

  strncpy(r3.name, "target", sizeof(r3.name) - 1);
  strncpy(r3.type, "int", sizeof(r3.type) - 1);
  strncpy(r3.value, "9", sizeof(r3.value) - 1);

  strncpy(r4.name, "returnSize", sizeof(r4.name) - 1);
  strncpy(r4.type, "int*", sizeof(r4.type) - 1);
  strncpy(r4.value, "0", sizeof(r4.value) - 1);

  arena.inputs.push_back(r1);
  arena.inputs.push_back(r2);
  arena.inputs.push_back(r3);
  arena.inputs.push_back(r4);

  arena.status_msg = "Loaded Two Sum demo testcase.";
}

static void auto_detect_arena_signature(ArenaState& arena) {
  std::string code = arena.code_buf;
  if (code.empty()) return;

  HarnessLanguage lang = detect_harness_language(code);
  arena.language_idx = static_cast<int>(lang);

  std::smatch m;
  if (lang == HarnessLanguage::PYTHON) {
    if (std::regex_search(code, m, std::regex(R"(def\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()"))) {
      strncpy(arena.func_name, m[1].str().c_str(), sizeof(arena.func_name) - 1);
      strncpy(arena.return_type, "auto", sizeof(arena.return_type) - 1);
    }
  } else if (lang == HarnessLanguage::RUST) {
    if (std::regex_search(code, m, std::regex(R"(fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\([^)]*\)\s*(?:->\s*([^\s{]+))?)"))) {
      strncpy(arena.func_name, m[1].str().c_str(), sizeof(arena.func_name) - 1);
      std::string ret = m[2].matched ? m[2].str() : "()";
      strncpy(arena.return_type, ret.c_str(), sizeof(arena.return_type) - 1);
    }
  } else if (lang == HarnessLanguage::GO) {
    if (std::regex_search(code, m, std::regex(R"(func\s+([A-Za-z_][A-Za-z0-9_]*)\s*\([^)]*\)\s*([^\s{]+)?)"))) {
      strncpy(arena.func_name, m[1].str().c_str(), sizeof(arena.func_name) - 1);
      std::string ret = m[2].matched ? m[2].str() : "void";
      strncpy(arena.return_type, ret.c_str(), sizeof(arena.return_type) - 1);
    }
  } else {
    if (std::regex_search(code, m, std::regex(R"(([A-Za-z_][A-Za-z0-9_:<>*\s&]*?)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()"))) {
      std::string ret = m[1].str();
      while (!ret.empty() && std::isspace((unsigned char)ret.back())) ret.pop_back();
      strncpy(arena.return_type, ret.c_str(), sizeof(arena.return_type) - 1);
      strncpy(arena.func_name, m[2].str().c_str(), sizeof(arena.func_name) - 1);
    }
  }
  arena.status_msg = std::string("Auto-detected function: ") + arena.func_name;
}

bool UIOverlay::loadArenaJsonFile(const std::string& filepath) {
  std::ifstream f(filepath);
  if (!f.is_open()) {
    m_arena.status_msg = "Could not open JSON file: " + filepath;
    return false;
  }
  Json::CharReaderBuilder builder;
  Json::Value root;
  std::string errs;
  if (!Json::parseFromStream(builder, f, &root, &errs)) {
    m_arena.status_msg = "JSON parse error: " + errs;
    return false;
  }

  strncpy(m_arena.testcase_path, filepath.c_str(), sizeof(m_arena.testcase_path) - 1);

  if (root.isMember("language") && root["language"].isString()) {
    std::string l = root["language"].asString();
    if (l == "c" || l == "C") m_arena.language_idx = 0;
    else if (l == "cpp" || l == "c++" || l == "C++") m_arena.language_idx = 1;
    else if (l == "python" || l == "py") m_arena.language_idx = 2;
    else if (l == "rust" || l == "rs") m_arena.language_idx = 3;
    else if (l == "go") m_arena.language_idx = 4;
    else if (l == "java") m_arena.language_idx = 5;
  }

  if (root.isMember("function_name") && root["function_name"].isString()) {
    strncpy(m_arena.func_name, root["function_name"].asCString(), sizeof(m_arena.func_name) - 1);
  }
  if (root.isMember("return_type") && root["return_type"].isString()) {
    strncpy(m_arena.return_type, root["return_type"].asCString(), sizeof(m_arena.return_type) - 1);
  }
  if (root.isMember("code") && root["code"].isString()) {
    strncpy(m_arena.code_buf, root["code"].asCString(), sizeof(m_arena.code_buf) - 1);
  }

  if (root.isMember("inputs") && root["inputs"].isArray()) {
    m_arena.inputs.clear();
    for (const auto& item : root["inputs"]) {
      ArenaInputRow row;
      if (item.isMember("name") && item["name"].isString())
        strncpy(row.name, item["name"].asCString(), sizeof(row.name) - 1);
      if (item.isMember("type") && item["type"].isString())
        strncpy(row.type, item["type"].asCString(), sizeof(row.type) - 1);
      if (item.isMember("value") && item["value"].isString())
        strncpy(row.value, item["value"].asCString(), sizeof(row.value) - 1);
      m_arena.inputs.push_back(row);
    }
  }

  m_arena.status_msg = "Loaded testcase: " + filepath;
  return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Editor Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderArenaEditorPane(float width, float height) {
  ImGui::BeginChild("ArenaEditorPane", ImVec2(width, height), true);

  ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "SOURCE FUNCTION / CLASS");
  ImGui::SameLine();
  ImGui::TextDisabled("(Paste LeetCode function here)");

  ImFont* font = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
  if (font) ImGui::PushFont(font);

  ImVec2 avail = ImGui::GetContentRegionAvail();
  avail.y -= 4.0f;
  ImGui::InputTextMultiline("##ArenaCodeEditor", m_arena.code_buf, sizeof(m_arena.code_buf),
                            avail, ImGuiInputTextFlags_AllowTabInput);

  if (font) ImGui::PopFont();
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Input & Controls Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderArenaInputPane(float width, float height, UIPlaybackState& state) {
  (void)state;
  ImGui::BeginChild("ArenaInputPane", ImVec2(width, height), true);

  ImGui::TextColored(ImVec4(0.306f, 0.788f, 0.690f, 1.0f), "TESTCASE PARAMETERS");
  ImGui::Separator();

  if (ImGui::BeginTable("ArenaInputsTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 85.0f);
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 85.0f);
    ImGui::TableSetupColumn("Value (literal / array)", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Del", ImGuiTableColumnFlags_WidthFixed, 34.0f);
    ImGui::TableHeadersRow();

    int to_remove = -1;
    for (size_t i = 0; i < m_arena.inputs.size(); ++i) {
      ImGui::TableNextRow();
      ImGui::PushID(static_cast<int>(i));

      ImGui::TableSetColumnIndex(0);
      ImGui::SetNextItemWidth(-FLT_MIN);
      ImGui::InputText("##Name", m_arena.inputs[i].name, sizeof(m_arena.inputs[i].name));

      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(-FLT_MIN);
      ImGui::InputText("##Type", m_arena.inputs[i].type, sizeof(m_arena.inputs[i].type));

      ImGui::TableSetColumnIndex(2);
      ImGui::SetNextItemWidth(-FLT_MIN);
      ImGui::InputText("##Value", m_arena.inputs[i].value, sizeof(m_arena.inputs[i].value));

      ImGui::TableSetColumnIndex(3);
      if (ImGui::SmallButton("X")) to_remove = static_cast<int>(i);

      ImGui::PopID();
    }
    if (to_remove >= 0 && to_remove < static_cast<int>(m_arena.inputs.size())) {
      m_arena.inputs.erase(m_arena.inputs.begin() + to_remove);
    }
    ImGui::EndTable();
  }

  if (ImGui::Button("+ Add Parameter")) {
    ArenaInputRow r;
    snprintf(r.name, sizeof(r.name), "arg%zu", m_arena.inputs.size() + 1);
    strncpy(r.type, "int", sizeof(r.type) - 1);
    strncpy(r.value, "0", sizeof(r.value) - 1);
    m_arena.inputs.push_back(r);
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  bool isRunning = m_arena.running.load();
  if (isRunning) {
    ImGui::BeginDisabled();
    ImGui::Button("Compiling & DAP Tracing...", ImVec2(-FLT_MIN, 36.0f));
    ImGui::EndDisabled();
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.110f, 0.560f, 0.920f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.200f, 0.640f, 0.980f, 1.0f));
    if (ImGui::Button("Run & Trace with DAP", ImVec2(-FLT_MIN, 36.0f))) {
      runArena();
    }
    ImGui::PopStyleColor(2);
  }

  if (m_arena.has_trace.load()) {
    ImGui::Spacing();
    if (ImGui::Button("View Visualized Trace in Explorer ->", ImVec2(-FLT_MIN, 30.0f))) {
      m_mode = UIMode::EXPLORER;
    }
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::TextDisabled("Status & Diagnostics:");
  if (m_vkCtx) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy Log")) {
      std::lock_guard<std::mutex> lk(m_statusMutex);
      m_vkCtx->setClipboardText(m_arena.status_msg);
    }
  }
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.095f, 0.105f, 0.130f, 1.0f));
  ImGui::BeginChild("ArenaStatusBox", ImVec2(-FLT_MIN, 0), true);
  {
    std::lock_guard<std::mutex> lk(m_statusMutex);
    ImGui::TextWrapped("%s", m_arena.status_msg.c_str());
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Main Arena UI Root
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderArenaUI(UIPlaybackState& state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float barH = isCompact ? 38.0f : 44.0f;

  ImGui::BeginChild("ArenaTopBar", ImVec2(0, barH), true, ImGuiWindowFlags_NoScrollbar);

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.773f, 0.525f, 0.753f, 1.0f));
  ImGui::Button("ARENA");
  ImGui::PopStyleColor();
  ImGui::SameLine();

  const char* languages[] = {"C", "C++", "Python", "Rust", "Go", "Java"};
  ImGui::TextDisabled("Lang:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 72.0f : 86.0f);
  ImGui::Combo("##ArenaLang", &m_arena.language_idx, languages, IM_ARRAYSIZE(languages));
  ImGui::SameLine();

  ImGui::TextDisabled("Fn:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 95.0f : 115.0f);
  ImGui::InputText("##ArenaFn", m_arena.func_name, sizeof(m_arena.func_name));
  ImGui::SameLine();

  ImGui::TextDisabled("Ret:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 68.0f : 82.0f);
  ImGui::InputText("##ArenaRet", m_arena.return_type, sizeof(m_arena.return_type));
  ImGui::SameLine();

  if (ImGui::SmallButton("Auto-Detect")) {
    auto_detect_arena_signature(m_arena);
  }
  ImGui::SameLine();

  if (ImGui::SmallButton("Demo: Two Sum")) {
    populate_two_sum_demo(m_arena);
  }
  ImGui::SameLine();

  if (ImGui::SmallButton("Browse JSON...")) {
    triggerOpenArenaJsonDialog();
  }
  ImGui::SameLine();

  ImGui::SetNextItemWidth(isCompact ? 115.0f : 150.0f);
  ImGui::InputTextWithHint("##ArenaJsonPath", "testcase.json",
                           m_arena.testcase_path, sizeof(m_arena.testcase_path));
  ImGui::SameLine();
  if (ImGui::SmallButton("Load")) {
    if (m_arena.testcase_path[0] != '\0') {
      loadArenaJsonFile(m_arena.testcase_path);
    } else {
      m_arena.status_msg = "Enter a JSON path or click Browse JSON...";
    }
  }

  ImGui::EndChild();

  float totalW = ImGui::GetContentRegionAvail().x;
  float totalH = ImGui::GetContentRegionAvail().y;
  float editorW = totalW * 0.58f;
  float inputW  = totalW - editorW - (isCompact ? 6.0f : 8.0f);

  renderArenaEditorPane(editorW, totalH);
  ImGui::SameLine();
  renderArenaInputPane(inputW, totalH, state);
}

// ─────────────────────────────────────────────────────────────────────────────
// Background Arena Execution (Thread-Safe)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::runArena() {
  if (m_arena.running.exchange(true)) return;

  HarnessSpec spec;
  spec.language      = static_cast<HarnessLanguage>(m_arena.language_idx);
  spec.function_body = m_arena.code_buf;
  spec.function_name = m_arena.func_name;
  spec.return_type   = m_arena.return_type;
  for (const auto& r : m_arena.inputs) {
    if (r.name[0] != '\0') {
      spec.inputs.push_back({r.name, r.type, r.value});
    }
  }

  {
    std::lock_guard<std::mutex> lk(m_statusMutex);
    m_arena.status_msg = "Generating language harness...";
  }

  std::thread([this, spec]() {
    auto setArenaMsg = [&](const std::string& msg) {
      std::lock_guard<std::mutex> lk(m_statusMutex);
      m_arena.status_msg = msg;
    };

    GeneratedHarness harness = generate_harness(spec);
    if (!harness.success) {
      setArenaMsg("Harness generation error: " + harness.error);
      m_arena.running.store(false);
      return;
    }

    setArenaMsg("Compiling harness (" + harness.source_path + ")...");
    CompiledTarget target = prepare_target(harness.source_path);
    if (!target.success) {
      setArenaMsg("Compilation failed:\n" + target.error_message);
      m_arena.running.store(false);
      return;
    }

    setArenaMsg("Analyzing static symbols with LSP...");
    LspConfig lsp_cfg;
    lsp_cfg.server_cmd = detect_lsp_server(harness.source_path);
    SymbolList syms = lsp_analyze(harness.source_path, lsp_cfg);

    setArenaMsg("Executing step-by-step DAP trace...");
    RuntimeConfig rcfg;
    rcfg.max_steps = 1000;
    rcfg.adapter_path = adapter_for_language(spec.language);
    RuntimeResult res = runtime_analyze_dap(target.binary_path, harness.source_path, {}, rcfg);
    target.cleanup();

    if (!res.success) {
      setArenaMsg("Runtime DAP trace error: " + res.error_message);
      m_arena.running.store(false);
      return;
    }

    if (!syms.empty()) {
      annotate_trace(res.trace, syms);
    }

    size_t stepCount = res.trace.steps.size();
    std::string lspStat = syms.empty() ? "no symbols" : (std::to_string(syms.size()) + " symbols");
    std::string dapStat = std::to_string(stepCount) + " steps";

    submitPendingTrace(std::move(res.trace), harness.source_path, !syms.empty(), lspStat, dapStat);
    setArenaMsg("Trace recorded (" + std::to_string(stepCount) + " steps)! Switching to Explorer...");

    m_arena.has_trace.store(true);
    m_arena.running.store(false);
    m_mode = UIMode::EXPLORER;
  }).detach();
}
