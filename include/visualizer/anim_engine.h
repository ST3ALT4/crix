#ifndef ANIM_ENGINE_H
#define ANIM_ENGINE_H

#include "visualizer/visual_model.h"
#include <imgui.h>

// Modular, project-agnostic animation & visualization renderer.
// Draws generic VisualScenes using 100% solid colors and adaptive layouts.
enum class DensityMode {
  COMPACT,
  COMFORTABLE
};

class AnimationEngine {
public:
  AnimationEngine() = default;
  ~AnimationEngine() = default;

  // Render a visual scene into the current ImGui window / canvas area
  void renderScene(ImDrawList *drawList, const VisualScene &scene,
                   ImVec2 canvasOrigin, ImVec2 canvasSize,
                   float animationProgress,
                   DensityMode density = DensityMode::COMFORTABLE);

private:
  void renderArrayLayout(ImDrawList *drawList, const VisualScene &scene,
                         ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderLinkedListLayout(ImDrawList *drawList, const VisualScene &scene,
                              ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderBinaryTreeLayout(ImDrawList *drawList, const VisualScene &scene,
                              ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderGrid2DLayout(ImDrawList *drawList, const VisualScene &scene,
                          ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderRecursionTreeLayout(ImDrawList *drawList, const VisualScene &scene,
                                 ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderStackLayout(ImDrawList *drawList, const VisualScene &scene,
                         ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderQueueLayout(ImDrawList *drawList, const VisualScene &scene,
                         ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderHashMapLayout(ImDrawList *drawList, const VisualScene &scene,
                          ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderGeneralTreeLayout(ImDrawList *drawList, const VisualScene &scene,
                               ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderStructLayout(ImDrawList *drawList, const VisualScene &scene,
                          ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderPointerLayout(ImDrawList *drawList, const VisualScene &scene,
                           ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderScalarLayout(ImDrawList *drawList, const VisualScene &scene,
                          ImVec2 origin, ImVec2 size, float progress, DensityMode density);
  void renderEmptyState(ImDrawList *drawList, ImVec2 origin, ImVec2 size);
};

#endif // ANIM_ENGINE_H
