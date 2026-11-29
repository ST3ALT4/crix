#include "visualizer/anim_engine.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>

// ─────────────────────────────────────────────────────────────────────────────
// Concrete Developer Tool Design Tokens (The "Terminal Test" Aesthetic)
// ─────────────────────────────────────────────────────────────────────────────
namespace DevTokens {
// Base Neutral Chrome Palette (Dark Modern)
static constexpr ImU32 CanvasBg        = IM_COL32(30, 30, 30, 255);     // #1e1e1e (editor / canvas)
static constexpr ImU32 PanelBg         = IM_COL32(37, 37, 38, 255);     // #252526 (panels / drawer)
static constexpr ImU32 CardBg          = IM_COL32(45, 45, 48, 255);     // #2d2d30 (cards / elements)
static constexpr ImU32 CardBgActive    = IM_COL32(51, 51, 55, 255);     // #333337 (active card step)
static constexpr ImU32 BorderSubtle    = IM_COL32(62, 62, 66, 255);     // #3e3e42 (subtle 1px border)

// Semantic Accents (Carrying syntax weight, < 10% screen coverage)
static constexpr ImU32 AccentBlue      = IM_COL32(0, 122, 204, 255);    // #007acc (info / primary pointer / focus)
static constexpr ImU32 AccentCyan      = IM_COL32(86, 156, 214, 255);   // #569cd6 (links / secondary pointers)
static constexpr ImU32 AccentYellow    = IM_COL32(204, 167, 0, 255);    // #cca700 (warning / pivot / mid)
static constexpr ImU32 AccentRed       = IM_COL32(244, 71, 71, 255);    // #f44747 (mutation / destructive)
static constexpr ImU32 AccentGreen     = IM_COL32(78, 201, 176, 255);   // #4ec9b0 (success / pass / return)
static constexpr ImU32 AccentPurple    = IM_COL32(197, 134, 192, 255);  // #c586c0 (active / special)

// Mutation Highlight (Redundancy: subtle dark red step + red border + '*' glyph)
static constexpr ImU32 MutatedCardBg   = IM_COL32(56, 28, 28, 255);     // subtle dark red step
static constexpr ImU32 MutatedBorder   = IM_COL32(244, 71, 71, 255);    // #f44747

// High-Contrast Content Typography (Aiming for >= 7:1)
static constexpr ImU32 TextPrimary     = IM_COL32(204, 204, 204, 255);  // #cccccc (primary data)
static constexpr ImU32 TextHighlight   = IM_COL32(255, 255, 255, 255);  // #ffffff (emphasized data)
static constexpr ImU32 TextMuted       = IM_COL32(150, 150, 150, 255);  // #969696 (labels / prose)
static constexpr ImU32 TextDim         = IM_COL32(110, 118, 129, 255);  // #6e7681 (indices / comments)

static const ImU32 SemanticPointers[] = {
    AccentBlue,
    AccentCyan,
    AccentYellow,
    AccentGreen,
    AccentPurple,
};
static constexpr size_t NumPointers = 5;
} // namespace DevTokens

void AnimationEngine::renderScene(ImDrawList *drawList, const VisualScene &scene,
                                  ImVec2 canvasOrigin, ImVec2 canvasSize,
                                  float animationProgress,
                                  DensityMode density) {
  if (scene.is_empty || scene.nodes.empty()) {
    renderEmptyState(drawList, canvasOrigin, canvasSize);
    return;
  }

  // Draw flat canvas background (#1e1e1e)
  drawList->AddRectFilled(canvasOrigin,
                          ImVec2(canvasOrigin.x + canvasSize.x,
                                 canvasOrigin.y + canvasSize.y),
                          DevTokens::CanvasBg, 0.0f);
  // 1px subtle border (#3e3e42)
  drawList->AddRect(canvasOrigin,
                    ImVec2(canvasOrigin.x + canvasSize.x,
                           canvasOrigin.y + canvasSize.y),
                    DevTokens::BorderSubtle, 0.0f, 0, 1.0f);

  // Scene Header — Monospace data identifiers
  if (!scene.title.empty()) {
    std::string header = scene.title;
    if (!scene.type_name.empty()) {
      header += " : " + scene.type_name;
    }
    if (!scene.graph.description.empty()) {
      header += "  [" + scene.graph.description + "]";
    }
    drawList->AddText(ImVec2(canvasOrigin.x + 16, canvasOrigin.y + 12),
                      DevTokens::TextPrimary, header.c_str());
  }

  // Check detected DSA topology
  if (scene.graph.topology == DSATopology::LINKED_LIST) {
    renderLinkedListLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::BINARY_TREE) {
    renderBinaryTreeLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::GENERAL_TREE) {
    renderGeneralTreeLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::STACK) {
    renderStackLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::QUEUE) {
    renderQueueLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::HASH_MAP) {
    renderHashMapLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::GRID_2D) {
    renderGrid2DLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }
  if (scene.graph.topology == DSATopology::RECURSION_TREE) {
    renderRecursionTreeLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    return;
  }

  // Fallback: dominant node kind
  VisualNodeKind dominantKind = scene.nodes[0].kind;
  switch (dominantKind) {
  case VisualNodeKind::ARRAY_CELL:
    renderArrayLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    break;
  case VisualNodeKind::STRUCT_RECORD:
    renderStructLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    break;
  case VisualNodeKind::POINTER_LINK:
    renderPointerLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    break;
  case VisualNodeKind::SCALAR:
  default:
    renderScalarLayout(drawList, scene, canvasOrigin, canvasSize, animationProgress, density);
    break;
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// 1D Array / Sequence Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderArrayLayout(ImDrawList *drawList,
                                        const VisualScene &scene,
                                        ImVec2 origin, ImVec2 size,
                                        float progress,
                                        DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float paddingX = isCompact ? 16.0f : 24.0f;
  const float availW = size.x - paddingX * 2.0f;
  const float maxSlotW = isCompact ? 80.0f : 100.0f;
  const float slotW = std::min(maxSlotW, availW / static_cast<float>(count));
  const float cardW = std::max(isCompact ? 36.0f : 44.0f, slotW - (isCompact ? 6.0f : 10.0f));
  const float cardH = isCompact ? 48.0f : 64.0f;
  const float totalLayoutW = static_cast<float>(count) * slotW;
  const float startX = origin.x + paddingX + (availW - totalLayoutW) * 0.5f;
  const float centerY = origin.y + size.y * 0.52f;

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float cx = startX + static_cast<float>(i) * slotW + (slotW - cardW) * 0.5f;
    float cy = centerY - cardH * 0.5f;

    ImU32 fillCol = DevTokens::CardBg;
    ImU32 borderCol = DevTokens::BorderSubtle;
    ImU32 textCol = DevTokens::TextPrimary;

    // Check sliding window bounds
    if (scene.graph.window_start != -1 && scene.graph.window_end != -1) {
      if (static_cast<int64_t>(i) < scene.graph.window_start ||
          static_cast<int64_t>(i) > scene.graph.window_end) {
        fillCol = IM_COL32(24, 24, 26, 255); // Dimmed out
        borderCol = IM_COL32(40, 40, 44, 255);
        textCol = DevTokens::TextDim;
      } else {
        fillCol = DevTokens::CardBgActive;
        borderCol = DevTokens::AccentBlue; // In-window focus
      }
    }

    // Spotlight mid / focus index (yellow accent)
    if (static_cast<int64_t>(i) == scene.graph.focus_index) {
      borderCol = DevTokens::AccentYellow;
    }

    // Redundant mutation highlight: red border + dark red fill + '*' glyph
    if (node.is_mutated) {
      fillCol = DevTokens::MutatedCardBg;
      borderCol = DevTokens::MutatedBorder;
      textCol = DevTokens::TextHighlight;
    }

    // Main Card Box (flat, 1px border)
    ImVec2 minPt(cx, cy);
    ImVec2 maxPt(cx + cardW, cy + cardH);
    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, node.is_mutated ? 2.0f : 1.0f);

    // Value text (Centered)
    ImVec2 valTextSize = ImGui::CalcTextSize(node.value.c_str());
    ImVec2 valPos(cx + (cardW - valTextSize.x) * 0.5f,
                  cy + (cardH - valTextSize.y) * 0.38f);
    drawList->AddText(valPos, textCol, node.value.c_str());

    // Redundant mutation glyph: '*' prefix in corner
    if (node.is_mutated) {
      drawList->AddText(ImVec2(cx + 4.0f, cy + 3.0f), DevTokens::AccentRed, "*");
    }

    // Monospace Index Badge below card: "[i]"
    std::string idxStr = "[" + std::to_string(i) + "]";
    ImVec2 idxSize = ImGui::CalcTextSize(idxStr.c_str());
    ImVec2 idxPos(cx + (cardW - idxSize.x) * 0.5f, cy + cardH + 6.0f);
    drawList->AddText(idxPos, DevTokens::TextDim, idxStr.c_str());
  }

  // Draw Visual Pointers (e.g. iterators 'i', 'j') above cards
  for (size_t pIdx = 0; pIdx < scene.pointers.size(); ++pIdx) {
    const auto &ptr = scene.pointers[pIdx];
    if (ptr.target_index < 0 || ptr.target_index >= static_cast<int64_t>(count))
      continue;

    float cx = startX + static_cast<float>(ptr.target_index) * slotW + (slotW - cardW) * 0.5f;
    float cardTopY = centerY - cardH * 0.5f;
    float pointerY = cardTopY - (isCompact ? 22.0f : 28.0f) - static_cast<float>(pIdx % 2) * (isCompact ? 18.0f : 22.0f);
    float arrowTipX = cx + cardW * 0.5f;

    ImU32 ptrColor = (ptr.color_rgba != 0)
                         ? ptr.color_rgba
                         : DevTokens::SemanticPointers[pIdx % DevTokens::NumPointers];

    // Pointer badge box
    std::string badgeText = ptr.label + "=" + std::to_string(ptr.target_index);
    ImVec2 badgeTextSize = ImGui::CalcTextSize(badgeText.c_str());
    float badgePadX = 6.0f;
    float badgePadY = 2.0f;
    float badgeW = badgeTextSize.x + badgePadX * 2.0f;
    float badgeH = badgeTextSize.y + badgePadY * 2.0f;
    float badgeLeft = arrowTipX - badgeW * 0.5f;

    ImVec2 bMin(badgeLeft, pointerY - badgeH);
    ImVec2 bMax(badgeLeft + badgeW, pointerY);
    drawList->AddRectFilled(bMin, bMax, DevTokens::PanelBg, 2.0f);
    drawList->AddRect(bMin, bMax, ptrColor, 2.0f, 0, 1.0f);
    drawList->AddText(ImVec2(badgeLeft + badgePadX, pointerY - badgeH + badgePadY),
                      DevTokens::TextHighlight, badgeText.c_str());

    // Downward pointer arrow glyph
    drawList->AddTriangleFilled(
        ImVec2(arrowTipX - 4.0f, pointerY),
        ImVec2(arrowTipX + 4.0f, pointerY),
        ImVec2(arrowTipX, cardTopY - 3.0f),
        ptrColor);
  }

  // Active Comparison Bracket
  if (scene.graph.compare_a >= 0 && scene.graph.compare_b >= 0 &&
      static_cast<size_t>(scene.graph.compare_a) < count &&
      static_cast<size_t>(scene.graph.compare_b) < count &&
      scene.graph.compare_a != scene.graph.compare_b) {
    float ax = startX + static_cast<float>(scene.graph.compare_a) * slotW + (slotW - cardW) * 0.5f + cardW * 0.5f;
    float bx = startX + static_cast<float>(scene.graph.compare_b) * slotW + (slotW - cardW) * 0.5f + cardW * 0.5f;
    float bracketY = centerY - cardH * 0.5f - 6.0f;
    float archY = bracketY - 10.0f;

    drawList->AddLine(ImVec2(ax, bracketY), ImVec2(ax, archY), DevTokens::AccentYellow, 1.0f);
    drawList->AddLine(ImVec2(ax, archY), ImVec2(bx, archY), DevTokens::AccentYellow, 1.0f);
    drawList->AddLine(ImVec2(bx, archY), ImVec2(bx, bracketY), DevTokens::AccentYellow, 1.0f);

    const char *cmpText = "cmp";
    ImVec2 cSize = ImGui::CalcTextSize(cmpText);
    drawList->AddText(ImVec2((ax + bx - cSize.x) * 0.5f, archY - cSize.y - 1.0f),
                      DevTokens::AccentYellow, cmpText);
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Stack Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderStackLayout(ImDrawList *drawList,
                                        const VisualScene &scene,
                                        ImVec2 origin, ImVec2 size,
                                        float progress,
                                        DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float cardW = std::min(220.0f, size.x * 0.45f);
  const float cardH = isCompact ? 26.0f : 32.0f;
  const float spacing = 4.0f;
  const float centerX = origin.x + size.x * 0.5f;
  const float baseY = origin.y + size.y - (isCompact ? 40.0f : 60.0f);

  // Stack Base boundary line
  drawList->AddLine(ImVec2(centerX - cardW * 0.55f, baseY + 8.0f),
                    ImVec2(centerX + cardW * 0.55f, baseY + 8.0f),
                    DevTokens::BorderSubtle, 2.0f);
  drawList->AddText(ImVec2(centerX - 30.0f, baseY + 12.0f), DevTokens::TextDim, "[BASE]");

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float cy = baseY - static_cast<float>(i + 1) * (cardH + spacing);
    if (cy < origin.y + 36.0f) break;

    ImVec2 minPt(centerX - cardW * 0.5f, cy);
    ImVec2 maxPt(centerX + cardW * 0.5f, cy + cardH);

    ImU32 fillCol = node.is_mutated ? DevTokens::MutatedCardBg : DevTokens::CardBg;
    ImU32 borderCol = node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle;
    ImU32 textCol = node.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;

    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

    std::string itemText = "[" + std::to_string(i) + "]  " + node.label;
    drawList->AddText(ImVec2(minPt.x + 10.0f, cy + (isCompact ? 4.0f : 7.0f)), textCol, itemText.c_str());

    // Top indicator with redundant shape glyph
    if (i == count - 1) {
      drawList->AddText(ImVec2(maxPt.x + 12.0f, cy + (isCompact ? 4.0f : 7.0f)),
                        DevTokens::AccentCyan, "◀ TOP");
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Queue Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderQueueLayout(ImDrawList *drawList,
                                        const VisualScene &scene,
                                        ImVec2 origin, ImVec2 size,
                                        float progress,
                                        DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float cardW = isCompact ? 56.0f : 70.0f;
  const float cardH = isCompact ? 38.0f : 48.0f;
  const float spacing = isCompact ? 8.0f : 12.0f;
  const float totalW = static_cast<float>(count) * (cardW + spacing);
  const float startX = origin.x + std::max(40.0f, (size.x - totalW) * 0.5f);
  const float centerY = origin.y + size.y * 0.5f;

  drawList->AddText(ImVec2(startX - 75.0f, centerY - 8.0f), DevTokens::TextMuted, "FRONT ◀");

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float cx = startX + static_cast<float>(i) * (cardW + spacing);
    if (cx + cardW > origin.x + size.x - 30.0f) break;
    float cy = centerY - cardH * 0.5f;

    ImVec2 minPt(cx, cy);
    ImVec2 maxPt(cx + cardW, cy + cardH);

    ImU32 fillCol = node.is_mutated ? DevTokens::MutatedCardBg : DevTokens::CardBg;
    ImU32 borderCol = node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle;
    ImU32 textCol = node.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;

    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

    ImVec2 tSize = ImGui::CalcTextSize(node.label.c_str());
    drawList->AddText(ImVec2(cx + (cardW - tSize.x) * 0.5f, cy + (cardH - tSize.y) * 0.42f),
                      textCol, node.label.c_str());

    std::string sub = "[" + std::to_string(i) + "]";
    drawList->AddText(ImVec2(cx + 4.0f, cy + cardH - (isCompact ? 13.0f : 16.0f)), DevTokens::TextDim, sub.c_str());
  }

  float lastX = startX + static_cast<float>(count) * (cardW + spacing);
  if (lastX + 50.0f < origin.x + size.x) {
    drawList->AddText(ImVec2(lastX + 8.0f, centerY - 8.0f), DevTokens::TextMuted, "◀ REAR");
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Hash Map Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderHashMapLayout(ImDrawList *drawList,
                                         const VisualScene &scene,
                                         ImVec2 origin, ImVec2 size,
                                         float progress,
                                         DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float cardW = std::min(360.0f, size.x - 40.0f);
  const float startX = origin.x + (size.x - cardW) * 0.5f;
  float curY = origin.y + (isCompact ? 40.0f : 55.0f);

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float itemH = isCompact ? 28.0f : 34.0f;
    if (curY + itemH > origin.y + size.y - 16.0f) break;

    ImVec2 minPt(startX, curY);
    ImVec2 maxPt(startX + cardW, curY + itemH);

    drawList->AddRectFilled(minPt, maxPt, DevTokens::CardBg, 2.0f);
    drawList->AddRect(minPt, maxPt, DevTokens::BorderSubtle, 2.0f, 0, 1.0f);

    drawList->AddText(ImVec2(startX + 12.0f, curY + (isCompact ? 6.0f : 9.0f)),
                      DevTokens::TextPrimary, node.label.c_str());
    curY += itemH + (isCompact ? 4.0f : 6.0f);
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Linked List Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderLinkedListLayout(ImDrawList *drawList,
                                            const VisualScene &scene,
                                            ImVec2 origin, ImVec2 size,
                                            float progress,
                                            DensityMode density) {
  (void)progress;
  const auto &nodes = scene.graph.nodes;
  if (nodes.empty()) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float paddingX = 32.0f;
  const float cardW = isCompact ? 85.0f : 105.0f;
  const float cardH = isCompact ? 44.0f : 54.0f;
  const float spacing = isCompact ? 44.0f : 56.0f;
  const float centerY = origin.y + size.y * 0.5f;

  std::unordered_map<std::string, ImVec2> nodeCenters;

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto &node = nodes[i];
    float cx = origin.x + paddingX + static_cast<float>(i) * (cardW + spacing);
    if (cx + cardW > origin.x + size.x) break;
    float cy = centerY - cardH * 0.5f;

    nodeCenters[node.id] = ImVec2(cx + cardW * 0.5f, cy + cardH * 0.5f);

    ImVec2 minPt(cx, cy);
    ImVec2 maxPt(cx + cardW, cy + cardH);
    ImU32 fillCol = node.is_mutated ? DevTokens::MutatedCardBg : DevTokens::CardBg;
    ImU32 borderCol = node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle;
    ImU32 textCol = node.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;

    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

    ImVec2 valSize = ImGui::CalcTextSize(node.label.c_str());
    drawList->AddText(ImVec2(cx + (cardW - valSize.x) * 0.5f, cy + (cardH - valSize.y) * 0.4f),
                      textCol, node.label.c_str());

    // Cursors (head, curr, next)
    for (size_t cIdx = 0; cIdx < node.pointer_labels.size(); ++cIdx) {
      const std::string &pName = node.pointer_labels[cIdx];
      float bY = cy - (isCompact ? 18.0f : 22.0f) - static_cast<float>(cIdx) * 16.0f;
      std::string bText = "• " + pName;
      drawList->AddText(ImVec2(cx + 4.0f, bY), DevTokens::AccentCyan, bText.c_str());
    }
  }

  // Draw Edges with arrowheads
  for (const auto &edge : scene.graph.edges) {
    auto fromIt = nodeCenters.find(edge.from_id);
    auto toIt = nodeCenters.find(edge.to_id);
    if (fromIt != nodeCenters.end() && toIt != nodeCenters.end()) {
      ImVec2 start(fromIt->second.x + cardW * 0.5f, fromIt->second.y);
      ImVec2 end(toIt->second.x - cardW * 0.5f, toIt->second.y);

      drawList->AddLine(start, end, DevTokens::AccentBlue, 1.0f);
      drawList->AddTriangleFilled(
          end,
          ImVec2(end.x - 6.0f, end.y - 3.5f),
          ImVec2(end.x - 6.0f, end.y + 3.5f),
          DevTokens::AccentBlue);

      if (!edge.label.empty()) {
        ImVec2 midPt((start.x + end.x) * 0.5f, start.y - 12.0f);
        drawList->AddText(midPt, DevTokens::TextDim, edge.label.c_str());
      }
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Binary Tree Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderBinaryTreeLayout(ImDrawList *drawList,
                                            const VisualScene &scene,
                                            ImVec2 origin, ImVec2 size,
                                            float progress,
                                            DensityMode density) {
  (void)progress;
  const auto &nodes = scene.graph.nodes;
  if (nodes.empty()) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float rootX = origin.x + size.x * 0.5f;
  const float rootY = origin.y + (isCompact ? 50.0f : 65.0f);
  const float cardW = isCompact ? 72.0f : 86.0f;
  const float cardH = isCompact ? 36.0f : 44.0f;
  const float levelH = isCompact ? 65.0f : 80.0f;

  std::unordered_map<std::string, ImVec2> nodePos;

  // Map parent edges to left and right children
  std::unordered_map<std::string, std::string> leftChild, rightChild;
  for (const auto &e : scene.graph.edges) {
    if (e.label == "left" && leftChild.find(e.from_id) == leftChild.end()) {
      leftChild[e.from_id] = e.to_id;
    } else if (rightChild.find(e.from_id) == rightChild.end()) {
      rightChild[e.from_id] = e.to_id;
    }
  }

  // BFS Queue: (id, x, y, dx_spread)
  struct QNode { std::string id; float x; float y; float dx; };
  std::vector<QNode> q;
  float initialDx = std::min(size.x * 0.22f, isCompact ? 130.0f : 160.0f);
  q.push_back({nodes[0].id, rootX, rootY, initialDx});

  std::unordered_set<std::string> placed;
  nodePos[nodes[0].id] = ImVec2(rootX, rootY);
  placed.insert(nodes[0].id);

  size_t qHead = 0;
  while (qHead < q.size()) {
    QNode curr = q[qHead++];
    float nextDx = std::max(curr.dx * 0.55f, isCompact ? 32.0f : 42.0f);

    auto lit = leftChild.find(curr.id);
    if (lit != leftChild.end() && placed.find(lit->second) == placed.end()) {
      float lx = curr.x - curr.dx;
      float ly = curr.y + levelH;
      nodePos[lit->second] = ImVec2(lx, ly);
      placed.insert(lit->second);
      q.push_back({lit->second, lx, ly, nextDx});
    }

    auto rit = rightChild.find(curr.id);
    if (rit != rightChild.end() && placed.find(rit->second) == placed.end()) {
      float rx = curr.x + curr.dx;
      float ry = curr.y + levelH;
      nodePos[rit->second] = ImVec2(rx, ry);
      placed.insert(rit->second);
      q.push_back({rit->second, rx, ry, nextDx});
    }
  }

  // Fallback for any unplaced nodes
  float fallbackY = rootY + levelH;
  for (const auto &node : nodes) {
    if (nodePos.find(node.id) == nodePos.end()) {
      nodePos[node.id] = ImVec2(rootX, fallbackY);
      fallbackY += 35.0f;
    }
  }

  // Draw Edges
  for (const auto &edge : scene.graph.edges) {
    auto fromIt = nodePos.find(edge.from_id);
    auto toIt = nodePos.find(edge.to_id);
    if (fromIt != nodePos.end() && toIt != nodePos.end()) {
      drawList->AddLine(fromIt->second, toIt->second, DevTokens::BorderSubtle, 1.0f);
    }
  }

  // Draw Nodes
  for (const auto &node : nodes) {
    auto it = nodePos.find(node.id);
    if (it == nodePos.end()) continue;

    ImVec2 center = it->second;
    ImVec2 minPt(center.x - cardW * 0.5f, center.y - cardH * 0.5f);
    ImVec2 maxPt(center.x + cardW * 0.5f, center.y + cardH * 0.5f);

    drawList->AddRectFilled(minPt, maxPt, DevTokens::CardBg, 2.0f);
    drawList->AddRect(minPt, maxPt, DevTokens::BorderSubtle, 2.0f, 0, 1.0f);

    ImVec2 tSize = ImGui::CalcTextSize(node.label.c_str());
    drawList->AddText(ImVec2(center.x - tSize.x * 0.5f, center.y - tSize.y * 0.5f),
                      DevTokens::TextPrimary, node.label.c_str());

    for (size_t cIdx = 0; cIdx < node.pointer_labels.size(); ++cIdx) {
      drawList->AddText(ImVec2(minPt.x, minPt.y - 16.0f), DevTokens::AccentCyan,
                        node.pointer_labels[cIdx].c_str());
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// General N-ary Tree Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderGeneralTreeLayout(ImDrawList *drawList,
                                              const VisualScene &scene,
                                              ImVec2 origin, ImVec2 size,
                                              float progress,
                                              DensityMode density) {
  (void)progress;
  const auto &nodes = scene.graph.nodes;
  if (nodes.empty()) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float rootX = origin.x + size.x * 0.5f;
  const float rootY = origin.y + (isCompact ? 50.0f : 65.0f);
  const float cardW = isCompact ? 65.0f : 78.0f;
  const float cardH = isCompact ? 32.0f : 40.0f;

  std::unordered_map<std::string, ImVec2> nodePos;
  nodePos[nodes[0].id] = ImVec2(rootX, rootY);

  size_t childCount = nodes.size() > 1 ? nodes.size() - 1 : 0;
  if (childCount > 0) {
    float stepW = isCompact ? 75.0f : 90.0f;
    float totalW = static_cast<float>(childCount) * stepW;
    float startX = rootX - totalW * 0.5f + stepW * 0.5f;
    for (size_t i = 1; i < nodes.size(); ++i) {
      nodePos[nodes[i].id] = ImVec2(startX + static_cast<float>(i - 1) * stepW,
                                    rootY + (isCompact ? 70.0f : 85.0f));
    }
  }

  for (const auto &edge : scene.graph.edges) {
    auto fromIt = nodePos.find(edge.from_id);
    auto toIt = nodePos.find(edge.to_id);
    if (fromIt != nodePos.end() && toIt != nodePos.end()) {
      drawList->AddLine(fromIt->second, toIt->second, DevTokens::BorderSubtle, 1.0f);
    }
  }

  for (const auto &node : nodes) {
    auto it = nodePos.find(node.id);
    if (it == nodePos.end()) continue;

    ImVec2 center = it->second;
    ImVec2 minPt(center.x - cardW * 0.5f, center.y - cardH * 0.5f);
    ImVec2 maxPt(center.x + cardW * 0.5f, center.y + cardH * 0.5f);

    drawList->AddRectFilled(minPt, maxPt, DevTokens::CardBg, 2.0f);
    drawList->AddRect(minPt, maxPt, DevTokens::BorderSubtle, 2.0f, 0, 1.0f);

    ImVec2 tSize = ImGui::CalcTextSize(node.label.c_str());
    drawList->AddText(ImVec2(center.x - tSize.x * 0.5f, center.y - tSize.y * 0.5f),
                      DevTokens::TextPrimary, node.label.c_str());
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// 2D Grid / Matrix Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderGrid2DLayout(ImDrawList *drawList,
                                        const VisualScene &scene,
                                        ImVec2 origin, ImVec2 size,
                                        float progress,
                                        DensityMode density) {
  (void)progress;
  int rows = scene.graph.grid_rows;
  int cols = scene.graph.grid_cols;
  if (rows <= 0 || cols <= 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  float maxGridW = size.x - (isCompact ? 40.0f : 80.0f);
  float maxGridH = size.y - (isCompact ? 40.0f : 80.0f);
  float cellW = std::clamp(maxGridW / static_cast<float>(cols), isCompact ? 28.0f : 36.0f, 60.0f);
  float cellH = std::clamp(maxGridH / static_cast<float>(rows), isCompact ? 24.0f : 30.0f, 44.0f);

  float totalW = static_cast<float>(cols) * cellW;
  float totalH = static_cast<float>(rows) * cellH;
  float startX = origin.x + (size.x - totalW) * 0.5f;
  float startY = origin.y + (size.y - totalH) * 0.5f + 10.0f;

  for (const auto &node : scene.graph.nodes) {
    int r = 0, c = 0;
    if (sscanf(node.type.c_str(), "[%d][%d]", &r, &c) == 2) {
      float cx = startX + static_cast<float>(c) * cellW;
      float cy = startY + static_cast<float>(r) * cellH;

      ImVec2 minPt(cx, cy);
      ImVec2 maxPt(cx + cellW - 3.0f, cy + cellH - 3.0f);

      ImU32 fillCol = node.is_mutated ? DevTokens::MutatedCardBg : DevTokens::CardBg;
      ImU32 borderCol = node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle;
      ImU32 textCol = node.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;

      drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
      drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

      ImVec2 tSize = ImGui::CalcTextSize(node.label.c_str());
      drawList->AddText(ImVec2(cx + (cellW - 3.0f - tSize.x) * 0.5f,
                               cy + (cellH - 3.0f - tSize.y) * 0.5f),
                        textCol, node.label.c_str());
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Recursion Tree Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderRecursionTreeLayout(ImDrawList *drawList,
                                                const VisualScene &scene,
                                                ImVec2 origin, ImVec2 size,
                                                float progress,
                                                DensityMode density) {
  (void)progress;
  const auto &nodes = scene.graph.nodes;
  if (nodes.empty()) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float cardW = std::min(320.0f, size.x - 40.0f);
  const float cardH = isCompact ? 30.0f : 36.0f;
  const float spacing = isCompact ? 10.0f : 14.0f;
  float startY = origin.y + (isCompact ? 40.0f : 50.0f);
  float startX = origin.x + (size.x - cardW) * 0.5f;

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto &node = nodes[i];
    float cy = startY + static_cast<float>(i) * (cardH + spacing);
    if (cy + cardH > origin.y + size.y) break;

    ImVec2 minPt(startX, cy);
    ImVec2 maxPt(startX + cardW, cy + cardH);

    ImU32 fillCol = node.is_mutated ? DevTokens::CardBgActive : DevTokens::CardBg;
    ImU32 borderCol = node.is_mutated ? DevTokens::AccentBlue : DevTokens::BorderSubtle;

    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

    std::string text = "[" + node.type + "] " + node.label;
    drawList->AddText(ImVec2(startX + 10.0f, cy + (isCompact ? 7.0f : 9.0f)),
                      DevTokens::TextPrimary, text.c_str());

    if (i + 1 < nodes.size()) {
      float arrowX = startX + cardW * 0.5f;
      drawList->AddLine(ImVec2(arrowX, cy + cardH), ImVec2(arrowX, cy + cardH + spacing),
                        DevTokens::BorderSubtle, 1.0f);
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Struct Record Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderStructLayout(ImDrawList *drawList,
                                         const VisualScene &scene,
                                         ImVec2 origin, ImVec2 size,
                                         float progress,
                                         DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float padding = isCompact ? 16.0f : 20.0f;
  const float cardW = std::min(260.0f, (size.x - padding * 3.0f) / std::min((size_t)3, count));
  const float startY = origin.y + (isCompact ? 36.0f : 45.0f);

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float cx = origin.x + padding + static_cast<float>(i) * (cardW + 14.0f);
    if (cx + cardW > origin.x + size.x) break;

    float fieldH = isCompact ? 22.0f : 26.0f;
    float totalH = 34.0f + static_cast<float>(node.properties.size()) * fieldH + 10.0f;

    ImVec2 minPt(cx, startY);
    ImVec2 maxPt(cx + cardW, startY + totalH);

    drawList->AddRectFilled(minPt, maxPt, DevTokens::CardBg, 2.0f);
    drawList->AddRect(minPt, maxPt,
                      node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle,
                      2.0f, 0, 1.0f);

    std::string title = node.label.empty() ? ("Item [" + std::to_string(i) + "]") : node.label;
    drawList->AddText(ImVec2(cx + 10.0f, startY + 8.0f), DevTokens::AccentCyan, title.c_str());
    drawList->AddLine(ImVec2(cx + 1, startY + 28.0f), ImVec2(cx + cardW - 1, startY + 28.0f),
                      DevTokens::BorderSubtle, 1.0f);

    float fieldY = startY + 32.0f;
    for (const auto &prop : node.properties) {
      ImU32 valCol = prop.is_mutated ? DevTokens::AccentRed : DevTokens::TextPrimary;
      drawList->AddText(ImVec2(cx + 12.0f, fieldY), DevTokens::TextMuted, prop.name.c_str());

      ImVec2 vSize = ImGui::CalcTextSize(prop.value.c_str());
      drawList->AddText(ImVec2(cx + cardW - 12.0f - vSize.x, fieldY), valCol, prop.value.c_str());
      fieldY += fieldH;
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Pointer Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderPointerLayout(ImDrawList *drawList,
                                          const VisualScene &scene,
                                          ImVec2 origin, ImVec2 size,
                                          float progress,
                                          DensityMode density) {
  (void)progress;
  if (scene.nodes.empty()) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float padding = 20.0f;
  const float centerY = origin.y + size.y * 0.50f;
  const float nodeW = isCompact ? 130.0f : 155.0f;
  const float nodeH = isCompact ? 60.0f : 72.0f;

  for (size_t i = 0; i < scene.nodes.size(); ++i) {
    const auto &node = scene.nodes[i];
    float cx = origin.x + padding + static_cast<float>(i) * (nodeW + 70.0f);
    if (cx + nodeW > origin.x + size.x) break;

    float cy = centerY - nodeH * 0.5f;
    ImVec2 minPt(cx, cy);
    ImVec2 maxPt(cx + nodeW, cy + nodeH);

    drawList->AddRectFilled(minPt, maxPt, DevTokens::CardBg, 2.0f);
    drawList->AddRect(minPt, maxPt,
                      node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle,
                      2.0f, 0, 1.0f);

    std::string pTitle = "*" + node.label;
    drawList->AddText(ImVec2(cx + 10.0f, cy + 8.0f), DevTokens::AccentCyan, pTitle.c_str());

    std::string valStr = "-> " + node.value;
    drawList->AddText(ImVec2(cx + 10.0f, cy + 28.0f), DevTokens::TextPrimary, valStr.c_str());

    if (!node.type.empty()) {
      drawList->AddText(ImVec2(cx + 10.0f, cy + (isCompact ? 44.0f : 50.0f)), DevTokens::TextDim, node.type.c_str());
    }

    if (i + 1 < scene.nodes.size()) {
      float arrowStartX = cx + nodeW + 8.0f;
      float arrowEndX = arrowStartX + 50.0f;
      drawList->AddLine(ImVec2(arrowStartX, centerY), ImVec2(arrowEndX, centerY),
                        DevTokens::AccentBlue, 1.0f);
      drawList->AddTriangleFilled(
          ImVec2(arrowEndX, centerY - 3.5f),
          ImVec2(arrowEndX, centerY + 3.5f),
          ImVec2(arrowEndX + 5.0f, centerY),
          DevTokens::AccentBlue);
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Scalar Layout
// ─────────────────────────────────────────────────────────────────────────────
void AnimationEngine::renderScalarLayout(ImDrawList *drawList,
                                         const VisualScene &scene,
                                         ImVec2 origin, ImVec2 size,
                                         float progress,
                                         DensityMode density) {
  (void)progress;
  const size_t count = scene.nodes.size();
  if (count == 0) return;

  const bool isCompact = (density == DensityMode::COMPACT);
  const float padding = 16.0f;
  const float cardW = std::min(isCompact ? 140.0f : 170.0f, (size.x - padding * 2.0f) / std::min((size_t)4, count));
  const float cardH = isCompact ? 68.0f : 84.0f;
  const float centerY = origin.y + size.y * 0.45f;

  for (size_t i = 0; i < count; ++i) {
    const auto &node = scene.nodes[i];
    float cx = origin.x + padding + static_cast<float>(i) * (cardW + 12.0f);
    if (cx + cardW > origin.x + size.x) break;

    float cy = centerY - cardH * 0.5f;
    ImVec2 minPt(cx, cy);
    ImVec2 maxPt(cx + cardW, cy + cardH);

    ImU32 fillCol = node.is_mutated ? DevTokens::MutatedCardBg : DevTokens::CardBg;
    ImU32 borderCol = node.is_mutated ? DevTokens::MutatedBorder : DevTokens::BorderSubtle;
    ImU32 textCol = node.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;

    drawList->AddRectFilled(minPt, maxPt, fillCol, 2.0f);
    drawList->AddRect(minPt, maxPt, borderCol, 2.0f, 0, 1.0f);

    drawList->AddText(ImVec2(cx + 10.0f, cy + 8.0f), DevTokens::TextMuted, node.label.c_str());
    drawList->AddText(ImVec2(cx + 10.0f, cy + (isCompact ? 26.0f : 32.0f)), textCol, node.value.c_str());

    if (!node.type.empty()) {
      drawList->AddText(ImVec2(cx + 10.0f, cy + (isCompact ? 48.0f : 58.0f)), DevTokens::TextDim, node.type.c_str());
    }
  }
}

void AnimationEngine::renderEmptyState(ImDrawList *drawList, ImVec2 origin, ImVec2 size) {
  drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y),
                          DevTokens::CanvasBg, 0.0f);
  drawList->AddRect(origin, ImVec2(origin.x + size.x, origin.y + size.y),
                    DevTokens::BorderSubtle, 0.0f, 0, 1.0f);

  const char *msg = "No data structure selected. Press [Ctrl+K] or select via top dropdown.";
  ImVec2 msgSize = ImGui::CalcTextSize(msg);
  ImVec2 msgPos(origin.x + (size.x - msgSize.x) * 0.5f,
                origin.y + (size.y - msgSize.y) * 0.5f);
  drawList->AddText(msgPos, DevTokens::TextMuted, msg);
}
