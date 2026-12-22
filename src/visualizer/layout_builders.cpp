#include "visualizer/anim_engine.h"
#include "common/value_utils.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <queue>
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


// Stable animation key for a graph edge.
static std::string edgeKey(const StructureEdge &e) {
  return "edge:" + e.from_id + "->" + e.to_id + ":" + e.label;
}

// Text colour for a node label (bright when the node changed this step).
static ImU32 nodeTextColor(bool mutated) {
  return mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary;
}

// Unit direction from a to b (length clamped to >= 1 to avoid division by zero).
static void unitDir(ImVec2 a, ImVec2 b, float &ux, float &uy) {
  float dx = b.x - a.x, dy = b.y - a.y;
  float len = std::max(std::sqrt(dx * dx + dy * dy), 1.0f);
  ux = dx / len;
  uy = dy / len;
}

using PrevMap     = std::unordered_map<std::string, std::pair<float, float>>;
using EdgePrevMap = std::unordered_map<std::string, AnimationEngine::EdgeEndpoints>;
using PosMap      = std::unordered_map<std::string, ImVec2>;

namespace {
struct LayoutBuilder {
  BuiltLayout L;
  bool isCompact = false;
  const std::string &hoveredKey;
  const std::string &selectedKey;
  const PrevMap &prevCenters;
  const PrevMap &prevSizes;
  PrevMap &currCenters;
  PrevMap &currSizes;
  const EdgePrevMap &prevEdges;
  EdgePrevMap &currEdges;
  // Several structures share one layout: each gets a key prefix and a vertical offset.
  std::string prefix;
  float offY = 0.0f;

  LayoutBuilder(bool compact,
                const std::string &hovered,
                const std::string &selected,
                const PrevMap &pCenters,
                const PrevMap &pSizes,
                PrevMap &cCenters,
                PrevMap &cSizes,
                const EdgePrevMap &pEdges,
                EdgePrevMap &cEdges)
      : isCompact(compact),
        hoveredKey(hovered),
        selectedKey(selected),
        prevCenters(pCenters),
        prevSizes(pSizes),
        currCenters(cCenters),
        currSizes(cSizes),
        prevEdges(pEdges),
        currEdges(cEdges) {
    L.boundsMinX =  1e6f; L.boundsMinY =  1e6f;
    L.boundsMaxX = -1e6f; L.boundsMaxY = -1e6f;
  }

  void emitBox(const std::string &localKey,
               float cx, float cy, float w, float h,
               DevTokens::Color4 fill, DevTokens::Color4 border,
               float radius, float shapeKind,
               bool isMutated,
               bool isCompared = false) {
    const std::string key = localKey.empty() ? localKey : prefix + localKey;
    cy += offY;
    NodeInstanceData inst{};
    auto prevC = prevCenters.find(key);
    auto prevS = prevSizes.find(key);
    bool isNewNode = !prevCenters.empty() && (prevC == prevCenters.end());
    if (prevC != prevCenters.end()) {
      inst.prevPos[0] = prevC->second.first;
      inst.prevPos[1] = prevC->second.second;
    } else {
      inst.prevPos[0] = cx;
      inst.prevPos[1] = cy;
    }
    if (prevS != prevSizes.end()) {
      inst.prevSize[0] = prevS->second.first;
      inst.prevSize[1] = prevS->second.second;
    } else if (isNewNode) {
      inst.prevSize[0] = w * 0.55f;
      inst.prevSize[1] = h * 0.55f;
    } else {
      inst.prevSize[0] = w;
      inst.prevSize[1] = h;
    }
    inst.currPos[0] = cx;
    inst.currPos[1] = cy;
    inst.currSize[0] = w;
    inst.currSize[1] = h;
    currCenters[key] = {cx, cy};
    currSizes[key]   = {w, h};

    setRgba(inst.fillColor, fill);
    setRgba(inst.borderColor, border);
    inst.cornerRadius = radius;
    inst.isMutated    = isMutated ? 1.0f : 0.0f;
    bool hoveredOrSel = (!key.empty() && (key == hoveredKey || key == selectedKey));
    inst.isHovered    = hoveredOrSel ? 1.0f : (isCompared ? 2.0f : 0.0f);
    inst.shapeKind    = shapeKind;
    L.nodes.push_back(inst);

    expandBounds(L, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
    if (!key.empty()) {
      L.hitboxes.push_back({key,
                            cx - w * 0.5f, cy - h * 0.5f,
                            cx + w * 0.5f, cy + h * 0.5f});
    }
  }

  void emitCard(const std::string &key,
                float cx, float cy, float w, float h,
                float radius, float shapeKind, bool isMutated) {
    emitBox(key, cx, cy, w, h,
            isMutated ? DevTokens::CardBgMut : DevTokens::CardBg,
            isMutated ? DevTokens::BorderRed : DevTokens::BorderSubtle,
            radius, shapeKind, isMutated);
  }

  void emitKeyedEdge(const std::string &localEdgeKey,
                     float x0, float y0, float cx, float cy, float x1, float y1,
                     float thickness, bool arrow, DevTokens::Color4 col,
                     float flowSpeed = 0.0f, bool mutated = false) {
    const std::string edgeKey = localEdgeKey.empty() ? localEdgeKey : prefix + localEdgeKey;
    y0 += offY;
    cy += offY;
    y1 += offY;
    AnimatedEdge ae{};
    ae.key = edgeKey;
    ae.currP0[0]   = x0; ae.currP0[1]   = y0;
    ae.currCtrl[0] = cx; ae.currCtrl[1] = cy;
    ae.currP1[0]   = x1; ae.currP1[1]   = y1;
    if (!edgeKey.empty()) {
      auto prevIt = prevEdges.find(edgeKey);
      if (prevIt != prevEdges.end()) {
        ae.prevP0[0]   = prevIt->second.p0[0];   ae.prevP0[1]   = prevIt->second.p0[1];
        ae.prevCtrl[0] = prevIt->second.ctrl[0]; ae.prevCtrl[1] = prevIt->second.ctrl[1];
        ae.prevP1[0]   = prevIt->second.p1[0];   ae.prevP1[1]   = prevIt->second.p1[1];
      } else {
        ae.prevP0[0]   = x0; ae.prevP0[1]   = y0;
        ae.prevCtrl[0] = cx; ae.prevCtrl[1] = cy;
        ae.prevP1[0]   = x1; ae.prevP1[1]   = y1;
        ae.isNew       = !prevEdges.empty();
      }
      currEdges[edgeKey] = {{x0, y0}, {cx, cy}, {x1, y1}};
    } else {
      ae.prevP0[0]   = x0; ae.prevP0[1]   = y0;
      ae.prevCtrl[0] = cx; ae.prevCtrl[1] = cy;
      ae.prevP1[0]   = x1; ae.prevP1[1]   = y1;
    }
    ae.thickness = thickness;
    ae.hasArrow  = arrow ? 1.0f : 0.0f;
    setRgba(ae.color, col);
    ae.flowSpeed = flowSpeed;
    ae.isMutated = mutated ? 1.0f : 0.0f;
    L.animatedEdges.push_back(std::move(ae));

    expandBounds(L, std::min({x0, cx, x1}), std::min({y0, cy, y1}),
                    std::max({x0, cx, x1}), std::max({y0, cy, y1}));
  }

  void emitEdge(float x0, float y0, float cx, float cy, float x1, float y1,
                float thickness, bool arrow, DevTokens::Color4 col,
                float flowSpeed = 0.0f, bool mutated = false) {
    emitKeyedEdge("", x0, y0, cx, cy, x1, y1, thickness, arrow, col, flowSpeed, mutated);
  }

  void emitText(float wx, float wy, ImU32 col, const std::string &txt, bool centered = true) {
    if (txt.empty()) return;
    wy += offY;
    L.texts.push_back({wx, wy, wx, wy, col, txt, centered, false});
  }

  void emitNodeText(const std::string &localNodeKey,
                    float cx, float cy, float offX, float textOffY,
                    ImU32 col, const std::string &txt, bool centered = true) {
    if (txt.empty()) return;
    const std::string nodeKey = localNodeKey.empty() ? localNodeKey : prefix + localNodeKey;
    cy += this->offY;
    const float offY = textOffY;
    float px = cx + offX;
    float py = cy + offY;
    bool isNew = false;
    if (!nodeKey.empty()) {
      auto prevC = prevCenters.find(nodeKey);
      if (prevC != prevCenters.end()) {
        px = prevC->second.first + offX;
        py = prevC->second.second + offY;
      } else if (!prevCenters.empty()) {
        isNew = true;
      }
    }
    L.texts.push_back({px, py, cx + offX, cy + offY, col, txt, centered, isNew});
  }

  void emitPointerBadges(float anchorX, float topY, const std::vector<std::string> &labels) {
    for (size_t i = 0; i < labels.size(); ++i) {
      float by = topY - 22.0f - static_cast<float>(i) * 24.0f;
      DevTokens::Color4 col = DevTokens::SemanticPtrColors[i % DevTokens::NumPtrColors];
      float bw = std::max(46.0f, static_cast<float>(labels[i].size()) * 7.5f + 16.0f);
      std::string ptrKey = "ptr:" + labels[i];
      emitBox(ptrKey, anchorX, by, bw, 20.0f, DevTokens::PanelBg, col, 6.0f, 1.0f, false);

      PointerOverlay po;
      po.name  = labels[i];
      po.currX = anchorX;
      po.currY = by + offY;
      auto prevIt = prevCenters.find(prefix + ptrKey);
      if (prevIt != prevCenters.end()) {
        po.prevX = prevIt->second.first;
        po.prevY = prevIt->second.second;
      } else {
        po.prevX = anchorX;
        po.prevY = by + offY;
      }
      L.pointerOverlays.push_back(std::move(po));

      emitKeyedEdge("ptredge:" + labels[i],
                    anchorX, by + 10.0f, anchorX, (by + 10.0f + topY - 2.0f) * 0.5f,
                    anchorX, topY - 2.0f, 1.6f, true, col, 0.0f, false);
    }
  }

  void layoutLinkedList(const VisualScene &scene) {
    const auto &gnodes = scene.graph.nodes;
    const float cardW = isCompact ? 104.0f : 122.0f;
    const float cardH = isCompact ? 44.0f  : 52.0f;
    const float gapX  = isCompact ? 46.0f  : 58.0f;
    const size_t maxPerRow = 6;
    const size_t cols = std::min(gnodes.size(), maxPerRow);
    const size_t rows = (gnodes.size() + maxPerRow - 1) / maxPerRow;
    const float totalW = static_cast<float>(cols) * cardW + static_cast<float>(cols - 1) * gapX;
    const float totalH = static_cast<float>(rows) * (cardH + 74.0f) - 74.0f;
    const float startX = -totalW * 0.5f + cardW * 0.5f;
    const float startY = -totalH * 0.5f + cardH * 0.5f;

    PosMap posMap;
    std::unordered_set<std::string> hasOutgoing;
    bool hasCycle = false;
    for (const auto &e : scene.graph.edges) {
      hasOutgoing.insert(e.from_id);
    }

    for (size_t i = 0; i < gnodes.size(); ++i) {
      size_t r = i / maxPerRow;
      size_t c = i % maxPerRow;
      float cx = startX + static_cast<float>(c) * (cardW + gapX);
      float cy = startY + static_cast<float>(r) * (cardH + 74.0f);
      posMap[gnodes[i].id] = ImVec2(cx, cy);

      const auto &n = gnodes[i];
      std::string nKey = "node:" + n.id;
      emitCard(nKey, cx, cy, cardW, cardH, 8.0f, 0.0f, n.is_mutated);
      // Textbook [ data | next ] compartment divider
      float divX = cx + cardW * 0.20f;
      emitKeyedEdge("div:" + n.id, divX, cy - cardH * 0.42f, divX, cy, divX, cy + cardH * 0.42f,
                    1.2f, false, DevTokens::BorderSubtle, 0.0f, false);
      emitNodeText(nKey, cx, cy, -cardW * 0.14f, 0.0f,
                   nodeTextColor(n.is_mutated), n.label, true);
      emitNodeText(nKey, cx, cy, cardW * 0.34f, 0.0f, DevTokens::TextDim, "next", true);
      if (!n.type.empty()) {
        std::string shortType = n.type.size() > 14 ? n.type.substr(0, 12) + ".." : n.type;
        emitNodeText(nKey, cx, cy, 0.0f, cardH * 0.5f + 12.0f, DevTokens::TextDim, shortType, true);
      }
      emitPointerBadges(cx, cy - cardH * 0.5f, n.pointer_labels);
    }

    for (const auto &edge : scene.graph.edges) {
      auto fIt = posMap.find(edge.from_id);
      auto tIt = posMap.find(edge.to_id);
      if (fIt == posMap.end() || tIt == posMap.end()) continue;
      ImVec2 a = fIt->second, b = tIt->second;
      std::string eKey = edgeKey(edge);
      bool backEdge = (b.x <= a.x && std::abs(b.y - a.y) < 10.0f) || (b.y < a.y);
      if (backEdge) {
        hasCycle = true;
        // Cyclic back-edge loops gracefully above nodes
        float p0x = a.x, p0y = a.y - cardH * 0.5f;
        float p1x = b.x, p1y = b.y - cardH * 0.5f - 2.0f;
        float archY = std::min(p0y, p1y) - 65.0f;
        emitKeyedEdge(eKey, p0x, p0y, (p0x + p1x) * 0.5f, archY, p1x, p1y,
                      2.2f, true, DevTokens::BorderYellow, 1.3f, true);
        emitText((p0x + p1x) * 0.5f, archY * 0.75f + p0y * 0.25f - 10.0f,
                 DevTokens::AccentYellow, "cycle", true);
      } else if (std::abs(a.y - b.y) < 5.0f) {
        float x0 = a.x + cardW * 0.5f;
        float x1 = b.x - cardW * 0.5f - 2.0f;
        emitKeyedEdge(eKey, x0, a.y, (x0 + x1) * 0.5f, a.y, x1, b.y,
                      2.0f, true, DevTokens::BorderBlue, 0.9f, edge.is_mutated);
      } else {
        float x0 = a.x, y0 = a.y + cardH * 0.5f;
        float x1 = b.x, y1 = b.y - cardH * 0.5f - 2.0f;
        emitKeyedEdge(eKey, x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1,
                      2.0f, true, DevTokens::BorderBlue, 0.9f, edge.is_mutated);
      }
    }

    // Explicit NULL terminator at tail of acyclic list
    if (!hasCycle && !gnodes.empty()) {
      const auto &tail = gnodes.back();
      if (!hasOutgoing.count(tail.id)) {
        ImVec2 tp = posMap[tail.id];
        float nullX = tp.x + cardW * 0.5f + gapX * 0.65f + 22.0f;
        float nullY = tp.y;
        emitBox("null:" + tail.id, nullX, nullY, 44.0f, 24.0f,
                DevTokens::CardBgDim, DevTokens::BorderDim, 6.0f, 1.0f, false);
        emitNodeText("null:" + tail.id, nullX, nullY, 0.0f, 0.0f, DevTokens::TextDim, "NULL", true);
        emitKeyedEdge("edge:" + tail.id + "->NULL",
                      tp.x + cardW * 0.5f, tp.y,
                      (tp.x + cardW * 0.5f + nullX - 24.0f) * 0.5f, tp.y,
                      nullX - 24.0f, nullY,
                      1.6f, true, DevTokens::BorderDim, 0.0f, false);
      }
    }
  }

  using ChildMap = std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>>;

  struct TreeGeom {
    float nodeDiam, radius, levelH, minGapX;
  };

  // A binary node with a single labeled child is offset diagonally, not centered.
  static bool isLoneBinaryChild(bool binary, const std::vector<std::pair<std::string, std::string>> &kids) {
    return binary && kids.size() == 1 &&
           (kids[0].second == "left" || kids[0].second == "right");
  }

  // Subtree-width calculation so sibling subtrees never collide
  static float computeSubtreeWidth(const std::string &id, bool binary, const TreeGeom &tg,
                                   ChildMap &childrenMap,
                                   std::unordered_map<std::string, float> &subtreeW,
                                   std::unordered_set<std::string> &visiting) {
    if (subtreeW.count(id)) return subtreeW[id];
    if (!visiting.insert(id).second) return tg.nodeDiam + tg.minGapX;
    const auto &kids = childrenMap[id];
    float w = 0.0f;
    if (kids.empty()) {
      w = tg.nodeDiam + tg.minGapX;
    } else if (isLoneBinaryChild(binary, kids)) {
      float cw = computeSubtreeWidth(kids[0].first, binary, tg, childrenMap, subtreeW, visiting);
      w = std::max(tg.nodeDiam + tg.minGapX, cw + tg.nodeDiam * 0.65f);
    } else {
      for (const auto &k : kids) {
        w += computeSubtreeWidth(k.first, binary, tg, childrenMap, subtreeW, visiting);
      }
      w = std::max(tg.nodeDiam + tg.minGapX, w);
    }
    visiting.erase(id);
    subtreeW[id] = w;
    return w;
  }

  static void assignTreePositions(const std::string &id, float cx, float cy, bool binary,
                                  const TreeGeom &tg, ChildMap &childrenMap,
                                  std::unordered_map<std::string, float> &subtreeW,
                                  std::unordered_set<std::string> &placed, PosMap &posMap) {
    if (!placed.insert(id).second) return;
    posMap[id] = ImVec2(cx, cy);
    const auto &kids = childrenMap[id];
    if (kids.empty()) return;

    if (isLoneBinaryChild(binary, kids)) {
      float dir = (kids[0].second == "left") ? -1.0f : 1.0f;
      float offset = std::max(tg.nodeDiam * 0.75f, subtreeW[kids[0].first] * 0.45f);
      assignTreePositions(kids[0].first, cx + dir * offset, cy + tg.levelH, binary, tg,
                          childrenMap, subtreeW, placed, posMap);
      return;
    }

    // Order binary left before right if labeled
    std::vector<std::pair<std::string, std::string>> ordered = kids;
    if (binary && ordered.size() == 2 &&
        ordered[0].second == "right" && ordered[1].second == "left") {
      std::swap(ordered[0], ordered[1]);
    }

    float totalKidsW = 0.0f;
    for (const auto &k : ordered) totalKidsW += subtreeW[k.first];
    float curX = cx - totalKidsW * 0.5f;
    for (const auto &k : ordered) {
      float kw = subtreeW[k.first];
      assignTreePositions(k.first, curX + kw * 0.5f, cy + tg.levelH, binary, tg,
                          childrenMap, subtreeW, placed, posMap);
      curX += kw;
    }
  }

  void emitTreeEdges(const VisualScene &scene, const PosMap &posMap, float radius) {
    for (const auto &e : scene.graph.edges) {
      auto fIt = posMap.find(e.from_id);
      auto tIt = posMap.find(e.to_id);
      if (fIt == posMap.end() || tIt == posMap.end()) continue;
      ImVec2 a = fIt->second, b = tIt->second;
      float ux, uy;
      unitDir(a, b, ux, uy);
      float x0 = a.x + ux * radius, y0 = a.y + uy * radius;
      float x1 = b.x - ux * (radius + 2.0f), y1 = b.y - uy * (radius + 2.0f);
      std::string eKey = edgeKey(e);
      emitKeyedEdge(eKey, x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1,
                    1.8f, true, DevTokens::BorderBlue, 0.7f, e.is_mutated);
      if (!e.label.empty()) {
        std::string shortLbl = (e.label == "left") ? "L" : (e.label == "right" ? "R" : e.label);
        emitText((x0 + x1) * 0.5f + ((x1 < x0) ? -12.0f : 12.0f),
                 (y0 + y1) * 0.5f - 4.0f, DevTokens::TextDim, shortLbl, true);
      }
    }
  }

  void layoutTree(const VisualScene &scene, bool binary) {
    const auto &gnodes = scene.graph.nodes;
    TreeGeom tg;
    tg.nodeDiam = isCompact ? 48.0f : 58.0f;
    tg.radius   = tg.nodeDiam * 0.5f;
    tg.levelH   = isCompact ? 76.0f : 94.0f;
    tg.minGapX  = isCompact ? 20.0f : 28.0f;

    ChildMap childrenMap;
    for (const auto &e : scene.graph.edges) {
      childrenMap[e.from_id].push_back({e.to_id, e.label});
    }

    std::unordered_map<std::string, float> subtreeW;
    {
      std::unordered_set<std::string> visiting;
      computeSubtreeWidth(gnodes[0].id, binary, tg, childrenMap, subtreeW, visiting);
    }

    PosMap posMap;
    {
      std::unordered_set<std::string> placed;
      assignTreePositions(gnodes[0].id, 0.0f, -120.0f, binary, tg, childrenMap, subtreeW, placed, posMap);
    }

    float fallbackY = -120.0f + tg.levelH;
    for (const auto &n : gnodes) {
      if (!posMap.count(n.id)) {
        posMap[n.id] = ImVec2(0.0f, fallbackY);
        fallbackY += tg.nodeDiam + 18.0f;
      }
    }

    emitTreeEdges(scene, posMap, tg.radius);

    for (const auto &n : gnodes) {
      ImVec2 c = posMap[n.id];
      std::string nKey = "node:" + n.id;
      // Circular SDF node (shapeKind = 3.0f)
      emitCard(nKey, c.x, c.y, tg.nodeDiam, tg.nodeDiam, tg.radius, 3.0f, n.is_mutated);
      emitNodeText(nKey, c.x, c.y, 0.0f, 0.0f,
                   nodeTextColor(n.is_mutated), n.label, true);
      emitPointerBadges(c.x, c.y - tg.radius, n.pointer_labels);
    }
  }

  void layoutGeneralGraph(const VisualScene &scene) {
    const auto &gnodes = scene.graph.nodes;
    const float cardW = isCompact ? 76.0f : 90.0f;
    const float cardH = isCompact ? 42.0f : 48.0f;
    const float radius = std::max(120.0f, static_cast<float>(gnodes.size()) * 32.0f);

    PosMap posMap;
    for (size_t i = 0; i < gnodes.size(); ++i) {
      float angle = (2.0f * 3.14159265f * static_cast<float>(i)) / static_cast<float>(gnodes.size()) - 1.5707963f;
      posMap[gnodes[i].id] = ImVec2(std::cos(angle) * radius, std::sin(angle) * radius * 0.78f);
    }

    for (const auto &e : scene.graph.edges) {
      auto fIt = posMap.find(e.from_id);
      auto tIt = posMap.find(e.to_id);
      if (fIt == posMap.end() || tIt == posMap.end()) continue;
      ImVec2 a = fIt->second, b = tIt->second;
      float ux, uy;
      unitDir(a, b, ux, uy);
      float x0 = a.x + ux * (cardW * 0.48f), y0 = a.y + uy * (cardH * 0.48f);
      float x1 = b.x - ux * (cardW * 0.48f), y1 = b.y - uy * (cardH * 0.48f);
      float nx = -uy * 26.0f, ny = ux * 26.0f;
      std::string eKey = edgeKey(e);
      emitKeyedEdge(eKey, x0, y0, (x0 + x1) * 0.5f + nx, (y0 + y1) * 0.5f + ny, x1, y1,
                    1.8f, true, DevTokens::BorderBlue, 0.8f, e.is_mutated);
    }

    for (const auto &n : gnodes) {
      ImVec2 c = posMap[n.id];
      std::string nKey = "node:" + n.id;
      emitCard(nKey, c.x, c.y, cardW, cardH, 12.0f, 3.0f, n.is_mutated);
      emitNodeText(nKey, c.x, c.y, 0.0f, 0.0f, DevTokens::TextPrimary, n.label, true);
      emitPointerBadges(c.x, c.y - cardH * 0.5f, n.pointer_labels);
    }
  }

  void layoutGrid2D(const VisualScene &scene) {
    int rows = scene.graph.grid_rows;
    int cols = scene.graph.grid_cols;
    float cellW = isCompact ? 46.0f : 56.0f;
    float cellH = isCompact ? 36.0f : 44.0f;
    float gap = 5.0f;
    float totalW = static_cast<float>(cols) * (cellW + gap) - gap;
    float totalH = static_cast<float>(rows) * (cellH + gap) - gap;
    float startX = -totalW * 0.5f + cellW * 0.5f;
    float startY = -totalH * 0.5f + cellH * 0.5f;

    for (const auto &n : scene.graph.nodes) {
      int r = 0, c = 0;
      if (std::sscanf(n.type.c_str(), "[%d][%d]", &r, &c) == 2) {
        float cx = startX + static_cast<float>(c) * (cellW + gap);
        float cy = startY + static_cast<float>(r) * (cellH + gap);
        std::string cKey = "cell:" + n.id;
        const bool focus = r == scene.graph.focus_row && c == scene.graph.focus_col;
        emitBox(cKey, cx, cy, cellW, cellH,
                n.is_mutated ? DevTokens::CardBgMut : (focus ? DevTokens::CardBgActive : DevTokens::CardBg),
                focus ? DevTokens::BorderBlue : (n.is_mutated ? DevTokens::BorderRed : DevTokens::BorderSubtle),
                5.0f, 0.0f, n.is_mutated, focus);
        emitNodeText(cKey, cx, cy, 0.0f, 0.0f,
                     nodeTextColor(n.is_mutated), n.label, true);
        if (focus) emitPointerBadges(cx, cy - cellH * 0.5f, n.pointer_labels);
      }
    }
  }

  void layoutStack(const VisualScene &scene) {
    const size_t count = scene.nodes.size();
    const float cardW = isCompact ? 180.0f : 220.0f;
    const float cardH = isCompact ? 30.0f  : 36.0f;
    const float spacing = 6.0f;
    const float baseY = static_cast<float>(count) * (cardH + spacing) * 0.5f;
    const float wallX = cardW * 0.56f;
    const float topY  = baseY - static_cast<float>(std::max<size_t>(count, 1)) * (cardH + spacing) - 10.0f;

    // U-shaped open-top stack container
    emitEdge(-wallX, baseY + 10.0f, 0.0f, baseY + 10.0f, wallX, baseY + 10.0f,
             2.4f, false, DevTokens::BorderSubtle);
    emitEdge(-wallX, topY, -wallX, (topY + baseY + 10.0f) * 0.5f, -wallX, baseY + 10.0f,
             2.0f, false, DevTokens::BorderSubtle);
    emitEdge(wallX, topY, wallX, (topY + baseY + 10.0f) * 0.5f, wallX, baseY + 10.0f,
             2.0f, false, DevTokens::BorderSubtle);
    emitText(0.0f, baseY + 24.0f, DevTokens::TextDim, "[STACK BASE]", true);

    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cy = baseY - (static_cast<float>(i) + 0.5f) * (cardH + spacing);
      std::string sKey = "stack:" + std::to_string(i);
      emitCard(sKey, 0.0f, cy, cardW, cardH, 5.0f, 0.0f, n.is_mutated);
      emitNodeText(sKey, 0.0f, cy, -cardW * 0.42f, 0.0f,
                   nodeTextColor(n.is_mutated),
                   "[" + std::to_string(i) + "]  " + n.label, false);
      if (i + 1 == count) {
        emitNodeText(sKey, 0.0f, cy, cardW * 0.5f + 36.0f, 0.0f, DevTokens::AccentCyan, "< TOP", true);
      }
    }
  }

  void layoutQueue(const VisualScene &scene) {
    const size_t count = scene.nodes.size();
    const float cardW = isCompact ? 62.0f : 74.0f;
    const float cardH = isCompact ? 42.0f : 50.0f;
    const float spacing = 12.0f;
    const float totalW = static_cast<float>(count) * cardW + static_cast<float>(count > 0 ? count - 1 : 0) * spacing;
    const float startX = -totalW * 0.5f + cardW * 0.5f;
    const float railHalfW = std::max(totalW * 0.5f + 16.0f, 60.0f);
    const float railY = cardH * 0.5f + 8.0f;

    // Horizontal queue channel rails
    emitEdge(-railHalfW, -railY, 0.0f, -railY, railHalfW, -railY, 1.8f, false, DevTokens::BorderSubtle);
    emitEdge(-railHalfW,  railY, 0.0f,  railY, railHalfW,  railY, 1.8f, false, DevTokens::BorderSubtle);

    emitText(-railHalfW - 42.0f, 0.0f, DevTokens::AccentCyan, "FRONT <", true);
    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + spacing);
      std::string qKey = "queue:" + std::to_string(i);
      emitCard(qKey, cx, 0.0f, cardW, cardH, 6.0f, 0.0f, n.is_mutated);
      emitNodeText(qKey, cx, 0.0f, 0.0f, -4.0f,
                   nodeTextColor(n.is_mutated), n.label, true);
      emitNodeText(qKey, cx, 0.0f, 0.0f, cardH * 0.5f + 20.0f, DevTokens::TextDim, "[" + std::to_string(i) + "]", true);
    }
    emitText(railHalfW + 42.0f, 0.0f, DevTokens::TextMuted, "< REAR", true);
  }

  void layoutHashMap(const VisualScene &scene) {
    const size_t count = scene.nodes.size();
    const float cardW = 320.0f;
    const float itemH = isCompact ? 34.0f : 40.0f;
    const float gap = 8.0f;
    const float startY = -static_cast<float>(count) * (itemH + gap) * 0.5f + itemH * 0.5f;
    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cy = startY + static_cast<float>(i) * (itemH + gap);
      std::string mKey = "map:" + std::to_string(i);
      emitCard(mKey, 0.0f, cy, cardW, itemH, 6.0f, 0.0f, n.is_mutated);
      emitNodeText(mKey, 0.0f, cy, -cardW * 0.44f, 0.0f, DevTokens::TextPrimary, n.label, false);
    }
  }

  // WATCH variables: a row of small name / value cards under everything else.
  void layoutWatches(const std::vector<VisualProperty> &watches, float top) {
    const float cardW = isCompact ? 96.0f : 112.0f;
    const float cardH = isCompact ? 38.0f : 44.0f;
    const float gap = 10.0f;
    const size_t perRow = 8;
    const size_t cols = std::min(watches.size(), perRow);
    const float startX = -(static_cast<float>(cols) * (cardW + gap) - gap) * 0.5f + cardW * 0.5f;
    for (size_t i = 0; i < watches.size(); ++i) {
      const auto &w = watches[i];
      const float cx = startX + static_cast<float>(i % perRow) * (cardW + gap);
      const float cy = top + cardH * 0.5f + static_cast<float>(i / perRow) * (cardH + gap);
      const std::string key = "watch:" + w.name;
      emitCard(key, cx, cy, cardW, cardH, 6.0f, 0.0f, w.is_mutated);
      emitNodeText(key, cx, cy, 0.0f, -9.0f, DevTokens::TextMuted, w.name, true);
      std::string v = w.value.size() > 14 ? w.value.substr(0, 13) + "~" : w.value;
      emitNodeText(key, cx, cy, 0.0f, 9.0f, nodeTextColor(w.is_mutated), v, true);
    }
  }

  void layoutRecursionTree(const VisualScene &scene) {
    const auto &gnodes = scene.graph.nodes;
    const float cardW = 320.0f;
    const float cardH = isCompact ? 32.0f : 38.0f;
    const float gap   = 18.0f;
    const float startY = -static_cast<float>(gnodes.size()) * (cardH + gap) * 0.5f + cardH * 0.5f;
    for (size_t i = 0; i < gnodes.size(); ++i) {
      const auto &n = gnodes[i];
      float cy = startY + static_cast<float>(i) * (cardH + gap);
      std::string fKey = "frame:" + n.id;
      emitBox(fKey, 0.0f, cy, cardW, cardH,
              n.is_mutated ? DevTokens::CardBgActive : DevTokens::CardBg,
              n.is_mutated ? DevTokens::BorderBlue : DevTokens::BorderSubtle,
              6.0f, 0.0f, false);
      emitNodeText(fKey, 0.0f, cy, -cardW * 0.44f, 0.0f, DevTokens::TextPrimary, "[" + n.type + "] " + n.label, false);
      if (i + 1 < gnodes.size()) {
        emitKeyedEdge("fedge:" + n.id + "->" + gnodes[i + 1].id,
                      0.0f, cy + cardH * 0.5f, 0.0f, cy + cardH * 0.5f + gap * 0.5f,
                      0.0f, cy + cardH * 0.5f + gap - 2.0f,
                      1.8f, true, DevTokens::BorderBlue, 0.6f, false);
      }
    }
  }

  // Horizontal placement shared by the array sub-steps.
  struct ArrayGeom {
    size_t count;
    float cardW, cardH, gap, startX;
    float x(size_t i) const { return startX + static_cast<float>(i) * (cardW + gap); }
  };

  // Two mutated cells whose values were exchanged this step, if any.
  static std::optional<std::pair<size_t, size_t>> detectArraySwap(const VisualScene &scene) {
    std::vector<size_t> mutIdx;
    for (size_t i = 0; i < scene.nodes.size(); ++i) {
      if (scene.nodes[i].is_mutated && !scene.nodes[i].prev_value.empty()) {
        mutIdx.push_back(i);
      }
    }
    if (mutIdx.size() != 2) return std::nullopt;
    size_t ia = mutIdx[0], ib = mutIdx[1];
    if (scene.nodes[ia].prev_value == scene.nodes[ib].value &&
        scene.nodes[ia].value == scene.nodes[ib].prev_value) {
      return std::make_pair(ia, ib);
    }
    return std::nullopt;
  }

  // Valid, distinct comparison indices from the structure graph.
  static bool hasComparePair(const StructureGraph &g, size_t count) {
    return g.compare_a >= 0 && g.compare_b >= 0 &&
           static_cast<size_t>(g.compare_a) < count &&
           static_cast<size_t>(g.compare_b) < count &&
           g.compare_a != g.compare_b;
  }

  // Hollow active-window frame for binary search / sliding window
  void emitArrayWindow(const StructureGraph &g, const ArrayGeom &ag) {
    if (g.window_start < 0 || g.window_end < g.window_start ||
        static_cast<size_t>(g.window_end) >= ag.count) {
      return;
    }
    float wx0 = ag.x(static_cast<size_t>(g.window_start)) - ag.cardW * 0.5f - 6.0f;
    float wx1 = ag.x(static_cast<size_t>(g.window_end)) + ag.cardW * 0.5f + 6.0f;
    float wCx = (wx0 + wx1) * 0.5f;
    float wW  = wx1 - wx0;
    float wH  = ag.cardH + 16.0f;
    emitBox("window:active", wCx, 0.0f, wW, wH,
            DevTokens::BorderBlue, DevTokens::BorderBlue, 10.0f, 4.0f, false);
    emitText(wCx, ag.cardH * 0.5f + 32.0f, DevTokens::AccentCyan,
             "active window [" + std::to_string(g.window_start) + ".." +
             std::to_string(g.window_end) + "]", true);
  }

  // One array cell: optional value bar above, the card, its value and index.
  void emitArrayCell(const VisualScene &scene, const ArrayGeom &ag, size_t i,
                     std::optional<float> numVal, float maxVal, bool isSwapStep) {
    const auto &g = scene.graph;
    const auto &n = scene.nodes[i];
    float cx = ag.x(i);

    bool inWindow = true;
    if (g.window_start != -1 && g.window_end != -1) {
      inWindow = (static_cast<int64_t>(i) >= g.window_start &&
                  static_cast<int64_t>(i) <= g.window_end);
    }
    bool isFocus = (static_cast<int64_t>(i) == g.focus_index);
    bool isCompared = !isSwapStep &&
                      (static_cast<int64_t>(i) == g.compare_a ||
                       static_cast<int64_t>(i) == g.compare_b);

    DevTokens::Color4 fill   = n.is_mutated ? DevTokens::CardBgMut
                             : !inWindow   ? DevTokens::CardBgDim
                             : DevTokens::CardBg;
    DevTokens::Color4 border = n.is_mutated ? DevTokens::BorderRed
                             : isCompared  ? DevTokens::BorderYellow
                             : isFocus     ? DevTokens::BorderYellow
                             : !inWindow   ? DevTokens::BorderDim
                             : (g.window_start != -1 ? DevTokens::BorderBlue : DevTokens::BorderSubtle);

    if (numVal && ag.count > 1) {
      float normH = std::clamp(std::abs(*numVal) / maxVal, 0.1f, 1.0f) * 90.0f;
      float barCy = -ag.cardH * 0.5f - 16.0f - normH * 0.5f;
      DevTokens::Color4 barFill = n.is_mutated ? DevTokens::BorderRed
                                : isCompared  ? DevTokens::BorderYellow
                                : DevTokens::BorderBlue;
      barFill.a = 0.25f;
      emitBox("bar:" + std::to_string(i), cx, barCy, ag.cardW * 0.65f, normH,
              barFill, n.is_mutated ? DevTokens::BorderRed : (isCompared ? DevTokens::BorderYellow : DevTokens::BorderSubtle),
              4.0f, 2.0f, n.is_mutated, isCompared);
    }

    std::string aKey = "arr:" + std::to_string(i);
    emitBox(aKey, cx, 0.0f, ag.cardW, ag.cardH,
            fill, border, 7.0f, 0.0f, n.is_mutated, isCompared);

    if (n.is_mutated && !n.prev_value.empty() && n.prev_value != n.value) {
      emitNodeText(aKey, cx, 0.0f, 0.0f, -6.0f, DevTokens::TextHighlight, n.value, true);
      emitNodeText(aKey, cx, 0.0f, 0.0f, 11.0f, DevTokens::AccentYellow, "was " + n.prev_value, true);
    } else {
      emitNodeText(aKey, cx, 0.0f, 0.0f, 0.0f,
                   n.is_mutated ? DevTokens::TextHighlight : (inWindow ? DevTokens::TextPrimary : DevTokens::TextDim),
                   n.value, true);
    }
    emitNodeText(aKey, cx, 0.0f, 0.0f, ag.cardH * 0.5f + 14.0f, DevTokens::TextDim, "[" + std::to_string(i) + "]", true);
  }

  // Swap arc for complementary array mutations
  void emitSwapArc(const ArrayGeom &ag, size_t swapA, size_t swapB) {
    float ax = ag.x(swapA);
    float bx = ag.x(swapB);
    float by = ag.cardH * 0.5f + 26.0f;
    float archY = by + 26.0f;
    emitKeyedEdge("swap:" + std::to_string(swapA) + "<->" + std::to_string(swapB),
                  ax, by, (ax + bx) * 0.5f, archY, bx, by,
                  2.2f, true, DevTokens::BorderYellow, 1.4f, true);
    emitEdge(bx, by, (ax + bx) * 0.5f, archY, ax, by,
             2.2f, true, DevTokens::BorderYellow, 1.4f, true);
    emitText((ax + bx) * 0.5f, archY + 8.0f, DevTokens::AccentYellow, "swap", true);
  }

  // Pointer cursors above array
  void emitArrayCursors(const VisualScene &scene, const ArrayGeom &ag) {
    std::unordered_map<int64_t, std::vector<std::string>> idxPtrs;
    for (const auto &p : scene.pointers) {
      if (p.target_index >= 0 && p.target_index < static_cast<int64_t>(ag.count)) {
        idxPtrs[p.target_index].push_back(p.label + "=" + std::to_string(p.target_index));
      }
    }
    for (const auto &kv : idxPtrs) {
      float cx = ag.x(static_cast<size_t>(kv.first));
      emitPointerBadges(cx, -ag.cardH * 0.5f - (ag.count > 1 ? 114.0f : 0.0f), kv.second);
    }
  }

  // Comparison bracket with actual relation
  void emitCompareBracket(const VisualScene &scene, const ArrayGeom &ag) {
    size_t ia = static_cast<size_t>(scene.graph.compare_a);
    size_t ib = static_cast<size_t>(scene.graph.compare_b);
    float ax = ag.x(ia);
    float bx = ag.x(ib);
    float by = ag.cardH * 0.5f + 28.0f;
    float archY = by + 22.0f;
    const std::string &va = scene.nodes[ia].value;
    const std::string &vb = scene.nodes[ib].value;
    const std::string rel = va + " " + crix::compare_relation(va, vb) + " " + vb;
    emitEdge(ax, by, (ax + bx) * 0.5f, archY, bx, by, 2.0f, false, DevTokens::BorderYellow);
    emitText((ax + bx) * 0.5f, archY + 8.0f, DevTokens::AccentYellow, rel, true);
  }

  void layoutSequenceArray(const VisualScene &scene) {
    ArrayGeom ag;
    ag.count = scene.nodes.size();
    ag.cardW = isCompact ? 58.0f : 72.0f;
    ag.cardH = isCompact ? 50.0f : 62.0f;
    ag.gap   = isCompact ? 8.0f  : 12.0f;
    const float totalW = static_cast<float>(ag.count) * ag.cardW +
                         static_cast<float>(ag.count > 0 ? ag.count - 1 : 0) * ag.gap;
    ag.startX = -totalW * 0.5f + ag.cardW * 0.5f;

    // Detect max numeric value for proportional bar background
    std::vector<std::optional<float>> numVals(ag.count);
    float maxVal = 1.0f;
    for (size_t i = 0; i < ag.count; ++i) {
      try { numVals[i] = std::stof(scene.nodes[i].value); } catch (...) {}
      if (numVals[i]) maxVal = std::max(maxVal, std::abs(*numVals[i]));
    }

    // Pre-detect swap so comparison highlights/arcs don't overlap swap arcs
    const auto swap = detectArraySwap(scene);

    emitArrayWindow(scene.graph, ag);
    for (size_t i = 0; i < ag.count; ++i) {
      emitArrayCell(scene, ag, i, numVals[i], maxVal, swap.has_value());
    }
    if (swap) emitSwapArc(ag, swap->first, swap->second);
    emitArrayCursors(scene, ag);
    // Suppressed when the swap arc is shown
    if (!swap && hasComparePair(scene.graph, ag.count)) emitCompareBracket(scene, ag);
  }

  void layoutStructCards(const VisualScene &scene) {
    const float cardW = 240.0f;
    const float gap = 20.0f;
    const float startX = -static_cast<float>(scene.nodes.size() - 1) * (cardW + gap) * 0.5f;
    for (size_t i = 0; i < scene.nodes.size(); ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + gap);
      float fieldH = isCompact ? 22.0f : 26.0f;
      float cardH = 38.0f + static_cast<float>(n.properties.size()) * fieldH + 10.0f;
      std::string stKey = "struct:" + n.label;
      emitCard(stKey, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated);
      float topY = -cardH * 0.5f;
      emitNodeText(stKey, cx, 0.0f, 0.0f, topY + 14.0f, DevTokens::AccentCyan, n.label, true);
      float fy = topY + 38.0f;
      for (const auto &prop : n.properties) {
        emitNodeText(stKey, cx, 0.0f, -cardW * 0.42f, fy, DevTokens::TextMuted,
                     prop.name + ": " + prop.value, false);
        fy += fieldH;
      }
    }
  }

  void layoutPointerLinks(const VisualScene &scene) {
    const float cardW = 160.0f, cardH = 72.0f, gap = 58.0f;
    const float startX = -static_cast<float>(scene.nodes.size() - 1) * (cardW + gap) * 0.5f;
    for (size_t i = 0; i < scene.nodes.size(); ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + gap);
      std::string pKey = "ptrnode:" + n.label;
      emitCard(pKey, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated);
      emitNodeText(pKey, cx, 0.0f, 0.0f, -14.0f, DevTokens::AccentCyan, "*" + n.label, true);
      emitNodeText(pKey, cx, 0.0f, 0.0f,   8.0f, DevTokens::TextPrimary, "-> " + n.value, true);
      if (i + 1 < scene.nodes.size()) {
        emitKeyedEdge("ptrlink:" + n.label + "->" + scene.nodes[i + 1].label,
                      cx + cardW * 0.5f, 0.0f, cx + cardW * 0.5f + gap * 0.5f, 0.0f,
                      cx + cardW * 0.5f + gap - 2.0f, 0.0f, 2.0f, true, DevTokens::BorderBlue, 0.6f);
      }
    }
  }

  void layoutScalars(const VisualScene &scene) {
    const float cardW = 160.0f, cardH = 78.0f, gap = 16.0f;
    const float startX = -static_cast<float>(scene.nodes.size() - 1) * (cardW + gap) * 0.5f;
    for (size_t i = 0; i < scene.nodes.size(); ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + gap);
      std::string scKey = "scalar:" + n.label;
      emitCard(scKey, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated);
      emitNodeText(scKey, cx, 0.0f, 0.0f, -18.0f, DevTokens::TextMuted, n.label, true);
      emitNodeText(scKey, cx, 0.0f, 0.0f,   4.0f, DevTokens::TextHighlight, n.value, true);
      emitNodeText(scKey, cx, 0.0f, 0.0f,  24.0f, DevTokens::TextDim, n.type, true);
    }
  }
};

} // namespace

static void layoutScene(LayoutBuilder &b, const VisualScene &scene) {
  const StructureGraph &g = scene.graph;
  if (scene.nodes.empty() && g.nodes.empty()) return;
  if (g.recursion && !g.nodes.empty()) {
    b.layoutRecursionTree(scene);
    return;
  }
  switch (g.layout) {
    case Layout::LINKED_LIST:
      if (!g.nodes.empty()) return b.layoutLinkedList(scene);
      break;
    case Layout::BINARY_TREE:
    case Layout::NARY_TREE:
      if (!g.nodes.empty()) return b.layoutTree(scene, g.layout == Layout::BINARY_TREE);
      break;
    case Layout::HEAP:
      if (!g.nodes.empty()) return b.layoutTree(scene, true);
      break;
    case Layout::GRAPH:
      if (!g.nodes.empty()) return b.layoutGeneralGraph(scene);
      break;
    case Layout::GRID:
      if (g.grid_rows > 0 && g.grid_cols > 0) return b.layoutGrid2D(scene);
      break;
    case Layout::STACK:
      return b.layoutStack(scene);
    case Layout::QUEUE:
      return b.layoutQueue(scene);
    case Layout::MAP_SET:
      return b.layoutHashMap(scene);
    default:
      break;
  }
  if (scene.nodes.empty()) return;
  switch (scene.nodes[0].kind) {
    case VisualNodeKind::ARRAY_CELL:    b.layoutSequenceArray(scene); break;
    case VisualNodeKind::STRUCT_RECORD: b.layoutStructCards(scene);   break;
    case VisualNodeKind::POINTER_LINK:  b.layoutPointerLinks(scene);  break;
    default:                            b.layoutScalars(scene);       break;
  }
}

BuiltLayout AnimationEngine::buildLayout(const VisualScene &scene,
                                         DensityMode density,
                                         const std::string &hoveredKey,
                                         const std::string &selectedKey,
                                         bool recordStepTransition) {
  if (scene.is_empty || scene.nodes.empty()) {
    return BuiltLayout{};
  }

  if (recordStepTransition) {
    m_prevCenters = std::move(m_currCenters);
    m_prevSizes   = std::move(m_currSizes);
    m_prevEdges   = std::move(m_currEdges);
  }
  m_currCenters.clear();
  m_currSizes.clear();
  m_currEdges.clear();

  LayoutBuilder b(density == DensityMode::COMPACT,
                  hoveredKey, selectedKey,
                  m_prevCenters, m_prevSizes,
                  m_currCenters, m_currSizes,
                  m_prevEdges, m_currEdges);

  // Main structure, then the step's other structures stacked below it, then watched values.
  float nextTop = 0.0f;
  auto place = [&](const VisualScene &sc, const std::string &prefix) {
    const float minY = b.L.boundsMinY, maxY = b.L.boundsMaxY;
    b.prefix = prefix;
    // The offset must be known before emitting (previous-step positions are looked up by
    // key), so a dry run at offset 0 measures the structure's top first.
    BuiltLayout saved = b.L;
    b.offY = 0.0f;
    b.L.boundsMinY = 1e6f;
    b.L.boundsMaxY = -1e6f;
    layoutScene(b, sc);
    const float h0 = b.L.boundsMinY;
    b.L = std::move(saved);
    b.L.boundsMinY = minY;
    b.L.boundsMaxY = maxY;
    b.offY = prefix.empty() ? 0.0f : nextTop - h0;
    layoutScene(b, sc);
    if (!sc.title.empty() && !prefix.empty())
      b.emitText(0.0f, h0 - 26.0f, DevTokens::TextMuted, sc.title + "  " + sc.graph.description, true);
    nextTop = b.L.boundsMaxY + 70.0f;
  };
  place(scene, "");
  for (size_t i = 0; i < scene.companions.size(); ++i) place(scene.companions[i], "s" + std::to_string(i + 1) + ":");
  if (!scene.watches.empty()) {
    b.prefix = "";
    b.offY = 0.0f;
    b.layoutWatches(scene.watches, nextTop);
  }
  return b.L;
}

