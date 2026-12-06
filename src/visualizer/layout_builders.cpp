#include "visualizer/anim_engine.h"
#include <algorithm>
#include <cmath>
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


using PrevMap = std::unordered_map<std::string, std::pair<float, float>>;
using PosMap  = std::unordered_map<std::string, ImVec2>;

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

  LayoutBuilder(bool compact,
                const std::string &hovered,
                const std::string &selected,
                const PrevMap &pCenters,
                const PrevMap &pSizes,
                PrevMap &cCenters,
                PrevMap &cSizes)
      : isCompact(compact),
        hoveredKey(hovered),
        selectedKey(selected),
        prevCenters(pCenters),
        prevSizes(pSizes),
        currCenters(cCenters),
        currSizes(cSizes) {
    L.boundsMinX =  1e6f; L.boundsMinY =  1e6f;
    L.boundsMaxX = -1e6f; L.boundsMaxY = -1e6f;
  }

  void emitBox(const std::string &key,
               float cx, float cy, float w, float h,
               DevTokens::Color4 fill, DevTokens::Color4 border,
               float radius, float shapeKind,
               bool isMutated,
               const std::string &hbLabel = "",
               const std::string &hbVal = "") {
    NodeInstanceData inst{};
    auto prevC = prevCenters.find(key);
    auto prevS = prevSizes.find(key);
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
    inst.isHovered    = (!key.empty() && (key == hoveredKey || key == selectedKey)) ? 1.0f : 0.0f;
    inst.shapeKind    = shapeKind;
    L.nodes.push_back(inst);

    expandBounds(L, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
    if (!key.empty()) {
      L.hitboxes.push_back({key, hbLabel, hbVal,
                            cx - w * 0.5f, cy - h * 0.5f,
                            cx + w * 0.5f, cy + h * 0.5f});
    }
  }

  void emitCard(const std::string &key,
                float cx, float cy, float w, float h,
                float radius, float shapeKind, bool isMutated,
                const std::string &hbLabel, const std::string &hbVal) {
    emitBox(key, cx, cy, w, h,
            isMutated ? DevTokens::CardBgMut : DevTokens::CardBg,
            isMutated ? DevTokens::BorderRed : DevTokens::BorderSubtle,
            radius, shapeKind, isMutated, hbLabel, hbVal);
  }

  void emitEdge(float x0, float y0, float cx, float cy, float x1, float y1,
                float thickness, bool arrow, DevTokens::Color4 col,
                float flowSpeed = 0.0f, bool mutated = false) {
    EdgeInstanceData e{};
    e.p0[0] = x0; e.p0[1] = y0;
    e.ctrl[0] = cx; e.ctrl[1] = cy;
    e.p1[0] = x1; e.p1[1] = y1;
    e.thickness = thickness;
    e.hasArrow  = arrow ? 1.0f : 0.0f;
    setRgba(e.color, col);
    e.flowSpeed = flowSpeed;
    e.isMutated = mutated ? 1.0f : 0.0f;
    L.edges.push_back(e);
    expandBounds(L, std::min({x0, cx, x1}), std::min({y0, cy, y1}),
                    std::max({x0, cx, x1}), std::max({y0, cy, y1}));
  }

  void emitText(float wx, float wy, ImU32 col, const std::string &txt, bool centered = true) {
    if (txt.empty()) return;
    L.texts.push_back({wx, wy, col, txt, centered});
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
      po.currY = by;
      auto prevIt = prevCenters.find(ptrKey);
      if (prevIt != prevCenters.end()) {
        po.prevX = prevIt->second.first;
        po.prevY = prevIt->second.second;
      } else {
        po.prevX = anchorX;
        po.prevY = by;
      }
      po.w = bw;
      po.h = 20.0f;
      po.color = IM_COL32(static_cast<int>(col.r * 255.0f),
                          static_cast<int>(col.g * 255.0f),
                          static_cast<int>(col.b * 255.0f),
                          220);
      L.pointerOverlays.push_back(std::move(po));

      emitEdge(anchorX, by + 10.0f, anchorX, (by + 10.0f + topY - 2.0f) * 0.5f,
               anchorX, topY - 2.0f, 1.6f, true, col, 0.0f, false);
    }
  }

  void layoutLinkedList(const VisualScene &scene) {
    const auto &gnodes = scene.graph.nodes;
    const float cardW = isCompact ? 86.0f : 104.0f;
    const float cardH = isCompact ? 44.0f : 54.0f;
    const float gapX  = isCompact ? 48.0f : 62.0f;
    const size_t maxPerRow = 7;
    const size_t cols = std::min(gnodes.size(), maxPerRow);
    const size_t rows = (gnodes.size() + maxPerRow - 1) / maxPerRow;
    const float totalW = static_cast<float>(cols) * cardW + static_cast<float>(cols - 1) * gapX;
    const float totalH = static_cast<float>(rows) * (cardH + 74.0f) - 74.0f;
    const float startX = -totalW * 0.5f + cardW * 0.5f;
    const float startY = -totalH * 0.5f + cardH * 0.5f;

    PosMap posMap;
    for (size_t i = 0; i < gnodes.size(); ++i) {
      size_t r = i / maxPerRow;
      size_t c = i % maxPerRow;
      float cx = startX + static_cast<float>(c) * (cardW + gapX);
      float cy = startY + static_cast<float>(r) * (cardH + 74.0f);
      posMap[gnodes[i].id] = ImVec2(cx, cy);

      const auto &n = gnodes[i];
      emitCard("node:" + n.id, cx, cy, cardW, cardH, 8.0f, 0.0f, n.is_mutated, n.id, n.label);
      emitText(cx, cy - 4.0f, n.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary, n.label, true);
      if (!n.type.empty()) {
        std::string shortType = n.type.size() > 14 ? n.type.substr(0, 12) + ".." : n.type;
        emitText(cx, cy + cardH * 0.5f + 12.0f, DevTokens::TextDim, shortType, true);
      }
      emitPointerBadges(cx, cy - cardH * 0.5f, n.pointer_labels);
    }

    for (const auto &edge : scene.graph.edges) {
      auto fIt = posMap.find(edge.from_id);
      auto tIt = posMap.find(edge.to_id);
      if (fIt == posMap.end() || tIt == posMap.end()) continue;
      ImVec2 a = fIt->second, b = tIt->second;
      bool backEdge = (b.x <= a.x && std::abs(b.y - a.y) < 10.0f) || (b.y < a.y);
      if (backEdge) {
        // Cyclic back-edge loops gracefully above nodes
        float p0x = a.x, p0y = a.y - cardH * 0.5f;
        float p1x = b.x, p1y = b.y - cardH * 0.5f - 2.0f;
        float archY = std::min(p0y, p1y) - 65.0f;
        emitEdge(p0x, p0y, (p0x + p1x) * 0.5f, archY, p1x, p1y,
                 2.2f, true, DevTokens::BorderYellow, 1.3f, true);
        emitText((p0x + p1x) * 0.5f, archY * 0.75f + p0y * 0.25f - 10.0f,
                 DevTokens::AccentYellow, "cycle", true);
      } else if (std::abs(a.y - b.y) < 5.0f) {
        float x0 = a.x + cardW * 0.5f;
        float x1 = b.x - cardW * 0.5f - 2.0f;
        emitEdge(x0, a.y, (x0 + x1) * 0.5f, a.y, x1, b.y,
                 2.0f, true, DevTokens::BorderBlue, 0.9f, edge.is_mutated);
        if (!edge.label.empty()) {
          emitText((x0 + x1) * 0.5f, a.y - 12.0f, DevTokens::TextDim, edge.label, true);
        }
      } else {
        float x0 = a.x, y0 = a.y + cardH * 0.5f;
        float x1 = b.x, y1 = b.y - cardH * 0.5f - 2.0f;
        emitEdge(x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1,
                 2.0f, true, DevTokens::BorderBlue, 0.9f, edge.is_mutated);
      }
    }
  }

  void layoutTree(const VisualScene &scene, DSATopology topo) {
    const auto &gnodes = scene.graph.nodes;
    const float cardW = isCompact ? 72.0f : 86.0f;
    const float cardH = isCompact ? 38.0f : 46.0f;
    const float levelH = isCompact ? 76.0f : 94.0f;

    std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> childrenMap;
    for (const auto &e : scene.graph.edges) {
      childrenMap[e.from_id].push_back({e.to_id, e.label});
    }

    struct QN { std::string id; float x; float y; float spread; };
    std::vector<QN> q;
    PosMap posMap;
    std::unordered_set<std::string> placed;

    float initSpread = (topo == DSATopology::BINARY_TREE)
                           ? std::max(140.0f, static_cast<float>(gnodes.size()) * 24.0f)
                           : std::max(180.0f, static_cast<float>(gnodes.size()) * 28.0f);
    q.push_back({gnodes[0].id, 0.0f, -120.0f, initSpread});
    posMap[gnodes[0].id] = ImVec2(0.0f, -120.0f);
    placed.insert(gnodes[0].id);

    size_t qh = 0;
    while (qh < q.size()) {
      QN cur = q[qh++];
      const auto &kids = childrenMap[cur.id];
      if (kids.empty()) continue;

      if (topo == DSATopology::BINARY_TREE && kids.size() <= 2) {
        float nextSpread = std::max(cur.spread * 0.52f, cardW * 0.65f);
        for (size_t k = 0; k < kids.size(); ++k) {
          const auto &kidId = kids[k].first;
          const auto &lbl = kids[k].second;
          if (placed.count(kidId)) continue;
          float dir = (lbl == "left" || (lbl != "right" && k == 0)) ? -1.0f : 1.0f;
          float kx = cur.x + dir * cur.spread;
          float ky = cur.y + levelH;
          posMap[kidId] = ImVec2(kx, ky);
          placed.insert(kidId);
          q.push_back({kidId, kx, ky, nextSpread});
        }
      } else {
        float step = std::max(cardW + 24.0f, (cur.spread * 2.0f) / static_cast<float>(kids.size()));
        float startX = cur.x - step * static_cast<float>(kids.size() - 1) * 0.5f;
        float nextSpread = std::max(cur.spread * 0.45f, cardW * 0.65f);
        for (size_t k = 0; k < kids.size(); ++k) {
          const auto &kidId = kids[k].first;
          if (placed.count(kidId)) continue;
          float kx = startX + static_cast<float>(k) * step;
          float ky = cur.y + levelH;
          posMap[kidId] = ImVec2(kx, ky);
          placed.insert(kidId);
          q.push_back({kidId, kx, ky, nextSpread});
        }
      }
    }

    float fallbackY = -120.0f + levelH;
    for (const auto &n : gnodes) {
      if (!posMap.count(n.id)) {
        posMap[n.id] = ImVec2(0.0f, fallbackY);
        fallbackY += cardH + 18.0f;
      }
    }

    for (const auto &e : scene.graph.edges) {
      auto fIt = posMap.find(e.from_id);
      auto tIt = posMap.find(e.to_id);
      if (fIt == posMap.end() || tIt == posMap.end()) continue;
      ImVec2 a = fIt->second, b = tIt->second;
      float x0 = a.x, y0 = a.y + cardH * 0.5f;
      float x1 = b.x, y1 = b.y - cardH * 0.5f - 2.0f;
      emitEdge(x0, y0, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1, y1,
               1.8f, true, DevTokens::BorderBlue, 0.7f, e.is_mutated);
      if (!e.label.empty()) {
        emitText((x0 + x1) * 0.5f + ((x1 < x0) ? -14.0f : 14.0f),
                 (y0 + y1) * 0.5f - 4.0f, DevTokens::TextDim, e.label, true);
      }
    }

    for (const auto &n : gnodes) {
      ImVec2 c = posMap[n.id];
      emitCard("node:" + n.id, c.x, c.y, cardW, cardH, 8.0f, 0.0f, n.is_mutated, n.id, n.label);
      emitText(c.x, c.y, n.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary, n.label, true);
      emitPointerBadges(c.x, c.y - cardH * 0.5f, n.pointer_labels);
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
      float dx = b.x - a.x, dy = b.y - a.y;
      float len = std::max(std::sqrt(dx * dx + dy * dy), 1.0f);
      float ux = dx / len, uy = dy / len;
      float x0 = a.x + ux * (cardW * 0.48f), y0 = a.y + uy * (cardH * 0.48f);
      float x1 = b.x - ux * (cardW * 0.48f), y1 = b.y - uy * (cardH * 0.48f);
      float nx = -uy * 26.0f, ny = ux * 26.0f;
      emitEdge(x0, y0, (x0 + x1) * 0.5f + nx, (y0 + y1) * 0.5f + ny, x1, y1,
               1.8f, true, DevTokens::BorderBlue, 0.8f, e.is_mutated);
    }

    for (const auto &n : gnodes) {
      ImVec2 c = posMap[n.id];
      emitCard("node:" + n.id, c.x, c.y, cardW, cardH, 12.0f, 3.0f, n.is_mutated, n.id, n.label);
      emitText(c.x, c.y, DevTokens::TextPrimary, n.label, true);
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
        emitCard("cell:" + n.id, cx, cy, cellW, cellH, 5.0f, 0.0f, n.is_mutated, n.type, n.label);
        emitText(cx, cy, n.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary, n.label, true);
      }
    }
  }

  void layoutStack(const VisualScene &scene) {
    const size_t count = scene.nodes.size();
    const float cardW = isCompact ? 180.0f : 220.0f;
    const float cardH = isCompact ? 30.0f  : 36.0f;
    const float spacing = 6.0f;
    const float baseY = static_cast<float>(count) * (cardH + spacing) * 0.5f;

    emitEdge(-cardW * 0.62f, baseY + 10.0f, 0.0f, baseY + 10.0f, cardW * 0.62f, baseY + 10.0f,
             2.2f, false, DevTokens::BorderSubtle);
    emitText(0.0f, baseY + 24.0f, DevTokens::TextDim, "[BASE]", true);

    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cy = baseY - (static_cast<float>(i) + 0.5f) * (cardH + spacing);
      emitCard("stack:" + std::to_string(i), 0.0f, cy, cardW, cardH, 5.0f, 0.0f, n.is_mutated, n.label, n.value);
      emitText(-cardW * 0.42f, cy, n.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary,
               "[" + std::to_string(i) + "]  " + n.label, false);
      if (i + 1 == count) {
        emitText(cardW * 0.5f + 36.0f, cy, DevTokens::AccentCyan, "< TOP", true);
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

    emitText(startX - cardW * 0.5f - 36.0f, 0.0f, DevTokens::TextMuted, "FRONT <", true);
    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + spacing);
      emitCard("queue:" + std::to_string(i), cx, 0.0f, cardW, cardH, 6.0f, 0.0f, n.is_mutated, n.label, n.value);
      emitText(cx, -4.0f, n.is_mutated ? DevTokens::TextHighlight : DevTokens::TextPrimary, n.label, true);
      emitText(cx, cardH * 0.5f + 12.0f, DevTokens::TextDim, "[" + std::to_string(i) + "]", true);
    }
    emitText(startX + totalW - cardW * 0.5f + 36.0f, 0.0f, DevTokens::TextMuted, "< REAR", true);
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
      emitCard("map:" + std::to_string(i), 0.0f, cy, cardW, itemH, 6.0f, 0.0f, n.is_mutated, n.label, n.value);
      emitText(-cardW * 0.44f, cy, DevTokens::TextPrimary, n.label, false);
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
      emitBox("frame:" + n.id, 0.0f, cy, cardW, cardH,
              n.is_mutated ? DevTokens::CardBgActive : DevTokens::CardBg,
              n.is_mutated ? DevTokens::BorderBlue : DevTokens::BorderSubtle,
              6.0f, 0.0f, false, n.type, n.label);
      emitText(-cardW * 0.44f, cy, DevTokens::TextPrimary, "[" + n.type + "] " + n.label, false);
      if (i + 1 < gnodes.size()) {
        emitEdge(0.0f, cy + cardH * 0.5f, 0.0f, cy + cardH * 0.5f + gap * 0.5f,
                 0.0f, cy + cardH * 0.5f + gap - 2.0f,
                 1.8f, true, DevTokens::BorderBlue, 0.6f, false);
      }
    }
  }

  void layoutSequenceArray(const VisualScene &scene) {
    const size_t count = scene.nodes.size();
    const float cardW = isCompact ? 58.0f : 72.0f;
    const float cardH = isCompact ? 50.0f : 62.0f;
    const float gap   = isCompact ? 8.0f  : 12.0f;
    const float totalW = static_cast<float>(count) * cardW + static_cast<float>(count > 0 ? count - 1 : 0) * gap;
    const float startX = -totalW * 0.5f + cardW * 0.5f;

    // Detect max numeric value for proportional bar background
    float maxVal = 1.0f;
    for (const auto &n : scene.nodes) {
      try { maxVal = std::max(maxVal, std::abs(std::stof(n.value))); } catch (...) {}
    }

    for (size_t i = 0; i < count; ++i) {
      const auto &n = scene.nodes[i];
      float cx = startX + static_cast<float>(i) * (cardW + gap);

      bool inWindow = true;
      if (scene.graph.window_start != -1 && scene.graph.window_end != -1) {
        inWindow = (static_cast<int64_t>(i) >= scene.graph.window_start &&
                    static_cast<int64_t>(i) <= scene.graph.window_end);
      }
      bool isFocus = (static_cast<int64_t>(i) == scene.graph.focus_index);

      DevTokens::Color4 fill   = n.is_mutated ? DevTokens::CardBgMut
                               : !inWindow   ? DevTokens::CardBgDim
                               : DevTokens::CardBg;
      DevTokens::Color4 border = n.is_mutated ? DevTokens::BorderRed
                               : isFocus     ? DevTokens::BorderYellow
                               : !inWindow   ? DevTokens::BorderDim
                               : (scene.graph.window_start != -1 ? DevTokens::BorderBlue : DevTokens::BorderSubtle);

      float numVal = 0.0f;
      bool isNumeric = false;
      try { numVal = std::stof(n.value); isNumeric = true; } catch (...) {}
      if (isNumeric && count > 1) {
        float normH = std::clamp(std::abs(numVal) / maxVal, 0.1f, 1.0f) * 90.0f;
        float barCy = -cardH * 0.5f - 16.0f - normH * 0.5f;
        DevTokens::Color4 barFill = n.is_mutated ? DevTokens::BorderRed : DevTokens::BorderBlue;
        barFill.a = 0.25f;
        emitBox("bar:" + std::to_string(i), cx, barCy, cardW * 0.65f, normH,
                barFill, n.is_mutated ? DevTokens::BorderRed : DevTokens::BorderSubtle,
                4.0f, 2.0f, n.is_mutated);
      }

      emitBox("arr:" + std::to_string(i), cx, 0.0f, cardW, cardH,
              fill, border, 7.0f, 0.0f, n.is_mutated, "[" + std::to_string(i) + "]", n.value);

      emitText(cx, 0.0f, n.is_mutated ? DevTokens::TextHighlight : (inWindow ? DevTokens::TextPrimary : DevTokens::TextDim),
               n.value, true);
      emitText(cx, cardH * 0.5f + 14.0f, DevTokens::TextDim, "[" + std::to_string(i) + "]", true);
    }

    // Pointer cursors above array
    std::unordered_map<int64_t, std::vector<std::string>> idxPtrs;
    for (const auto &p : scene.pointers) {
      if (p.target_index >= 0 && p.target_index < static_cast<int64_t>(count)) {
        idxPtrs[p.target_index].push_back(p.label + "=" + std::to_string(p.target_index));
      }
    }
    for (const auto &kv : idxPtrs) {
      float cx = startX + static_cast<float>(kv.first) * (cardW + gap);
      emitPointerBadges(cx, -cardH * 0.5f - (count > 1 ? 114.0f : 0.0f), kv.second);
    }

    // Comparison bracket
    if (scene.graph.compare_a >= 0 && scene.graph.compare_b >= 0 &&
        static_cast<size_t>(scene.graph.compare_a) < count &&
        static_cast<size_t>(scene.graph.compare_b) < count &&
        scene.graph.compare_a != scene.graph.compare_b) {
      float ax = startX + static_cast<float>(scene.graph.compare_a) * (cardW + gap);
      float bx = startX + static_cast<float>(scene.graph.compare_b) * (cardW + gap);
      float by = cardH * 0.5f + 28.0f;
      float archY = by + 18.0f;
      emitEdge(ax, by, (ax + bx) * 0.5f, archY, bx, by, 1.8f, false, DevTokens::BorderYellow);
      emitText((ax + bx) * 0.5f, archY + 8.0f, DevTokens::AccentYellow, "cmp", true);
    }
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
      emitCard("struct:" + n.label, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated, n.label, n.type);
      float topY = -cardH * 0.5f;
      emitText(cx, topY + 14.0f, DevTokens::AccentCyan, n.label, true);
      float fy = topY + 38.0f;
      for (const auto &prop : n.properties) {
        emitText(cx - cardW * 0.42f, fy, DevTokens::TextMuted,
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
      emitCard("ptr:" + n.label, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated, n.label, n.value);
      emitText(cx, -14.0f, DevTokens::AccentCyan, "*" + n.label, true);
      emitText(cx,   8.0f, DevTokens::TextPrimary, "-> " + n.value, true);
      if (i + 1 < scene.nodes.size()) {
        emitEdge(cx + cardW * 0.5f, 0.0f, cx + cardW * 0.5f + gap * 0.5f, 0.0f,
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
      emitCard("scalar:" + n.label, cx, 0.0f, cardW, cardH, 8.0f, 0.0f, n.is_mutated, n.label, n.value);
      emitText(cx, -18.0f, DevTokens::TextMuted, n.label, true);
      emitText(cx,   4.0f, DevTokens::TextHighlight, n.value, true);
      emitText(cx,  24.0f, DevTokens::TextDim, n.type, true);
    }
  }
};

} // namespace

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
  }
  m_currCenters.clear();
  m_currSizes.clear();

  LayoutBuilder b(density == DensityMode::COMPACT,
                  hoveredKey, selectedKey,
                  m_prevCenters, m_prevSizes,
                  m_currCenters, m_currSizes);

  const DSATopology topo = scene.graph.topology;
  if (topo == DSATopology::LINKED_LIST && !scene.graph.nodes.empty()) {
    b.layoutLinkedList(scene);
  } else if ((topo == DSATopology::BINARY_TREE || topo == DSATopology::GENERAL_TREE) &&
             !scene.graph.nodes.empty()) {
    b.layoutTree(scene, topo);
  } else if (topo == DSATopology::GENERAL_GRAPH && !scene.graph.nodes.empty()) {
    b.layoutGeneralGraph(scene);
  } else if (topo == DSATopology::GRID_2D && scene.graph.grid_rows > 0 && scene.graph.grid_cols > 0) {
    b.layoutGrid2D(scene);
  } else if (topo == DSATopology::STACK) {
    b.layoutStack(scene);
  } else if (topo == DSATopology::QUEUE) {
    b.layoutQueue(scene);
  } else if (topo == DSATopology::HASH_MAP) {
    b.layoutHashMap(scene);
  } else if (topo == DSATopology::RECURSION_TREE && !scene.graph.nodes.empty()) {
    b.layoutRecursionTree(scene);
  } else {
    switch (scene.nodes[0].kind) {
      case VisualNodeKind::ARRAY_CELL:    b.layoutSequenceArray(scene); break;
      case VisualNodeKind::STRUCT_RECORD: b.layoutStructCards(scene);   break;
      case VisualNodeKind::POINTER_LINK:  b.layoutPointerLinks(scene);  break;
      default:                            b.layoutScalars(scene);       break;
    }
  }

  return b.L;
}

