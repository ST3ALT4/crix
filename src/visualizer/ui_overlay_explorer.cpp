#include "visualizer/ui_overlay.h"
#include "visualizer/trace_visual_adapter.h"
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <sstream>
#include <unordered_set>

namespace {
const char* topology_badge_tag(DSATopology topo) {
  switch (topo) {
    case DSATopology::BINARY_TREE:    return "[Tree] ";
    case DSATopology::GENERAL_TREE:   return "[NTree] ";
    case DSATopology::GENERAL_GRAPH:  return "[Graph] ";
    case DSATopology::LINKED_LIST:    return "[List] ";
    case DSATopology::GRID_2D:        return "[2D] ";
    case DSATopology::SEQUENCE_1D:    return "[1D] ";
    case DSATopology::STACK:          return "[Stack] ";
    case DSATopology::QUEUE:          return "[Queue] ";
    case DSATopology::HASH_MAP:       return "[Map] ";
    case DSATopology::RECURSION_TREE: return "[Rec] ";
    case DSATopology::GENERIC_SCALAR:
    default:                          return "[Var] ";
  }
}

void draw_canvas_pill(ImDrawList* dl, float x, float y, const std::string& text, ImU32 textCol) {
  ImVec2 tsz = ImGui::CalcTextSize(text.c_str());
  const float ph = 9.0f;
  const float pv = 5.0f;
  dl->AddRectFilled({x, y}, {x + tsz.x + ph * 2.0f, y + tsz.y + pv * 2.0f}, IM_COL32(24, 28, 36, 225), 5.0f);
  dl->AddRect({x, y}, {x + tsz.x + ph * 2.0f, y + tsz.y + pv * 2.0f}, IM_COL32(62, 72, 90, 255), 5.0f);
  dl->AddText({x + ph, y + pv}, textCol, text.c_str());
}




} // namespace

static std::string format_scope_breadcrumb(const StepRecord& step, size_t maxFrames = 3) {
  if (step.call_stack.empty()) {
    return step.function_name.empty() ? "(global)" : (step.function_name + "()");
  }
  std::vector<std::string> frames;
  frames.reserve(step.call_stack.size());
  for (auto it = step.call_stack.rbegin(); it != step.call_stack.rend(); ++it) {
    frames.push_back((it->name.empty() ? "?" : it->name) + "()");
  }
  if (frames.size() <= maxFrames) {
    std::string out;
    for (size_t i = 0; i < frames.size(); ++i) {
      if (i > 0) out += " > ";
      out += frames[i];
    }
    return out;
  }
  return frames.front() + " > ... > " + frames.back();
}

struct CommandAction {
  std::string category;
  std::string name;
  std::string shortcut;
  std::function<void()> execute;
};

#include "visualizer/explorer_panels.h"

std::string UIOverlay::generateNarrationText(const StepRecord& step) {
  if (!step.delta.array_mutations.empty()) {
    std::string text;
    for (size_t i = 0; i < step.delta.array_mutations.size(); ++i) {
      const auto& m = step.delta.array_mutations[i];
      if (i > 0) text += "  |  ";
      text += m.variable_name + "[" + std::to_string(m.index) + "]: " + m.prev_value + " -> " + m.curr_value;
    }
    return "Mutation: " + text;
  }
  if (!step.delta.modified_vars.empty()) {
    std::string s;
    size_t shown = std::min(step.delta.modified_vars.size(), static_cast<size_t>(3));
    for (size_t i = 0; i < shown; ++i) {
      if (i > 0) s += ", ";
      const auto& vn = step.delta.modified_vars[i];
      s += vn;
      for (const auto& v : step.variables) {
        if (v.first == vn) { s += "=" + v.second.to_string(); break; }
      }
    }
    if (step.delta.modified_vars.size() > 3) {
      s += " (+" + std::to_string(step.delta.modified_vars.size() - 3) + " more)";
    }
    return "Updated: " + s;
  }
  if (step.call_stack.size() > 1) {
    return "In " + step.function_name + "() [depth=" + std::to_string(step.call_stack.size()) + "]";
  }
  return "Line " + std::to_string(step.line) + " in " + step.function_name + "()";
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Top Control Bar
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderTopControlBar(const StepRecord& step, const ExecutionTrace& trace,
                                    UIPlaybackState& state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float barH = isCompact ? 34.0f : 40.0f;
  ImGui::BeginChild("TopControlBar", ImVec2(0, barH), true, ImGuiWindowFlags_NoScrollbar);

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.110f, 0.560f, 0.920f, 1.0f));
  ImGui::Button("CRIX");
  ImGui::PopStyleColor();
  ImGui::SameLine();

  if (ImGui::SmallButton("Open...")) triggerOpenSourceDialog();
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open source file (Ctrl+O)");
  ImGui::SameLine();

  if (trace.steps.empty()) ImGui::BeginDisabled();
  if (ImGui::SmallButton("Export")) triggerSaveTraceDialog();
  if (trace.steps.empty()) ImGui::EndDisabled();
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save execution trace JSON (Ctrl+S)");
  ImGui::SameLine();

  std::string fileName = m_sourcePath.empty() ? "(no file)" : m_sourcePath;
  size_t sl = fileName.find_last_of("/\\");
  if (sl != std::string::npos) fileName = fileName.substr(sl + 1);

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::Text("%s", fileName.c_str());
  if (!step.function_name.empty()) {
    ImGui::SameLine(); ImGui::TextDisabled(":"); ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "%s()", step.function_name.c_str());
    ImGui::SameLine(); ImGui::TextDisabled("Ln %d", step.line);
    if (ImGui::IsItemHovered() && !step.call_stack.empty()) {
      ImGui::BeginTooltip();
      ImGui::TextDisabled("Active Call Stack:");
      for (size_t i = 0; i < step.call_stack.size(); ++i) {
        const auto& fr = step.call_stack[i];
        ImGui::Text("%s [%zu] %s() : Ln %d", (i == 0 ? ">" : " "), i, fr.name.c_str(), fr.line);
      }
      ImGui::EndTooltip();
    }
  }
  if (m_monoFont) ImGui::PopFont();

  ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

  const auto& candidates =
      (state.current_step < m_prebakedSteps.size())
          ? m_prebakedSteps[state.current_step].candidates
          : TraceVisualAdapter::discoverDataStructures(step, trace);
  std::vector<std::pair<std::string, std::string>> opts;
  opts.push_back({"", "Auto / Active Scope"});
  opts.push_back({"call_stack", "[Stack] Call Stack"});
  for (const auto& c : candidates) {
    opts.push_back({c.name, std::string(topology_badge_tag(c.topology)) + c.name + " (" + c.type + ")"});
  }
  std::string curLabel = "Auto / Active Scope";
  for (const auto& o : opts) {
    if (o.first == state.selected_data_structure) { curLabel = o.second; break; }
  }

  ImGui::SetNextItemWidth(isCompact ? 160.0f : 190.0f);
  if (ImGui::BeginCombo("##DSTarget", curLabel.c_str(), ImGuiComboFlags_HeightRegular)) {
    for (const auto& o : opts) {
      bool sel = (o.first == state.selected_data_structure);
      if (ImGui::Selectable(o.second.c_str(), sel)) {
        state.selected_data_structure = o.first;
        m_needsFitCamera = true;
      }
      if (sel) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }

  ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

  if (!trace.steps.empty()) {
    std::string narration = generateNarrationText(step);
    if (m_monoFont) ImGui::PushFont(m_monoFont);
    ImGui::TextColored(ImVec4(0.860f, 0.880f, 0.910f, 1.0f), "%s", narration.c_str());
    if (m_monoFont) ImGui::PopFont();
  }

  float rightW = isCompact ? 380.0f : 430.0f;
  float rightX = ImGui::GetWindowWidth() - rightW;
  if (rightX > 660.0f) ImGui::SameLine(rightX);
  else ImGui::SameLine();

  if (ImGui::SmallButton("Fit [F]")) m_needsFitCamera = true;
  ImGui::SameLine();
  if (ImGui::SmallButton("Cmd [Ctrl+K]")) m_commandPaletteOpen = true;
  ImGui::SameLine();
  const char* densityLbl = (m_density == DensityMode::COMPACT) ? "Compact" : "Comfy";
  if (ImGui::SmallButton(densityLbl)) toggleDensity();
  ImGui::SameLine();

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.860f, 0.880f, 0.910f, 1.0f), "%zu/%zu",
      state.total_steps > 0 ? state.current_step + 1 : 0, state.total_steps);
  if (m_monoFont) ImGui::PopFont();
  ImGui::SameLine();

  ImGui::PushStyleColor(ImGuiCol_Button,
      m_inspectorOpen ? ImVec4(0.110f, 0.560f, 0.920f, 0.85f)
                      : ImVec4(0.185f, 0.200f, 0.235f, 1.0f));
  if (ImGui::Button(m_inspectorOpen ? "Inspector v" : "Inspector >",
                    ImVec2(isCompact ? 90.0f : 102.0f, isCompact ? 22.0f : 25.0f))) {
    m_inspectorOpen = !m_inspectorOpen;
  }
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Animation Canvas Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderAnimationCanvasPane(const ExecutionTrace& trace,
                                          const UIPlaybackState& state,
                                          float width, float height) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
  ImGui::BeginChild("PaneAnimationCanvas", ImVec2(width, height), true,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleColor();

  ImVec2 origin = ImGui::GetCursorScreenPos();
  ImVec2 sz     = ImGui::GetContentRegionAvail();
  ImDrawList* dl = ImGui::GetWindowDrawList();

  if (m_renderer) {
    ImVec2 fbScale = ImGui::GetIO().DisplayFramebufferScale;
    m_renderer->setViewport(origin.x * fbScale.x, origin.y * fbScale.y,
                            sz.x * fbScale.x, sz.y * fbScale.y);
  }

  ensureSceneCache(trace, state);

  if (trace.steps.empty() || state.current_step >= trace.steps.size()) {
    if (m_renderer) {
      m_renderer->setCamera(m_camera);
      m_renderer->setSceneGeometry({}, {});
    }

    ImGui::SetCursorPos(ImVec2(std::max(24.0f, (sz.x - 420.0f) * 0.5f),
                               std::max(24.0f, (sz.y - 210.0f) * 0.5f)));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.125f, 0.138f, 0.165f, 0.92f));
    ImGui::BeginChild("WelcomeCard", ImVec2(420.0f, 210.0f), true);
    if (m_explorerLoading.load()) {
      std::string lspStat, dapStat;
      {
        std::lock_guard<std::mutex> lk(m_statusMutex);
        lspStat = m_lspStatus;
        dapStat = m_dapStatus;
      }
      ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "CRIX — Analyzing Source...");
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("Running LSP symbol analysis, compiling with debug symbols, and capturing DAP execution trace...");
      ImGui::Spacing();
      ImGui::TextDisabled("LSP: %s  |  DAP: %s", lspStat.c_str(), dapStat.c_str());
    } else {
      ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "CRIX Visual Runtime Explorer");
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("Open any C, C++, Rust, Go, or Python file to trace execution with LSP + DAP and render live data structures via Vulkan Slang shaders.");
      ImGui::Spacing();

      if (ImGui::Button("Open Source File... [Ctrl+O]", ImVec2(-FLT_MIN, 30.0f))) {
        triggerOpenSourceDialog();
      }
      if (ImGui::Button("Switch to LeetCode Arena Mode", ImVec2(-FLT_MIN, 28.0f))) {
        m_mode = UIMode::ARENA;
      }
      ImGui::Spacing();
      ImGui::TextDisabled("Quick Samples:");
      ImGui::SameLine();
      if (ImGui::SmallButton("Binary Tree (C++)")) m_requestedFileLoad = "tests/binary_tree.cpp";
      ImGui::SameLine();
      if (ImGui::SmallButton("Bubble Sort")) m_requestedFileLoad = "tests/bubble_sort.c";
      ImGui::SameLine();
      if (ImGui::SmallButton("Two Sum")) m_requestedFileLoad = "tests/lc_two_sum.c";
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::EndChild();
    return;
  }

  if (m_needsFitCamera) {
    m_camera = AnimationEngine::computeFitCamera(m_cache.layout, sz);
    m_needsFitCamera = false;
  }

  ImGui::InvisibleButton("##CanvasInteraction", sz,
                         ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
  bool canvasHovered = ImGui::IsItemHovered();
  bool canvasActive  = ImGui::IsItemActive();

  ImGuiIO& io = ImGui::GetIO();
  if (canvasHovered) {
    m_hoveredNodeKey = AnimationEngine::hitTest(m_cache.layout, io.MousePos, origin, sz, m_camera);

    float wheel = m_vkCtx ? m_vkCtx->consumeScrollDeltaY() : io.MouseWheel;
    if (std::abs(wheel) > 0.001f) {
      ImVec2 before = AnimationEngine::screenToWorld(io.MousePos, origin, sz, m_camera);
      float factor = (wheel > 0.0f) ? 1.12f : 0.89f;
      m_camera.zoom = std::clamp(m_camera.zoom * factor, 0.20f, 4.0f);
      ImVec2 after = AnimationEngine::screenToWorld(io.MousePos, origin, sz, m_camera);
      m_camera.panX += (before.x - after.x);
      m_camera.panY += (before.y - after.y);
    }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_hoveredNodeKey.empty()) {
      m_selectedNodeKey = m_hoveredNodeKey;
      m_inspectorOpen = true;
    }
  } else {
    m_hoveredNodeKey.clear();
  }

  bool draggingPan = canvasActive &&
                     (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 2.0f) ||
                      (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) && m_hoveredNodeKey.empty()));
  m_isPanning = draggingPan;
  if (draggingPan) {
    float zoom = std::max(m_camera.zoom, 0.1f);
    m_camera.panX -= io.MouseDelta.x / zoom;
    m_camera.panY -= io.MouseDelta.y / zoom;
  }

  if (m_vkCtx && canvasHovered) {
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    if (m_isPanning)                    m_vkCtx->setCursor(CursorKind::MOVE);
    else if (!m_hoveredNodeKey.empty()) m_vkCtx->setCursor(CursorKind::POINTER);
    else                                m_vkCtx->setCursor(CursorKind::DEFAULT);
  } else if (m_vkCtx) {
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
  }

  if (m_renderer) m_renderer->setCamera(m_camera);
  ensureSceneCache(trace, state);
  m_animEngine.renderTextOverlays(dl, m_cache.layout, origin, sz, m_camera, state.animation_progress);

  if (!trace.steps.empty() && state.current_step < trace.steps.size()) {
    const StepRecord& activeStep = trace.steps[state.current_step];
    std::string hudText = "Scope: " + format_scope_breadcrumb(activeStep) +
                          "  |  Ln " + std::to_string(activeStep.line);
    if (!state.selected_data_structure.empty()) {
      hudText += "  |  " + state.selected_data_structure;
    }
    ImVec2 textSz = ImGui::CalcTextSize(hudText.c_str());
    ImVec2 pillMin(origin.x + 12.0f, origin.y + 12.0f);
    ImVec2 pillMax(pillMin.x + textSz.x + 20.0f, pillMin.y + textSz.y + 12.0f);
    dl->AddRectFilled(pillMin, pillMax, IM_COL32(18, 22, 30, 215), 6.0f);
    dl->AddRect(pillMin, pillMax, IM_COL32(68, 132, 204, 160), 6.0f, 0, 1.0f);
    dl->AddText(ImVec2(pillMin.x + 10.0f, pillMin.y + 6.0f),
                IM_COL32(215, 228, 245, 255), hudText.c_str());
  }

  if (!m_cache.scene.title.empty()) {
    std::string header = m_cache.scene.title;
    if (!m_cache.scene.type_name.empty()) header += " : " + m_cache.scene.type_name;
    if (!m_cache.scene.graph.description.empty()) header += "  [" + m_cache.scene.graph.description + "]";
    draw_canvas_pill(dl, origin.x + 12.0f, origin.y + 12.0f, header, IM_COL32(226, 232, 240, 255));
  }

  if (!m_cache.scene.complexity_hint.empty()) {
    std::string badge = "Time: " + m_cache.scene.complexity_hint;
    ImVec2 tsz = ImGui::CalcTextSize(badge.c_str());
    draw_canvas_pill(dl, origin.x + sz.x - tsz.x - 30.0f, origin.y + 12.0f, badge, IM_COL32(230, 185, 40, 255));
  }

  ImGui::SetCursorScreenPos(ImVec2(origin.x + 12.0f, origin.y + sz.y - 36.0f));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.095f, 0.110f, 0.140f, 0.88f));
  ImGui::BeginChild("CanvasCameraHUD", ImVec2(320.0f, 26.0f), true, ImGuiWindowFlags_NoScrollbar);
  if (ImGui::SmallButton("Fit")) m_needsFitCamera = true;
  ImGui::SameLine();
  if (ImGui::SmallButton("1:1")) m_camera.zoom = 1.0f;
  ImGui::SameLine();
  ImGui::TextDisabled("Zoom: %d%%", static_cast<int>(std::round(m_camera.zoom * 100.0f)));
  if (!m_selectedNodeKey.empty()) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "| %s", m_selectedNodeKey.c_str());
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Tabbed Inspector Drawer
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderInspectorDrawer(const StepRecord& step, float width, float height) {
  ImGui::BeginChild("InspectorDrawer", ImVec2(width, height), true);

  ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "INSPECTOR");
  ImGui::SameLine(ImGui::GetContentRegionAvail().x - 20.0f);
  if (ImGui::SmallButton("x")) m_inspectorOpen = false;
  ImGui::Separator();

  if (ImGui::BeginTabBar("##InspectorTabs")) {
    ImFont* font = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
    render_inspector_code_tab(step, m_sourceLines, font);
    render_inspector_vars_tab(step, m_vkCtx, m_selectedNodeKey, font);
    render_inspector_stack_tab(step, font);
    render_inspector_stdout_tab(m_cumulativeStdout, m_vkCtx, font);
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Bottom Playback Media Dock
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderCommandPalette(const StepRecord& step, const ExecutionTrace& trace,
                                     UIPlaybackState& state) {
  if (!m_commandPaletteOpen) return;
  if (!ImGui::IsPopupOpen("CommandPaletteModal")) {
    ImGui::OpenPopup("CommandPaletteModal");
  }
  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(540, 340));
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar;
  if (!ImGui::BeginPopupModal("CommandPaletteModal", nullptr, flags)) return;

  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
  if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
  ImGui::InputTextWithHint("##CmdFilter", "Type a command...", m_commandFilter, sizeof(m_commandFilter));
  ImGui::Separator();

  std::string q = m_commandFilter;
  for (char& c : q) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

  std::vector<CommandAction> actions;
  actions.push_back({"File", "Open Source File...", "Ctrl+O", [&] { triggerOpenSourceDialog(); }});
  if (!trace.steps.empty()) {
    actions.push_back({"File", "Export Trace JSON...", "Ctrl+S", [&] { triggerSaveTraceDialog(); }});
  }
  actions.push_back({"Canvas", "Fit View to Graph", "F", [&] { m_needsFitCamera = true; }});
  actions.push_back({"Playback", state.is_paused ? "Resume" : "Pause", "Space", [&] { state.is_paused = !state.is_paused; }});
  actions.push_back({"Playback", "Step Forward", "L", [&] { state.step_forward = true; }});
  actions.push_back({"Playback", "Step Backward", "J", [&] { state.step_backward = true; }});
  actions.push_back({"Playback", "Restart", "R", [&] { state.restart = true; }});
  actions.push_back({"View", m_inspectorOpen ? "Close Inspector" : "Open Inspector", "I", [&] { m_inspectorOpen = !m_inspectorOpen; }});
  actions.push_back({"View", "Toggle Density", "D", [&] { toggleDensity(); }});
  actions.push_back({"Mode", "Switch to Arena", "", [&] { m_mode = UIMode::ARENA; }});
  const auto& paletteCandidates =
      (state.current_step < m_prebakedSteps.size())
          ? m_prebakedSteps[state.current_step].candidates
          : TraceVisualAdapter::discoverDataStructures(step, trace);
  for (const auto& c : paletteCandidates) {
    std::string dsName = c.name;
    actions.push_back({"Data", "Observe: " + c.name, "", [&, dsName] {
      state.selected_data_structure = dsName;
      m_needsFitCamera = true;
    }});
  }
  if (!trace.steps.empty()) {
    actions.push_back({"Step", "Jump to First", "Home", [&] { state.scrub_target = 0; state.scrubbed = true; }});
    actions.push_back({"Step", "Jump to Last", "End", [&] { state.scrub_target = trace.steps.size() - 1; state.scrubbed = true; }});
  }

  ImGui::BeginChild("CmdList", ImVec2(0, -32), true);
  for (const auto& a : actions) {
    std::string full = a.category + " " + a.name + " " + a.shortcut;
    for (char& c : full) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!q.empty() && full.find(q) == std::string::npos) continue;
    std::string line = "[" + a.category + "]  " + a.name;
    if (ImGui::Selectable(line.c_str(), false)) {
      a.execute();
      m_commandPaletteOpen = false;
      m_commandFilter[0] = '\0';
      ImGui::CloseCurrentPopup();
    }
    if (!a.shortcut.empty()) {
      ImGui::SameLine(ImGui::GetContentRegionAvail().x - 65.f);
      ImGui::TextDisabled("%s", a.shortcut.c_str());
    }
  }
  ImGui::EndChild();
  ImGui::TextDisabled("Esc to cancel");
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    m_commandPaletteOpen = false;
    m_commandFilter[0] = '\0';
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void UIOverlay::renderExplorerUI(ExecutionTrace& trace, UIPlaybackState& state) {
  state.total_steps = trace.steps.size();

  m_cumulativeStdout.clear();
  for (size_t i = 0; i <= state.current_step && i < trace.steps.size(); ++i) {
    if (!trace.steps[i].stdout_chunk.empty()) {
      m_cumulativeStdout += trace.steps[i].stdout_chunk;
    }
  }

  ImGuiIO& io = ImGui::GetIO();
  if (!io.WantTextInput && !m_fileDialog.open && !m_commandPaletteOpen) {
    if ((io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) ||
        (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_P, false)))
      m_commandPaletteOpen = !m_commandPaletteOpen;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) triggerOpenSourceDialog();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && !trace.steps.empty()) triggerSaveTraceDialog();
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) state.is_paused = !state.is_paused;
    if (ImGui::IsKeyPressed(ImGuiKey_J))            state.step_backward = true;
    if (ImGui::IsKeyPressed(ImGuiKey_L))            state.step_forward  = true;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false))     state.restart = true;
    if (ImGui::IsKeyPressed(ImGuiKey_I, false))     m_inspectorOpen = !m_inspectorOpen;
    if (ImGui::IsKeyPressed(ImGuiKey_D, false))     toggleDensity();
    if (ImGui::IsKeyPressed(ImGuiKey_F, false))     m_needsFitCamera = true;
  }

  const StepRecord emptyStep{};
  const StepRecord& cur = trace.steps.empty() ? emptyStep : trace.steps[state.current_step];

  renderTopControlBar(cur, trace, state);

  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float dockH    = isCompact ? 36.0f : 44.0f;
  const float statusH  = 22.0f;
  float totalH = ImGui::GetContentRegionAvail().y - dockH - statusH - (isCompact ? 8.0f : 12.0f);
  float totalW = ImGui::GetContentRegionAvail().x;
  float inspW  = isCompact ? 310.0f : 350.0f;
  float canvasW = m_inspectorOpen ? (totalW - inspW - (isCompact ? 6.0f : 8.0f)) : totalW;

  renderAnimationCanvasPane(trace, state, canvasW, totalH);
  if (m_inspectorOpen) {
    ImGui::SameLine();
    renderInspectorDrawer(cur, inspW, totalH);
  }

  renderBottomMediaDock(state);

  std::string complexity, topology;
  if (m_cache.hasScene && !m_cache.scene.is_empty) {
    complexity = m_cache.scene.complexity_hint;
    topology   = m_cache.scene.graph.description;
  }
  renderStatusBar(complexity, topology);

  renderCommandPalette(cur, trace, state);
}
