#include "visualizer/ui_overlay.h"
#include "common/value_utils.h"
#include "visualizer/explorer_panels.h"
#include "visualizer/trace_visual_adapter.h"
#include "visualizer/theme.h"
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <sstream>
#include <unordered_set>

namespace {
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

// A command shown in the palette. Commands with a `key` also fire on that
// keyboard shortcut while no text input / modal is active.
struct UIOverlay::CommandAction {
  std::string category;
  std::string name;
  std::string shortcut;
  std::function<void()> execute;
  ImGuiKey key = ImGuiKey_None;
  bool ctrl = false;
  bool repeat = false;
};

// Commands shared by the command palette and keyboard shortcuts.
std::vector<UIOverlay::CommandAction>
UIOverlay::buildCommands(const ExecutionTrace& trace, UIPlaybackState& state) {
  std::vector<CommandAction> a;
  a.push_back({"File", "Open Source File...", "Ctrl+O", [this] { openFileDialog(FileDialogMode::OPEN_SOURCE); }, ImGuiKey_O, true});
  if (!trace.steps.empty()) {
    a.push_back({"File", "Export Trace JSON...", "Ctrl+S", [this] { openFileDialog(FileDialogMode::SAVE_TRACE_JSON); }, ImGuiKey_S, true});
  }
  a.push_back({"Canvas", "Fit View to Graph", "F", [this] { m_needsFitCamera = true; }, ImGuiKey_F});
  a.push_back({"Playback", state.is_paused ? "Resume" : "Pause", "Space",
               [&state] { state.is_paused = !state.is_paused; }, ImGuiKey_Space});
  a.push_back({"Playback", "Step Forward", "L", [&state] { state.step_forward = true; }, ImGuiKey_L, false, true});
  a.push_back({"Playback", "Step Backward", "J", [&state] { state.step_backward = true; }, ImGuiKey_J, false, true});
  a.push_back({"Playback", "Restart", "R", [&state] { state.restart = true; }, ImGuiKey_R});
  a.push_back({"View", m_inspectorOpen ? "Close Inspector" : "Open Inspector", "I",
               [this] { m_inspectorOpen = !m_inspectorOpen; }, ImGuiKey_I});
  a.push_back({"View", "Toggle Density", "D", [this] { toggleDensity(); }, ImGuiKey_D});
  a.push_back({"Mode", "Switch to Arena", "", [this] { m_mode = UIMode::ARENA; }});
  return a;
}

const std::vector<DataStructureCandidate>&
UIOverlay::candidatesForStep(const StepRecord& step, const ExecutionTrace& trace, size_t stepIdx) {
  if (stepIdx < m_prebakedSteps.size()) return m_prebakedSteps[stepIdx].candidates;
  m_candidateScratch = TraceVisualAdapter::discoverDataStructures(step, RenderPlan{}, trace);
  return m_candidateScratch;
}

void UIOverlay::closeCommandPalette() {
  m_commandPaletteOpen = false;
  m_commandFilter[0] = '\0';
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Top Control Bar
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderTopControlBar(const StepRecord& step, const ExecutionTrace& trace,
                                    UIPlaybackState& state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float barH = isCompact ? 34.0f : 40.0f;
  ImGui::BeginChild("TopControlBar", ImVec2(0, barH), true, ImGuiWindowFlags_NoScrollbar);

  ImGui::PushStyleColor(ImGuiCol_Button, theme::Blue);
  ImGui::Button("CRIX");
  ImGui::PopStyleColor();
  ImGui::SameLine();

  if (ImGui::SmallButton("Open...")) openFileDialog(FileDialogMode::OPEN_SOURCE);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open source file (Ctrl+O)");
  ImGui::SameLine();

  std::string fileName = m_sourcePath.empty() ? "(no file)" : crix::path_basename(m_sourcePath);

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::Text("%s", fileName.c_str());
  if (!step.function_name.empty()) {
    ImGui::SameLine(); ImGui::TextDisabled(":"); ImGui::SameLine();
    ImGui::TextColored(theme::Accent, "%s()", step.function_name.c_str());
    ImGui::SameLine(); ImGui::TextDisabled("Ln %d", step.line);
  }
  if (m_monoFont) ImGui::PopFont();

  ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

  const auto& candidates = candidatesForStep(step, trace, state.current_step);
  std::vector<std::pair<std::string, std::string>> opts;
  opts.push_back({"", "Auto"});
  opts.push_back({"call_stack", "Call Stack"});
  for (const auto& c : candidates) {
    opts.push_back({c.name, c.name + " (" + c.type + ")"});
  }
  std::string curLabel = "Auto";
  for (const auto& o : opts) {
    if (o.first == state.selected_data_structure) { curLabel = o.second; break; }
  }

  ImGui::TextDisabled("Watch:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(isCompact ? 150.0f : 180.0f);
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

  float rightW = isCompact ? 210.0f : 235.0f;
  float rightX = ImGui::GetWindowWidth() - rightW;
  if (rightX > 480.0f) ImGui::SameLine(rightX);
  else ImGui::SameLine();

  if (ImGui::SmallButton("Fit [F]")) m_needsFitCamera = true;
  ImGui::SameLine();

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.860f, 0.880f, 0.910f, 1.0f), "%zu/%zu",
      state.total_steps > 0 ? state.current_step + 1 : 0, state.total_steps);
  if (m_monoFont) ImGui::PopFont();
  ImGui::SameLine();

  if (theme::ToggleButton(m_inspectorOpen ? "Inspector v" : "Inspector >", m_inspectorOpen,
                          ImVec4(0.110f, 0.560f, 0.920f, 0.85f),
                          ImVec2(isCompact ? 90.0f : 102.0f, isCompact ? 22.0f : 25.0f))) {
    m_inspectorOpen = !m_inspectorOpen;
  }

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Animation Canvas Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderAnimationCanvasPane(const ExecutionTrace& trace,
                                          UIPlaybackState& state,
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
    if (m_renderer) m_renderer->setCamera(m_camera);
    renderCanvasWelcomeCard(sz);
    ImGui::EndChild();
    return;
  }

  if (m_needsFitCamera) {
    m_camera = AnimationEngine::computeFitCamera(m_cache.layout, sz);
    m_needsFitCamera = false;
    m_autoFitCamera = true;
  }

  handleCanvasInput(origin, sz);

  // Rebuild again so hover/selection changes from this frame's input show immediately.
  ensureSceneCache(trace, state);
  if (m_autoFitCamera && m_cache.hasLayout && !m_isPanning) {
    Camera2D targetCam = AnimationEngine::computeFitCamera(m_cache.layout, sz);
    float k = std::clamp(ImGui::GetIO().DeltaTime * 8.0f, 0.05f, 1.0f);
    m_camera.panX += (targetCam.panX - m_camera.panX) * k;
    m_camera.panY += (targetCam.panY - m_camera.panY) * k;
    m_camera.zoom += (targetCam.zoom - m_camera.zoom) * k;
  }
  if (m_renderer) m_renderer->setCamera(m_camera);
  m_animEngine.renderTextOverlays(dl, m_cache.layout, origin, sz, m_camera, state.animation_progress);

  renderCanvasHudPills(dl, trace, state, origin, sz);
  renderVariablesIsland(trace.steps[state.current_step], state, origin, sz);
  renderCanvasCameraHud(origin, sz);

  ImGui::EndChild();
}

// Shown in place of the canvas when there is no trace (or it is loading).
void UIOverlay::renderCanvasWelcomeCard(ImVec2 sz) {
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
    ImGui::TextColored(theme::Accent, "CRIX — Analyzing Source...");
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextWrapped("Running LSP symbol analysis, compiling with debug symbols, and capturing DAP execution trace...");
    ImGui::Spacing();
    ImGui::TextDisabled("LSP: %s  |  DAP: %s", lspStat.c_str(), dapStat.c_str());
  } else {
    ImGui::TextColored(theme::Accent, "CRIX Visual Runtime Explorer");
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextWrapped("Open any C, C++, Rust, Go, or Python file to trace execution with LSP + DAP and render live data structures via Vulkan Slang shaders.");
    ImGui::Spacing();

    if (ImGui::Button("Open Source File... [Ctrl+O]", ImVec2(-FLT_MIN, 30.0f))) {
      openFileDialog(FileDialogMode::OPEN_SOURCE);
    }
    if (ImGui::Button("Switch to LeetCode Arena Mode", ImVec2(-FLT_MIN, 28.0f))) {
      m_mode = UIMode::ARENA;
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Quick Samples:");
    ImGui::SameLine();
    if (ImGui::SmallButton("Binary Tree (C++)")) m_requestedFileLoad = "examples/binary_tree.cpp";
    ImGui::SameLine();
    if (ImGui::SmallButton("Bubble Sort")) m_requestedFileLoad = "examples/bubble_sort.c";
    ImGui::SameLine();
    if (ImGui::SmallButton("Two Sum")) m_requestedFileLoad = "examples/lc_two_sum.c";
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
}

// Hover hit-testing, wheel zoom, click-to-select, drag-to-pan and cursor shape.
void UIOverlay::handleCanvasInput(ImVec2 origin, ImVec2 sz) {
  ImGui::InvisibleButton("##CanvasInteraction", sz,
                         ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
  bool canvasHovered = ImGui::IsItemHovered();
  bool canvasActive  = ImGui::IsItemActive();

  ImGuiIO& io = ImGui::GetIO();
  if (canvasHovered) {
    m_hoveredNodeKey = AnimationEngine::hitTest(m_cache.layout, io.MousePos, origin, sz, m_camera);

    float wheel = m_vkCtx ? m_vkCtx->consumeScrollDeltaY() : io.MouseWheel;
    if (std::abs(wheel) > 0.001f) {
      m_autoFitCamera = false;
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
    m_autoFitCamera = false;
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
}

// Scope breadcrumb, call/return banner, narration and comparison pills.
void UIOverlay::renderCanvasHudPills(ImDrawList* dl, const ExecutionTrace& trace,
                                     const UIPlaybackState& state, ImVec2 origin, ImVec2 sz) {
  float leftHudY = origin.y + 12.0f;
  if (!trace.steps.empty() && state.current_step < trace.steps.size()) {
    const StepRecord& activeStep = trace.steps[state.current_step];
    std::string hudText = format_scope_breadcrumb(activeStep) +
                          "  |  Ln " + std::to_string(activeStep.line);
    if (!m_cache.scene.title.empty()) {
      hudText += "  |  " + m_cache.scene.title;
      if (!m_cache.scene.scope_source.empty()) {
        hudText += " (" + m_cache.scene.scope_source + ")";
      }
    }
    ImVec2 textSz = ImGui::CalcTextSize(hudText.c_str());
    ImVec2 pillMin(origin.x + 12.0f, leftHudY);
    ImVec2 pillMax(pillMin.x + textSz.x + 20.0f, pillMin.y + textSz.y + 12.0f);
    dl->AddRectFilled(pillMin, pillMax, IM_COL32(18, 22, 30, 215), 6.0f);
    dl->AddRect(pillMin, pillMax, IM_COL32(68, 132, 204, 160), 6.0f, 0, 1.0f);
    dl->AddText(ImVec2(pillMin.x + 10.0f, pillMin.y + 6.0f),
                IM_COL32(215, 228, 245, 255), hudText.c_str());
    leftHudY = pillMax.y + 6.0f;

    // Function-call / return scope transition banner at top-center
    if (state.current_step > 0) {
      const StepRecord& prevStep = trace.steps[state.current_step - 1];
      std::string scopeBanner;
      ImU32 bannerCol = IM_COL32(86, 182, 240, 255);
      if (activeStep.call_stack.size() > prevStep.call_stack.size()) {
        scopeBanner = "-> Entered " + activeStep.function_name + "()";
        if (!prevStep.function_name.empty()) {
          scopeBanner += "  (from " + prevStep.function_name + "() Ln " + std::to_string(prevStep.line) + ")";
        }
      } else if (activeStep.call_stack.size() < prevStep.call_stack.size()) {
        scopeBanner = "<- Returned to " + activeStep.function_name + "()";
        bannerCol = IM_COL32(78, 201, 176, 255);
      } else if (activeStep.function_name != prevStep.function_name && !activeStep.function_name.empty()) {
        scopeBanner = "Scope -> " + activeStep.function_name + "()";
      }
      if (!scopeBanner.empty()) {
        ImVec2 bsz = ImGui::CalcTextSize(scopeBanner.c_str());
        float bx = origin.x + (sz.x - bsz.x - 20.0f) * 0.5f;
        if (bx > pillMax.x + 12.0f) {
          draw_canvas_pill(dl, bx, origin.y + 12.0f, scopeBanner, bannerCol);
        }
      }
    }
  }

  if (!m_cache.scene.narration.empty()) {
    draw_canvas_pill(dl, origin.x + 12.0f, leftHudY, m_cache.scene.narration, IM_COL32(230, 185, 40, 255));
    leftHudY += ImGui::GetTextLineHeight() + 18.0f;
  }

  if (!m_cache.scene.compare_summary.empty()) {
    draw_canvas_pill(dl, origin.x + 12.0f, leftHudY, m_cache.scene.compare_summary, IM_COL32(86, 182, 240, 255));
  }
}

// Local Variables Island (secondary active-scope variables + mid-run value editing)
void UIOverlay::renderVariablesIsland(const StepRecord& activeStep, UIPlaybackState& state,
                                      ImVec2 origin, ImVec2 sz) {
  std::unordered_set<std::string> modSet(activeStep.delta.modified_vars.begin(),
                                         activeStep.delta.modified_vars.end());
  struct IslandVar {
    std::string name;
    std::string value;
    bool isMutated = false;
    bool isPrimitive = false;
    bool isStructured = false;
  };
  std::vector<IslandVar> islandVars;
  for (const auto& v : activeStep.variables) {
    if (v.first == m_cache.scene.title) continue;
    if (v.first == "(Return Value)") continue;
    IslandVar iv;
    iv.name = v.first;
    iv.value = v.second.to_string();
    if (iv.value.size() > 22) iv.value = iv.value.substr(0, 19) + "...";
    iv.isMutated = modSet.count(v.first) > 0;
    iv.isPrimitive = (v.second.kind == ValueKind::PRIMITIVE);
    iv.isStructured = (v.second.kind == ValueKind::ARRAY || v.second.kind == ValueKind::STRUCT);
    islandVars.push_back(std::move(iv));
  }

  // Check if any mutated node in the current main DS is panned/zoomed off-screen
  bool hasOffScreenMut = false;
  ImVec2 offScreenWorld(0.0f, 0.0f);
  for (const auto& nd : m_cache.layout.nodes) {
    if (nd.isMutated > 0.5f) {
      ImVec2 sp = AnimationEngine::worldToScreen(nd.currPos[0], nd.currPos[1], origin, sz, m_camera);
      if (sp.x < origin.x + 8.0f || sp.x > origin.x + sz.x - 8.0f ||
          sp.y < origin.y + 8.0f || sp.y > origin.y + sz.y - 8.0f) {
        hasOffScreenMut = true;
        offScreenWorld = ImVec2(nd.currPos[0], nd.currPos[1]);
        break;
      }
    }
  }

  if (!islandVars.empty() || hasOffScreenMut) {
    float popW = 286.0f;
    size_t shownCount = std::min<size_t>(islandVars.size(), 5);
    bool editingActive = !m_editVarName.empty();
    float popH = 42.0f + static_cast<float>(std::max<size_t>(shownCount, 1)) * 22.0f +
                 (editingActive ? 32.0f : 0.0f);
    ImGui::SetCursorScreenPos(ImVec2(origin.x + sz.x - popW - 12.0f,
                                     origin.y + sz.y - popH - 12.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.105f, 0.120f, 0.155f, 0.94f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.275f, 0.450f, 0.650f, 0.85f));
    ImGui::BeginChild("VariablesIsland", ImVec2(popW, popH), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::TextColored(theme::Accent,
                       hasOffScreenMut ? "Variables  [Off-Screen]" : "Variables Island");
    if (hasOffScreenMut) {
      ImGui::SameLine(popW - 54.0f);
      if (ImGui::SmallButton("Pan")) {
        m_autoFitCamera = false;
        m_camera.panX = offScreenWorld.x;
        m_camera.panY = offScreenWorld.y;
      }
    }
    ImGui::Separator();
    if (islandVars.empty()) {
      ImGui::TextDisabled("Mutated node is outside view.");
    } else {
      for (size_t li = 0; li < shownCount; ++li) {
        const auto& iv = islandVars[li];
        std::string lbl = iv.name + " = " + iv.value;
        if (iv.isMutated) {
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.950f, 0.780f, 0.250f, 1.0f));
        }
        if (iv.isPrimitive) {
          if (ImGui::Selectable((lbl + "##iv" + std::to_string(li)).c_str(),
                                m_editVarName == iv.name,
                                ImGuiSelectableFlags_AllowDoubleClick)) {
            m_editVarName = iv.name;
            std::snprintf(m_editVarBuf, sizeof(m_editVarBuf), "%s", iv.value.c_str());
          }
          if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to edit %s mid-run", iv.name.c_str());
        } else if (iv.isStructured) {
          if (ImGui::Selectable((lbl + " [watch]##iv" + std::to_string(li)).c_str(), false)) {
            state.selected_data_structure = iv.name;
            m_needsFitCamera = true;
          }
        } else {
          ImGui::TextUnformatted(lbl.c_str());
        }
        if (iv.isMutated) ImGui::PopStyleColor();
      }
      if (islandVars.size() > shownCount) {
        ImGui::TextDisabled("+%zu more in Inspector -> Vars", islandVars.size() - shownCount);
      }
    }

    if (editingActive) {
      ImGui::Separator();
      ImGui::TextColored(theme::Teal, "%s =", m_editVarName.c_str());
      ImGui::SameLine();
      ImGui::SetNextItemWidth(100.0f);
      bool enterHit = ImGui::InputText("##MidRunEditVal", m_editVarBuf, sizeof(m_editVarBuf),
                                       ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      if (ImGui::SmallButton("Apply") || enterHit) {
        if (m_editVarBuf[0] != '\0') {
          m_pendingMidRunEdit = {state.current_step, m_editVarName, m_editVarBuf, true};
        }
        m_editVarName.clear();
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("x##CancelEdit")) {
        m_editVarName.clear();
      }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
  }
}

// Fit / auto-fit / 1:1 camera buttons in the bottom-left corner.
void UIOverlay::renderCanvasCameraHud(ImVec2 origin, ImVec2 sz) {
  ImGui::SetCursorScreenPos(ImVec2(origin.x + 12.0f, origin.y + sz.y - 36.0f));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.095f, 0.110f, 0.140f, 0.88f));
  ImGui::BeginChild("CanvasCameraHUD", ImVec2(170.0f, 26.0f), true, ImGuiWindowFlags_NoScrollbar);
  if (ImGui::SmallButton("Fit")) m_needsFitCamera = true;
  ImGui::SameLine();
  if (ImGui::SmallButton(m_autoFitCamera ? "Auto:On" : "Auto:Off")) {
    m_autoFitCamera = !m_autoFitCamera;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("1:1")) {
    m_autoFitCamera = false;
    m_camera.zoom = 1.0f;
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Tabbed Inspector Drawer
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderInspectorDrawer(const StepRecord& step, float width, float height) {
  ImGui::BeginChild("InspectorDrawer", ImVec2(width, height), true);

  ImGui::TextColored(theme::Accent, "INSPECTOR");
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

  const std::string q = crix::to_lower(m_commandFilter);

  std::vector<CommandAction> actions = buildCommands(trace, state);
  for (const auto& c : candidatesForStep(step, trace, state.current_step)) {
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
    const std::string full = crix::to_lower(a.category + " " + a.name + " " + a.shortcut);
    if (!q.empty() && full.find(q) == std::string::npos) continue;
    std::string line = "[" + a.category + "]  " + a.name;
    if (ImGui::Selectable(line.c_str(), false)) {
      a.execute();
      closeCommandPalette();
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
    closeCommandPalette();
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
    for (const auto& cmd : buildCommands(trace, state)) {
      if (cmd.key == ImGuiKey_None) continue;
      if (cmd.ctrl != io.KeyCtrl) continue;
      if (ImGui::IsKeyPressed(cmd.key, cmd.repeat)) cmd.execute();
    }
  }

  const StepRecord emptyStep{};
  const StepRecord& cur = trace.steps.empty() ? emptyStep : trace.steps[state.current_step];

  renderTopControlBar(cur, trace, state);

  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float dockH    = isCompact ? 36.0f : 44.0f;
  float totalH = ImGui::GetContentRegionAvail().y - dockH - (isCompact ? 4.0f : 6.0f);
  float totalW = ImGui::GetContentRegionAvail().x;
  float inspW  = isCompact ? 310.0f : 350.0f;
  float canvasW = m_inspectorOpen ? (totalW - inspW - (isCompact ? 6.0f : 8.0f)) : totalW;

  renderAnimationCanvasPane(trace, state, canvasW, totalH);
  if (m_inspectorOpen) {
    ImGui::SameLine();
    renderInspectorDrawer(cur, inspW, totalH);
  }

  renderBottomMediaDock(state);

  renderCommandPalette(cur, trace, state);
}
