#include "visualizer/anim_engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace {
constexpr ImU32 TextHighlight = IM_COL32(255, 255, 255, 255);

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

inline void lerp2(float out[2], const float a[2], const float b[2], float t) {
  out[0] = lerp(a[0], b[0], t);
  out[1] = lerp(a[1], b[1], t);
}
} // namespace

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
  float ease = easeSmooth(animationProgress);
  std::vector<EdgeInstanceData> out;
  out.reserve(layout.animatedEdges.size());
  for (const auto &ae : layout.animatedEdges) {
    EdgeInstanceData e{};
    if (ae.isNew) {
      // Grow newly created edge smoothly from p0 toward currP1
      e.p0[0] = ae.currP0[0];
      e.p0[1] = ae.currP0[1];
      lerp2(e.ctrl, ae.currP0, ae.currCtrl, ease);
      lerp2(e.p1, ae.currP0, ae.currP1, ease);
    } else {
      lerp2(e.p0, ae.prevP0, ae.currP0, ease);
      lerp2(e.ctrl, ae.prevCtrl, ae.currCtrl, ease);
      lerp2(e.p1, ae.prevP1, ae.currP1, ease);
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
    float wx = moved ? lerp(po.prevX, po.currX, ease) : po.currX;
    float wy = moved ? lerp(po.prevY, po.currY, ease) : po.currY;
    ImVec2 sp = worldToScreen(wx, wy, canvasOrigin, canvasSize, camera);

    ImVec2 tsz = ImGui::CalcTextSize(po.name.c_str());
    drawList->AddText(ImVec2(sp.x - tsz.x * 0.5f, sp.y - tsz.y * 0.5f),
                      TextHighlight, po.name.c_str());
  }

  for (const auto &cmd : layout.texts) {
    float wx = lerp(cmd.prevWorldX, cmd.worldX, ease);
    float wy = lerp(cmd.prevWorldY, cmd.worldY, ease);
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
