#include "hud_renderer.h"

#include "raylib.h"

#include <algorithm>
#include <vector>

namespace engine {

bool HudRenderer::IsEntityCanvasEnabled(const Scene &scene, Entity e) {
  Entity cur = e;
  int guard = 0;
  while (cur.IsValid() && scene.IsAlive(cur) && guard++ < 64) {
    if (const UICanvas *c = scene.Get<UICanvas>(cur)) {
      if (!c->enabled)
        return false;
    }
    cur = scene.Parent(cur);
  }
  return true;
}

namespace {

int ResolveCanvasSortOrder(const Scene &scene, Entity e) {
  Entity cur = e;
  int guard = 0;
  while (cur.IsValid() && scene.IsAlive(cur) && guard++ < 64) {
    if (const UICanvas *c = scene.Get<UICanvas>(cur)) {
      return c->sortOrder;
    }
    cur = scene.Parent(cur);
  }
  return 0;
}

struct HudDrawItem {
  int sortOrder = 0;
  int kindOrder = 0; // 0 = Panel, 1 = Bar, 2 = Text (painel atrás, texto na frente)
  Entity entity{};
};

} // namespace

void HudRenderer::Render(const Scene &scene, int viewportWidth,
                         int viewportHeight) {
  if (viewportWidth <= 0 || viewportHeight <= 0)
    return;

  std::vector<HudDrawItem> items;
  items.reserve(32);

  scene.ForEach<UIPanel>([&](Entity e, const UIPanel &p) {
    if (p.visible && IsEntityCanvasEnabled(scene, e)) {
      items.push_back({ResolveCanvasSortOrder(scene, e), 0, e});
    }
  });
  scene.ForEach<UIBar>([&](Entity e, const UIBar &b) {
    if (b.visible && IsEntityCanvasEnabled(scene, e)) {
      items.push_back({ResolveCanvasSortOrder(scene, e), 1, e});
    }
  });
  scene.ForEach<UIText>([&](Entity e, const UIText &t) {
    if (t.visible && !t.text.empty() && IsEntityCanvasEnabled(scene, e)) {
      items.push_back({ResolveCanvasSortOrder(scene, e), 2, e});
    }
  });

  if (items.empty())
    return;

  std::stable_sort(items.begin(), items.end(),
                   [](const HudDrawItem &a, const HudDrawItem &b) {
                     if (a.sortOrder != b.sortOrder)
                       return a.sortOrder < b.sortOrder;
                     return a.kindOrder < b.kindOrder;
                   });

  for (const auto &item : items) {
    if (item.kindOrder == 0) {
      const UIPanel *p = scene.Get<UIPanel>(item.entity);
      if (!p)
        continue;
      const Rectangle rec{p->x, p->y, std::max(1.0f, p->width),
                          std::max(1.0f, p->height)};
      DrawRectangleRec(rec, p->backgroundColor);
      if (p->borderThickness > 0.0f) {
        DrawRectangleLinesEx(rec, p->borderThickness, p->borderColor);
      }
    } else if (item.kindOrder == 1) {
      const UIBar *b = scene.Get<UIBar>(item.entity);
      if (!b)
        continue;
      const float w = std::max(4.0f, b->width);
      const float h = std::max(2.0f, b->height);
      const Rectangle bg{b->x, b->y, w, h};
      DrawRectangleRec(bg, b->backgroundColor);

      const float ratio =
          (b->maxValue > 1e-5f) ? std::clamp(b->value / b->maxValue, 0.0f, 1.0f)
                                : 0.0f;
      if (ratio > 0.0f) {
        const Rectangle fill{b->x, b->y, w * ratio, h};
        DrawRectangleRec(fill, b->fillColor);
      }
      DrawRectangleLinesEx(bg, 1.0f, b->borderColor);
    } else if (item.kindOrder == 2) {
      const UIText *t = scene.Get<UIText>(item.entity);
      if (!t)
        continue;
      const int fsz = std::clamp(t->fontSize, 8, 128);
      DrawText(t->text.c_str(), static_cast<int>(t->x), static_cast<int>(t->y),
               fsz, t->color);
    }
  }
}

} // namespace engine
