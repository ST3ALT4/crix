#ifndef ANIM_ENGINE_H
#define ANIM_ENGINE_H

#include "visualizer/scene_renderer.h"
#include "visualizer/visual_model.h"
#include <imgui.h>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

enum class DensityMode {
  COMPACT,
  COMFORTABLE
};

struct TextOverlayCmd {
  float prevWorldX = 0.0f;
  float prevWorldY = 0.0f;
  float worldX = 0.0f;
  float worldY = 0.0f;
  ImU32 color = IM_COL32(204, 204, 204, 255);
  std::string text;
  bool centered = true;
  bool isNew = false;
};

struct AnimatedEdge {
  std::string key;
  float prevP0[2]   = {0.0f, 0.0f};
  float prevCtrl[2] = {0.0f, 0.0f};
  float prevP1[2]   = {0.0f, 0.0f};
  float currP0[2]   = {0.0f, 0.0f};
  float currCtrl[2] = {0.0f, 0.0f};
  float currP1[2]   = {0.0f, 0.0f};
  float thickness   = 1.8f;
  float hasArrow    = 1.0f;
  float color[4]    = {0.11f, 0.56f, 0.92f, 1.0f};
  float flowSpeed   = 0.0f;
  float isMutated   = 0.0f;
  bool  isNew       = false;
};

struct InteractiveNodeHitbox {
  std::string key;
  std::string label;
  std::string value;
  float minX = 0.0f, minY = 0.0f;
  float maxX = 0.0f, maxY = 0.0f;
};

struct PointerOverlay {
  std::string name;
  float prevX = 0.0f, prevY = 0.0f;
  float currX = 0.0f, currY = 0.0f;
  float w = 0.0f, h = 0.0f;
  ImU32 color = 0;
};

struct BuiltLayout {
  std::vector<NodeInstanceData> nodes;
  std::vector<EdgeInstanceData> edges;
  std::vector<AnimatedEdge> animatedEdges;
  std::vector<TextOverlayCmd> texts;
  std::vector<PointerOverlay> pointerOverlays;
  std::vector<InteractiveNodeHitbox> hitboxes;

  float boundsMinX = -200.0f, boundsMinY = -120.0f;
  float boundsMaxX =  200.0f, boundsMaxY =  120.0f;
};

class AnimationEngine {
public:
  struct EdgeEndpoints {
    float p0[2];
    float ctrl[2];
    float p1[2];
  };

  AnimationEngine() = default;
  ~AnimationEngine() = default;

  // Build world-space GPU geometry + hitboxes + text overlays for the current step
  BuiltLayout buildLayout(const VisualScene &scene,
                          DensityMode density,
                          const std::string &hoveredKey,
                          const std::string &selectedKey,
                          bool recordStepTransition);

  // Render crisp font labels and overlays aligned to the Vulkan Camera2D transform
  void renderTextOverlays(ImDrawList *drawList,
                          const BuiltLayout &layout,
                          ImVec2 canvasOrigin,
                          ImVec2 canvasSize,
                          const Camera2D &camera,
                          float animationProgress);

  // Clear stored previous-step positions (e.g. on scrub/restart/new trace)
  void resetTransitions();

  // Smoothstep easing matching node_sdf.slang
  static float easeSmooth(float p);

  // Evaluate interpolated EdgeInstanceData at animationProgress in [0, 1]
  static std::vector<EdgeInstanceData> evaluateEdges(const BuiltLayout &layout,
                                                     float animationProgress);

  // Fit Camera2D nicely to the built layout bounds inside canvasSize
  static Camera2D computeFitCamera(const BuiltLayout &layout, ImVec2 canvasSize);

  // Coordinate conversions shared with Vulkan Slang shaders
  static ImVec2 worldToScreen(float wx, float wy,
                              ImVec2 canvasOrigin, ImVec2 canvasSize,
                              const Camera2D &camera);
  static ImVec2 screenToWorld(ImVec2 screenPos,
                              ImVec2 canvasOrigin, ImVec2 canvasSize,
                              const Camera2D &camera);

  // Hit-test cursor in screen space against world-space node hitboxes
  static std::string hitTest(const BuiltLayout &layout,
                             ImVec2 mouseScreen,
                             ImVec2 canvasOrigin, ImVec2 canvasSize,
                             const Camera2D &camera);

private:
  std::unordered_map<std::string, std::pair<float, float>> m_prevCenters;
  std::unordered_map<std::string, std::pair<float, float>> m_prevSizes;
  std::unordered_map<std::string, std::pair<float, float>> m_currCenters;
  std::unordered_map<std::string, std::pair<float, float>> m_currSizes;
  std::unordered_map<std::string, EdgeEndpoints> m_prevEdges;
  std::unordered_map<std::string, EdgeEndpoints> m_currEdges;
};

#endif // ANIM_ENGINE_H
