// The Answer tab: the pasted LeetCode answer, its example input and the Run button.
#include "visualizer/ui_overlay.h"
#include "common/value_utils.h"
#include "visualizer/theme.h"

#include <imgui.h>

#include <cstdio>

namespace {

const char* const kLanguages[] = {"C", "C++", "Python", "Rust", "Go"};   // HarnessLanguage order

const char* const kDemoCode =
    "class Solution {\n"
    "public:\n"
    "    vector<int> twoSum(vector<int>& nums, int target) {\n"
    "        for (int i = 0; i < nums.size(); i++) {\n"
    "            for (int j = i + 1; j < nums.size(); j++) {\n"
    "                if (nums[i] + nums[j] == target) return {i, j};\n"
    "            }\n"
    "        }\n"
    "        return {};\n"
    "    }\n"
    "};\n";
const char* const kDemoInput = "nums = [2,7,11,15], target = 9";

template <size_t N>
bool copy_to(char (&buf)[N], const std::string& text) {
  std::snprintf(buf, N, "%s", text.c_str());
  return text.size() < N;
}

}  // namespace

void UIOverlay::setAnswer(const HarnessSpec& answer) {
  std::string input;
  for (const auto& in : answer.inputs) input += (input.empty() ? "" : ", ") + in.name + " = " + in.value;
  m_answer.language_idx = static_cast<int>(answer.language);
  copy_to(m_answer.func_name, answer.function_name);
  const bool fits = copy_to(m_answer.code_buf, answer.function_body) && copy_to(m_answer.input_buf, input);
  setRunStatus(!fits               ? "This answer or its input is too long for the editor and was cut off."
               : input.empty()     ? "Fill in the example input, then press Run."
                                   : "Ready.");
}

void UIOverlay::loadDemoAnswer() {
  HarnessSpec demo;
  demo.language = HarnessLanguage::CPP;
  demo.function_body = kDemoCode;
  demo.inputs = parse_example_inputs(kDemoInput);
  setAnswer(demo);
}

bool UIOverlay::openAnswerFile(const std::string& path) {
  HarnessSpec answer;
  std::string err;
  m_mode = UIMode::ANSWER;
  if (!load_answer(path, answer, err)) {
    setRunStatus(err);
    return false;
  }
  setAnswer(answer);
  return true;
}

void UIOverlay::requestRun() {
  if (isRunning()) return;
  HarnessSpec answer;
  answer.language      = static_cast<HarnessLanguage>(m_answer.language_idx);
  answer.function_body = m_answer.code_buf;
  answer.function_name = m_answer.func_name;
  answer.inputs        = parse_example_inputs(m_answer.input_buf);
  m_requestedRun = std::move(answer);
}

std::optional<HarnessSpec> UIOverlay::consumeRequestedRun() {
  std::optional<HarnessSpec> out = std::move(m_requestedRun);
  m_requestedRun.reset();
  return out;
}

void UIOverlay::renderAnswerEditorPane(float width, float height) {
  ImGui::BeginChild("AnswerEditorPane", ImVec2(width, height), true);
  ImGui::TextColored(theme::Accent, "ANSWER");
  ImGui::SameLine();
  ImGui::TextDisabled("(paste your LeetCode code here)");

  ImFont* font = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
  if (font) ImGui::PushFont(font);
  ImVec2 avail = ImGui::GetContentRegionAvail();
  avail.y -= 4.0f;
  if (ImGui::InputTextMultiline("##AnswerCode", m_answer.code_buf, sizeof(m_answer.code_buf), avail,
                                ImGuiInputTextFlags_AllowTabInput)) {
    // The language follows a paste; typing keeps whatever the user picked.
    const size_t len = std::char_traits<char>::length(m_answer.code_buf);
    if (len > m_answer.code_len + 20) {
      m_answer.language_idx = static_cast<int>(detect_harness_language(m_answer.code_buf));
      m_answer.func_name[0] = '\0';
    }
    m_answer.code_len = len;
  }
  if (font) ImGui::PopFont();
  ImGui::EndChild();
}

void UIOverlay::renderAnswerInputPane(float width, float height) {
  ImGui::BeginChild("AnswerInputPane", ImVec2(width, height), true);

  ImGui::TextColored(theme::Teal, "EXAMPLE INPUT");
  ImGui::SameLine();
  ImGui::TextDisabled("(as on LeetCode)");
  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::InputTextMultiline("##AnswerInput", m_answer.input_buf, sizeof(m_answer.input_buf), ImVec2(-FLT_MIN, 110.0f),
                            ImGuiInputTextFlags_WordWrap);
  if (m_monoFont) ImGui::PopFont();
  ImGui::TextDisabled("nums = [2,7,11,15], target = 9    root = [3,9,20,null,null,15,7]");

  ImGui::Spacing();
  if (isRunning()) {
    ImGui::BeginDisabled();
    ImGui::Button("Running...", ImVec2(-FLT_MIN, 36.0f));
    ImGui::EndDisabled();
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, theme::Blue);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.200f, 0.640f, 0.980f, 1.0f));
    if (ImGui::Button("Run [Ctrl+Enter]", ImVec2(-FLT_MIN, 36.0f))) requestRun();
    ImGui::PopStyleColor(2);
  }

  ImGui::Spacing();
  ImGui::Separator();
  const std::string status = runStatus();
  ImGui::TextDisabled("Status:");
  if (m_vkCtx) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy")) m_vkCtx->setClipboardText(status);
  }
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.095f, 0.105f, 0.130f, 1.0f));
  ImGui::BeginChild("AnswerStatusBox", ImVec2(-FLT_MIN, 0), true);
  ImGui::TextWrapped("%s", status.c_str());
  ImGui::EndChild();
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

void UIOverlay::renderAnswerUI() {
  const bool isCompact = (m_density == DensityMode::COMPACT);

  const ImGuiIO& io = ImGui::GetIO();
  if (!m_fileDialog.open && io.KeyCtrl) {
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false)) requestRun();
    if (ImGui::IsKeyPressed(ImGuiKey_O, false)) openFileDialog(FileDialogMode::OPEN_ANSWER);
  }

  ImGui::BeginChild("AnswerTopBar", ImVec2(0, isCompact ? 38.0f : 44.0f), true, ImGuiWindowFlags_NoScrollbar);
  if (ImGui::SmallButton("Open... [Ctrl+O]")) openFileDialog(FileDialogMode::OPEN_ANSWER);
  ImGui::SameLine();
  if (ImGui::SmallButton("Demo: Two Sum")) loadDemoAnswer();
  ImGui::SameLine();
  ImGui::TextDisabled("Language:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 80.0f : 95.0f);
  ImGui::Combo("##AnswerLang", &m_answer.language_idx, kLanguages, IM_ARRAYSIZE(kLanguages));
  ImGui::SameLine();
  ImGui::TextDisabled("Function:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 120.0f : 150.0f);
  ImGui::InputTextWithHint("##AnswerFn", "from the input", m_answer.func_name, sizeof(m_answer.func_name));
  ImGui::EndChild();

  const ImVec2 total = ImGui::GetContentRegionAvail();
  const float editorW = total.x * 0.58f;
  renderAnswerEditorPane(editorW, total.y);
  ImGui::SameLine();
  renderAnswerInputPane(total.x - editorW - (isCompact ? 6.0f : 8.0f), total.y);
}
