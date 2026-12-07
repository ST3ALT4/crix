#include "visualizer/ui_overlay.h"
#include "visualizer/explorer_panels.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <sstream>
#include <unordered_set>

void UIOverlay::renderBottomMediaDock(UIPlaybackState& state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float dockH = isCompact ? 36.0f : 44.0f;
  ImGui::BeginChild("BottomMediaDock", ImVec2(0, dockH), true, ImGuiWindowFlags_NoScrollbar);

  float btnH = isCompact ? 24.0f : 28.0f;

  if (ImGui::Button("|<< [R]", ImVec2(62, btnH))) state.restart = true;
  ImGui::SameLine();
  if (ImGui::Button("< [J]", ImVec2(52, btnH))) state.step_backward = true;
  ImGui::SameLine();

  const char* ppLabel = state.is_paused ? "Play [Space]" : "Pause [Space]";
  ImGui::PushStyleColor(ImGuiCol_Button,
      !state.is_paused ? ImVec4(0.110f, 0.560f, 0.920f, 0.90f)
                       : ImVec4(0.185f, 0.200f, 0.235f, 1.0f));
  if (ImGui::Button(ppLabel, ImVec2(isCompact ? 105.0f : 118.0f, btnH))) {
    state.is_paused = !state.is_paused;
  }
  ImGui::PopStyleColor();
  ImGui::SameLine();

  if (ImGui::Button("[L] >", ImVec2(56, btnH))) state.step_forward = true;
  ImGui::SameLine();

  float speedMult = 0.85f / std::max(state.step_duration, 0.05f);
  if (ImGui::Button("-##SpeedDown", ImVec2(26, btnH))) {
    speedMult = std::max(0.25f, speedMult * 0.75f);
    state.step_duration = 0.85f / speedMult;
    state.transition_duration = std::clamp(state.step_duration * 0.40f, 0.12f, 0.45f);
  }
  ImGui::SameLine(0, 4);
  char speedBuf[16];
  std::snprintf(speedBuf, sizeof(speedBuf), "%.2gx", speedMult);
  ImGui::Text("%s", speedBuf);
  ImGui::SameLine(0, 4);
  if (ImGui::Button("+##SpeedUp", ImVec2(26, btnH))) {
    speedMult = std::min(8.0f, speedMult * 1.3333f);
    state.step_duration = 0.85f / speedMult;
    state.transition_duration = std::clamp(state.step_duration * 0.40f, 0.12f, 0.45f);
  }
  ImGui::SameLine();

  ImGui::PushStyleColor(ImGuiCol_Button,
      state.adaptive_speed ? ImVec4(0.145f, 0.435f, 0.380f, 0.90f)
                           : ImVec4(0.185f, 0.200f, 0.235f, 1.0f));
  if (ImGui::Button(state.adaptive_speed ? "Adaptive:On" : "Adaptive:Off",
                    ImVec2(isCompact ? 86.0f : 96.0f, btnH))) {
    state.adaptive_speed = !state.adaptive_speed;
  }
  ImGui::PopStyleColor();
  if (!state.is_paused && !state.pace_reason.empty() && state.step_speed_factor > 1.1f) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.900f, 0.720f, 0.160f, 1.0f), "%s", state.pace_reason.c_str());
  }
  ImGui::SameLine();

  float barW = ImGui::GetContentRegionAvail().x - 8.0f;
  if (barW > 80.0f) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float barH = 10.0f;
    float yOff = (btnH - barH) * 0.5f;
    ImVec2 bMin(p.x, p.y + yOff);
    ImVec2 bMax(p.x + barW, p.y + yOff + barH);

    ImGui::InvisibleButton("##SeekBar", ImVec2(barW, btnH));
    bool hovered = ImGui::IsItemHovered();
    bool active  = ImGui::IsItemActive();

    float maxSteps = state.total_steps > 1 ? static_cast<float>(state.total_steps - 1) : 1.0f;
    float frac = state.total_steps > 1
        ? std::clamp((static_cast<float>(state.current_step) +
                      (state.is_paused ? 0.0f : state.animation_progress)) / maxSteps, 0.0f, 1.0f)
        : 0.0f;

    if (active && state.total_steps > 1) {
      float mouseFrac = std::clamp((ImGui::GetIO().MousePos.x - bMin.x) / barW, 0.0f, 1.0f);
      state.scrub_target = static_cast<size_t>(std::round(mouseFrac * maxSteps));
      state.scrubbed = true;
      frac = mouseFrac;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(bMin, bMax, IM_COL32(45, 50, 60, 255), 5.0f);
    if (frac > 0.0f) {
      dl->AddRectFilled(bMin, ImVec2(bMin.x + barW * frac, bMax.y),
                        IM_COL32(28, 143, 235, 255), 5.0f);
    }
    if (hovered || active) {
      float hx = bMin.x + barW * frac;
      dl->AddCircleFilled(ImVec2(hx, (bMin.y + bMax.y) * 0.5f), 6.5f,
                          IM_COL32(230, 240, 255, 255));
    }
  }
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Status Bar & Command Palette
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderStatusBar(const std::string& complexity, const std::string& topology) {
  std::string lspStat, dapStat;
  bool lspOk;
  {
    std::lock_guard<std::mutex> lk(m_statusMutex);
    lspStat = m_lspStatus;
    dapStat = m_dapStatus;
    lspOk   = m_lspActive;
  }

  const float barH = 22.0f;
  ImGui::BeginChild("StatusBar", ImVec2(0, barH), false, ImGuiWindowFlags_NoScrollbar);
  ImGui::Separator();
  if (lspOk) ImGui::TextColored(ImVec4(0.306f, 0.788f, 0.690f, 1.0f), "[LSP: %s]", lspStat.c_str());
  else       ImGui::TextDisabled("[LSP: %s]", lspStat.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled("|  DAP: %s  |  Topology: %s  |  Big-O: %s  |  Drag/Wheel: Pan/Zoom  [F]: Fit",
      dapStat.c_str(),
      topology.empty() ? "-" : topology.c_str(),
      complexity.empty() ? "-" : complexity.c_str());
  ImGui::EndChild();
}

struct CommandAction {
  std::string category, name, shortcut;
  std::function<void()> execute;
};

