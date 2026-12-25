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

Rectangle HudRenderer::ResolveAnchoredRect(UIAnchor anchor, float offsetX,
                                           float offsetY, float width,
                                           float height, int vpW, int vpH) {
  float ax = 0.0f;
  float ay = 0.0f;
  const float fw = static_cast<float>(vpW);
  const float fh = static_cast<float>(vpH);

  switch (anchor) {
  case UIAnchor::TopLeft:
    ax = 0.0f;
    ay = 0.0f;
    break;
  case UIAnchor::TopCenter:
    ax = (fw - width) * 0.5f;
    ay = 0.0f;
    break;
  case UIAnchor::TopRight:
    ax = fw - width;
    ay = 0.0f;
    break;
  case UIAnchor::CenterLeft:
    ax = 0.0f;
    ay = (fh - height) * 0.5f;
    break;
  case UIAnchor::Center:
    ax = (fw - width) * 0.5f;
    ay = (fh - height) * 0.5f;
    break;
  case UIAnchor::CenterRight:
    ax = fw - width;
    ay = (fh - height) * 0.5f;
    break;
  case UIAnchor::BottomLeft:
    ax = 0.0f;
    ay = fh - height;
    break;
  case UIAnchor::BottomCenter:
    ax = (fw - width) * 0.5f;
    ay = fh - height;
    break;
  case UIAnchor::BottomRight:
    ax = fw - width;
    ay = fh - height;
    break;
  }
  return Rectangle{ax + offsetX, ay + offsetY, width, height};
}

bool HudRenderer::ProjectWorldToScreen(Vector3 worldPos, const Camera3D &cam,
                                       int vpW, int vpH, Vector2 &outScreen) {
  const Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
  const Vector3 toPt = Vector3Subtract(worldPos, cam.position);
  if (Vector3DotProduct(toPt, fwd) <= 0.05f)
    return false;
  outScreen = GetWorldToScreenEx(worldPos, cam, vpW, vpH);
  return true;
}

void HudRenderer::DrawPanel(Rectangle rec, Color bg, Color border,
                            float borderThickness) {
  DrawRectangleRec(rec, bg);
  if (borderThickness > 0.0f) {
    DrawRectangleLinesEx(rec, borderThickness, border);
  }
}

void HudRenderer::DrawBar(Rectangle rec, float ratio01, Color fill, Color bg,
                          Color border) {
  DrawRectangleRec(rec, bg);
  const float r = std::clamp(ratio01, 0.0f, 1.0f);
  if (r > 0.0f) {
    DrawRectangleRec(Rectangle{rec.x, rec.y, rec.width * r, rec.height}, fill);
  }
  if (border.a > 0) {
    DrawRectangleLinesEx(rec, 1.0f, border);
  }
}

bool HudRenderer::DrawButton(Rectangle rec, const char *label, int fontSize,
                             Color bg, Color hoverBg, Color border,
                             Color textCol, Vector2 mousePos,
                             bool mousePressed) {
  const bool hovered = CheckCollisionPointRec(mousePos, rec);
  DrawRectangleRec(rec, hovered ? hoverBg : bg);
  DrawRectangleLinesEx(rec, 1.0f, border);
  if (label && label[0] != '\0') {
    const int tw = MeasureText(label, fontSize);
    const int tx = static_cast<int>(rec.x + (rec.width - tw) * 0.5f);
    const int ty = static_cast<int>(rec.y + (rec.height - fontSize) * 0.5f);
    DrawText(label, tx, ty, fontSize, textCol);
  }
  return hovered && mousePressed;
}

} // namespace engine
