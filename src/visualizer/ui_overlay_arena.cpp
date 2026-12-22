#include "visualizer/ui_overlay.h"
#include "runtime/trace_pipeline.h"
#include "runtime/harness_generator.h"
#include "visualizer/theme.h"

#include <imgui.h>
#include <json/json.h>
#include <fstream>
#include <sstream>
#include <thread>
#include <cstring>

static void populate_two_sum_demo(ArenaState& arena) {
  arena.language_idx = 0; // C
  arena.func_name[0] = '\0'; // entry function found from the input names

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

  // LeetCode's example: "nums = [2,7,11,15], target = 9" (sizes and returnSize are filled in)
  arena.inputs.clear();
  for (const auto& in : parse_example_inputs("nums = [2,7,11,15], target = 9")) {
    ArenaInputRow r;
    strncpy(r.name, in.name.c_str(), sizeof(r.name) - 1);
    strncpy(r.value, in.value.c_str(), sizeof(r.value) - 1);
    arena.inputs.push_back(r);
  }
  arena.status_msg = "Loaded Two Sum demo testcase.";
}

// Language from the pasted code; the entry function is matched to the inputs at run time.
static void auto_detect_arena_signature(ArenaState& arena) {
  std::string code = arena.code_buf;
  if (code.empty()) return;
  arena.language_idx = static_cast<int>(detect_harness_language(code));
  arena.func_name[0] = '\0';
  arena.status_msg = "Auto-detected language; the entry function is matched to the inputs.";
}

bool UIOverlay::loadArenaJsonFile(const std::string& filepath) {
  HarnessSpec spec;
  spec.language = static_cast<HarnessLanguage>(m_arena.language_idx);
  spec.function_name = m_arena.func_name;
  spec.function_body = m_arena.code_buf;
  for (const auto& r : m_arena.inputs) spec.inputs.push_back({r.name, r.type, r.value});
  std::string err;
  if (!load_harness_spec(filepath, spec, err)) {
    m_arena.status_msg = err;
    return false;
  }

  strncpy(m_arena.testcase_path, filepath.c_str(), sizeof(m_arena.testcase_path) - 1);
  m_arena.language_idx = static_cast<int>(spec.language);
  strncpy(m_arena.func_name, spec.function_name.c_str(), sizeof(m_arena.func_name) - 1);
  strncpy(m_arena.code_buf, spec.function_body.c_str(), sizeof(m_arena.code_buf) - 1);
  m_arena.inputs.clear();
  for (const auto& in : spec.inputs) {
    ArenaInputRow row;
    strncpy(row.name, in.name.c_str(), sizeof(row.name) - 1);
    strncpy(row.type, in.type.c_str(), sizeof(row.type) - 1);
    strncpy(row.value, in.value.c_str(), sizeof(row.value) - 1);
    m_arena.inputs.push_back(row);
  }

  m_arena.status_msg = "Loaded testcase: " + filepath;
  return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Editor Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderArenaEditorPane(float width, float height) {
  ImGui::BeginChild("ArenaEditorPane", ImVec2(width, height), true);

  ImGui::TextColored(theme::Accent, "SOURCE FUNCTION / CLASS");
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
void UIOverlay::renderArenaInputPane(float width, float height) {
  ImGui::BeginChild("ArenaInputPane", ImVec2(width, height), true);

  ImGui::TextColored(theme::Teal, "TESTCASE PARAMETERS");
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
    ImGui::PushStyleColor(ImGuiCol_Button, theme::Blue);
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
void UIOverlay::renderArenaUI() {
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
  ImGui::InputTextWithHint("##ArenaFn", "auto", m_arena.func_name, sizeof(m_arena.func_name));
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
    openFileDialog(FileDialogMode::OPEN_ARENA_JSON);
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
  renderArenaInputPane(inputW, totalH);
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

    TracePipelineConfig pcfg;
    pcfg.source_path = harness.source_path;
    pcfg.model = m_model;
    TracePipelineResult res = run_trace_pipeline(pcfg, [&](TracePipelineStage stage) {
      switch (stage) {
        case TracePipelineStage::LSP:
          setArenaMsg("Analyzing static symbols with LSP...");
          break;
        case TracePipelineStage::COMPILE:
          setArenaMsg("Compiling harness (" + harness.source_path + ")...");
          break;
        case TracePipelineStage::TRACE:
          setArenaMsg("Executing step-by-step DAP trace...");
          break;
        case TracePipelineStage::PLAN:
          setArenaMsg("Planning the animation...");
          break;
      }
    });

    if (res.failure == TracePipelineResult::Failure::MODEL) {
      setArenaMsg("Refused: " + res.error_message);
      m_arena.running.store(false);
      return;
    }
    if (res.failure == TracePipelineResult::Failure::COMPILE) {
      setArenaMsg("Compilation failed:\n" + res.error_message);
      m_arena.running.store(false);
      return;
    }
    if (res.failure == TracePipelineResult::Failure::TRACE) {
      setArenaMsg("Runtime DAP trace error: " + res.error_message);
      m_arena.running.store(false);
      return;
    }

    size_t stepCount = res.trace.steps.size();
    std::string lspStat = res.lsp_status();
    std::string dapStat = std::to_string(stepCount) + " steps";

    std::vector<PrebakedStep> prebaked = prebake_steps(res);
    submitPendingTrace(std::move(res.trace), harness.source_path, lspStat, dapStat, std::move(prebaked));
    setArenaMsg("Trace recorded (" + std::to_string(stepCount) + " steps)! Switching to Explorer...");

    m_arena.has_trace.store(true);
    m_arena.running.store(false);
    m_mode = UIMode::EXPLORER;
  }).detach();
}
