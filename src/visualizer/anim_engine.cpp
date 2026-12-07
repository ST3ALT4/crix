#include "visualizer/anim_engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace DevTokens {
static constexpr ImU32 AccentYellow  = IM_COL32(230, 185, 40, 255);
static constexpr ImU32 AccentCyan    = IM_COL32(86, 182, 240, 255);
static constexpr ImU32 TextPrimary   = IM_COL32(226, 232, 240, 255);
static constexpr ImU32 TextHighlight = IM_COL32(255, 255, 255, 255);
static constexpr ImU32 TextMuted     = IM_COL32(148, 163, 184, 255);
static constexpr ImU32 TextDim       = IM_COL32(100, 116, 139, 255);

struct Color4 { float r, g, b, a; };
static constexpr Color4 CardBg       = {0.165f, 0.180f, 0.215f, 1.0f};
static constexpr Color4 CardBgActive = {0.195f, 0.220f, 0.275f, 1.0f};
static constexpr Color4 CardBgDim    = {0.105f, 0.112f, 0.132f, 0.85f};
static constexpr Color4 CardBgMut    = {0.265f, 0.125f, 0.145f, 1.0f};
static constexpr Color4 PanelBg      = {0.130f, 0.145f, 0.175f, 0.96f};
static constexpr Color4 BorderSubtle = {0.275f, 0.315f, 0.385f, 1.0f};
static constexpr Color4 BorderDim    = {0.180f, 0.200f, 0.240f, 1.0f};
static constexpr Color4 BorderBlue   = {0.110f, 0.560f, 0.920f, 1.0f};
static constexpr Color4 BorderYellow = {0.900f, 0.720f, 0.160f, 1.0f};
static constexpr Color4 BorderRed    = {0.957f, 0.278f, 0.340f, 1.0f};

static const Color4 SemanticPtrColors[] = {
    {0.110f, 0.560f, 0.920f, 1.0f},
    {0.337f, 0.710f, 0.940f, 1.0f},
    {0.900f, 0.720f, 0.160f, 1.0f},
    {0.306f, 0.788f, 0.690f, 1.0f},
    {0.773f, 0.525f, 0.753f, 1.0f},
};
static constexpr size_t NumPtrColors = 5;
} // namespace DevTokens

static void setRgba(float dst[4], DevTokens::Color4 c) {
  dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = c.a;
}

static void expandBounds(BuiltLayout &L, float minX, float minY, float maxX, float maxY) {
  L.boundsMinX = std::min(L.boundsMinX, minX);
  L.boundsMinY = std::min(L.boundsMinY, minY);
  L.boundsMaxX = std::max(L.boundsMaxX, maxX);
  L.boundsMaxY = std::max(L.boundsMaxY, maxY);
}

ImVec2 AnimationEngine::worldToScreen(float wx, float wy,
                                      ImVec2 canvasOrigin, ImVec2 canvasSize,
                                      const Camera2D &camera) {
  float zoom = std::max(camera.zoom, 0.1f);
  return ImVec2(
      canvasOrigin.x + canvasSize.x * 0.5f + (wx - camera.panX) * zoom,
      canvasOrigin.y + canvasSize.y * 0.5f + (wy - camera.panY) * zoom);
}

ImVec2 AnimationEngine::screenToWorld(ImVec2 screenPos,
                                      ImVec2 canvasOrigin, ImVec2 canvasSize,
                                      const Camera2D &camera) {
  float zoom = std::max(camera.zoom, 0.1f);
  return ImVec2(
      (screenPos.x - canvasOrigin.x - canvasSize.x * 0.5f) / zoom + camera.panX,
      (screenPos.y - canvasOrigin.y - canvasSize.y * 0.5f) / zoom + camera.panY);
}

Camera2D AnimationEngine::computeFitCamera(const BuiltLayout &layout, ImVec2 canvasSize) {
  Camera2D cam{};
  float bw = std::max(layout.boundsMaxX - layout.boundsMinX, 80.0f);
  float bh = std::max(layout.boundsMaxY - layout.boundsMinY, 80.0f);
  cam.panX = (layout.boundsMinX + layout.boundsMaxX) * 0.5f;
  cam.panY = (layout.boundsMinY + layout.boundsMaxY) * 0.5f;
  float padW = std::max(canvasSize.x - 80.0f, 120.0f);
  float padH = std::max(canvasSize.y - 80.0f, 120.0f);
  float fitZoom = std::min(padW / bw, padH / bh);
  cam.zoom = std::clamp(fitZoom, 0.35f, 1.35f);
  return cam;
}

std::string AnimationEngine::hitTest(const BuiltLayout &layout,
                                     ImVec2 mouseScreen,
                                     ImVec2 canvasOrigin, ImVec2 canvasSize,
                                     const Camera2D &camera) {
  ImVec2 w = screenToWorld(mouseScreen, canvasOrigin, canvasSize, camera);
  for (auto it = layout.hitboxes.rbegin(); it != layout.hitboxes.rend(); ++it) {
    if (w.x >= it->minX && w.x <= it->maxX && w.y >= it->minY && w.y <= it->maxY) {
      return it->key;
    }
  }
  return "";
}

void AnimationEngine::resetTransitions() {
  m_prevCenters.clear();
  m_prevSizes.clear();
  m_currCenters.clear();
  m_currSizes.clear();
  m_prevEdges.clear();
  m_currEdges.clear();
}

float AnimationEngine::easeSmooth(float p) {
  float t = std::clamp(p, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

std::vector<EdgeInstanceData>
AnimationEngine::evaluateEdges(const BuiltLayout &layout, float animationProgress) {
  if (layout.animatedEdges.empty()) {
    return layout.edges;
  }
  float ease = easeSmooth(animationProgress);
  std::vector<EdgeInstanceData> out;
  out.reserve(layout.animatedEdges.size());
  for (const auto &ae : layout.animatedEdges) {
    EdgeInstanceData e{};
    if (ae.isNew) {
      // Grow newly created edge smoothly from p0 toward currP1
      e.p0[0] = ae.currP0[0];
      e.p0[1] = ae.currP0[1];
      e.ctrl[0] = ae.currP0[0] + (ae.currCtrl[0] - ae.currP0[0]) * ease;
      e.ctrl[1] = ae.currP0[1] + (ae.currCtrl[1] - ae.currP0[1]) * ease;
      e.p1[0] = ae.currP0[0] + (ae.currP1[0] - ae.currP0[0]) * ease;
      e.p1[1] = ae.currP0[1] + (ae.currP1[1] - ae.currP0[1]) * ease;
    } else {
      e.p0[0]   = ae.prevP0[0]   + (ae.currP0[0]   - ae.prevP0[0])   * ease;
      e.p0[1]   = ae.prevP0[1]   + (ae.currP0[1]   - ae.prevP0[1])   * ease;
      e.ctrl[0] = ae.prevCtrl[0] + (ae.currCtrl[0] - ae.prevCtrl[0]) * ease;
      e.ctrl[1] = ae.prevCtrl[1] + (ae.currCtrl[1] - ae.prevCtrl[1]) * ease;
      e.p1[0]   = ae.prevP1[0]   + (ae.currP1[0]   - ae.prevP1[0])   * ease;
      e.p1[1]   = ae.prevP1[1]   + (ae.currP1[1]   - ae.prevP1[1])   * ease;
    }
    e.thickness = ae.thickness;
    e.hasArrow  = ae.hasArrow;
    e.color[0]  = ae.color[0];
    e.color[1]  = ae.color[1];
    e.color[2]  = ae.color[2];
    e.color[3]  = ae.isNew ? (ae.color[3] * std::clamp(ease * 1.25f, 0.0f, 1.0f)) : ae.color[3];
    e.flowSpeed = ae.flowSpeed;
    e.isMutated = ae.isMutated;
    out.push_back(e);
  }
  return out;
}

void AnimationEngine::renderTextOverlays(ImDrawList *drawList,
                                         const BuiltLayout &layout,
                                         ImVec2 canvasOrigin,
                                         ImVec2 canvasSize,
                                         const Camera2D &camera,
                                         float animationProgress) {
  float ease = easeSmooth(animationProgress);

  drawList->PushClipRect(
      canvasOrigin,
      ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y),
      true);

  // Per-pointer overlays: interpolate using the exact same smoothstep as node_sdf.slang
  for (const auto &po : layout.pointerOverlays) {
    bool moved = (po.prevX != po.currX) || (po.prevY != po.currY);
    float wx = moved ? (po.prevX + (po.currX - po.prevX) * ease) : po.currX;
    float wy = moved ? (po.prevY + (po.currY - po.prevY) * ease) : po.currY;
    ImVec2 sp = worldToScreen(wx, wy, canvasOrigin, canvasSize, camera);

    ImVec2 tsz = ImGui::CalcTextSize(po.name.c_str());
    drawList->AddText(ImVec2(sp.x - tsz.x * 0.5f, sp.y - tsz.y * 0.5f),
                      DevTokens::TextHighlight, po.name.c_str());
  }

  for (const auto &cmd : layout.texts) {
    float wx = cmd.prevWorldX + (cmd.worldX - cmd.prevWorldX) * ease;
    float wy = cmd.prevWorldY + (cmd.worldY - cmd.prevWorldY) * ease;
    ImVec2 sp = worldToScreen(wx, wy, canvasOrigin, canvasSize, camera);
    if (sp.x < canvasOrigin.x - 160.0f || sp.x > canvasOrigin.x + canvasSize.x + 160.0f ||
        sp.y < canvasOrigin.y - 60.0f  || sp.y > canvasOrigin.y + canvasSize.y + 60.0f) {
      continue;
    }
    ImVec2 tsz = ImGui::CalcTextSize(cmd.text.c_str());
    if (cmd.centered) {
      sp.x -= tsz.x * 0.5f;
      sp.y -= tsz.y * 0.5f;
    } else {
      sp.y -= tsz.y * 0.5f;
    }
    ImU32 col = cmd.color;
    uint32_t a = (col >> IM_COL32_A_SHIFT) & 0xFF;
    float fadeFactor = cmd.isNew ? ease : (0.70f + 0.30f * ease);
    uint32_t fadedA = static_cast<uint32_t>(a * fadeFactor);
    col = (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (fadedA << IM_COL32_A_SHIFT);
    drawList->AddText(sp, col, cmd.text.c_str());
  }

  drawList->PopClipRect();
}
