#include "editor_app.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "rlImGui.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace fs = std::filesystem;

namespace editor {

using engine::AssetGuid;
using engine::Entity;
using engine::Phase;
using engine::PhaseName;
using engine::PropInfo;
using engine::PropType;
using engine::TypeInfo;

namespace {

constexpr const char *kPayloadAssetGuid = "ARCANE_ASSET_GUID";
constexpr const char *kPayloadEntity = "ARCANE_ENTITY";

bool ContainsCaseInsensitive(const std::string &haystack,
                             const std::string &needle) {
  if (needle.empty())
    return true;
  auto it = std::search(haystack.begin(), haystack.end(), needle.begin(),
                        needle.end(), [](char a, char b) {
                          return std::tolower(static_cast<unsigned char>(a)) ==
                                 std::tolower(static_cast<unsigned char>(b));
                        });
  return it != haystack.end();
}

std::string LowerExt(const std::string &relPath) {
  std::string e = fs::path(relPath).extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return e;
}

const char *AssetBadge(const std::string &relPath) {
  const std::string e = LowerExt(relPath);
  if (e == ".scene")
    return "[SCN]";
  if (e == ".prefab")
    return "[PFB]";
  if (e == ".glb" || e == ".gltf" || e == ".obj" || e == ".iqm")
    return "[3D]";
  if (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" || e == ".bmp")
    return "[TEX]";
  if (e == ".wav" || e == ".ogg" || e == ".mp3" || e == ".flac")
    return "[AUD]";
  if (e == ".ttf" || e == ".otf")
    return "[FNT]";
  if (e == ".fs" || e == ".vs" || e == ".glsl")
    return "[SHD]";
  return "[---]";
}

bool IsInsideAnyBundle(const std::string &pathOrDir,
                       const std::vector<std::string> &bundleDirs) {
  for (const std::string &b : bundleDirs) {
    if (pathOrDir == b)
      return true;
    if (pathOrDir.size() > b.size() && pathOrDir.compare(0, b.size(), b) == 0 &&
        pathOrDir[b.size()] == '/') {
      return true;
    }
  }
  return false;
}

} // namespace

// ------------------------------------------------------------------ layout /
// menu / atalhos

void EditorApp::DrawDockspace() {
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const ImGuiID dockId =
      ImGui::DockSpaceOverViewport(0, vp, ImGuiDockNodeFlags_None);

  if (!dockBuilt_ || resetLayout_) {
    dockBuilt_ = true;
    const bool hadLayout = !resetLayout_ &&
                           ImGui::DockBuilderGetNode(dockId) != nullptr &&
                           ImGui::DockBuilderGetNode(dockId)->IsSplitNode();
    resetLayout_ = false;
    if (!hadLayout) {
      ImGui::DockBuilderRemoveNode(dockId);
      ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
      ImGui::DockBuilderSetNodePos(dockId, vp->WorkPos);
      ImGui::DockBuilderSetNodeSize(dockId, vp->WorkSize);

      ImGuiID mainId = dockId;
      ImGuiID leftId = 0;
      ImGuiID rightId = 0;
      ImGuiID bottomId = 0;

      ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Left, 0.20f, &leftId,
                                  &mainId);
      ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Right, 0.26f, &rightId,
                                  &mainId);
      ImGui::DockBuilderSplitNode(mainId, ImGuiDir_Down, 0.28f, &bottomId,
                                  &mainId);

      ImGui::DockBuilderDockWindow("Hierarquia", leftId);
      ImGui::DockBuilderDockWindow("Inspector", rightId);
      ImGui::DockBuilderDockWindow("Preview", rightId);
      ImGui::DockBuilderDockWindow("Assets", bottomId);
      ImGui::DockBuilderDockWindow("Profiler", bottomId);
      ImGui::DockBuilderDockWindow("Viewport", mainId);
      ImGui::DockBuilderFinish(dockId);
    }
  }
}

void EditorApp::DrawMenuBar(engine::EngineContext &ctx) {
  if (!ImGui::BeginMainMenuBar())
    return;

  const bool playing = (mode_ == EditorMode::Playing);

  if (ImGui::BeginMenu("Arquivo")) {
    if (ImGui::MenuItem("Nova Cena", "Ctrl+N", false, !playing))
      NewScene();
    if (ImGui::MenuItem("Salvar", "Ctrl+S", false, !playing))
      SaveCurrentOrAskPath();
    if (ImGui::MenuItem("Salvar Como...", "Ctrl+Shift+S", false, !playing))
      openSaveAs_ = true;
    ImGui::Separator();
    if (ImGui::MenuItem("Importar Assets...", nullptr, false,
                        !playing && !importFuture_.valid()))
      OpenImportDialog();
    ImGui::Separator();
    if (ImGui::MenuItem("Sair", "Alt+F4"))
      ctx.RequestQuit();
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Editar")) {
    if (ImGui::MenuItem("Desfazer", "Ctrl+Z", false,
                        !playing && undo_.CanUndo()))
      DoUndo();
    if (ImGui::MenuItem("Refazer", "Ctrl+Y", false,
                        !playing && undo_.CanRedo()))
      DoRedo();
    ImGui::Separator();
    if (ImGui::MenuItem("Criar Entidade"))
      CreateEntity("Entidade");
    const bool hasSel = selected_.IsValid() && scene_.IsAlive(selected_);
    if (ImGui::MenuItem("Criar Filho", nullptr, false, hasSel))
      CreateEntity("Filho", selected_);
    if (ImGui::MenuItem("Duplicar", "Ctrl+D", false, hasSel))
      DuplicateSelected();
    if (ImGui::MenuItem("Deletar Selecionada", "Del", false, hasSel))
      DeleteSelected();
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Visualizar")) {
    if (ImGui::MenuItem("Grade 3D", nullptr, &showGrid_))
      viewportDirty_ = true;
    if (ImGui::MenuItem("Snap de Gizmo", nullptr, &gizmo_.snapEnabled)) {
    }
    if (ImGui::MenuItem("Forçar Redesenho do Viewport"))
      viewportDirty_ = true;
    ImGui::Separator();
    if (ImGui::MenuItem("Resetar Layout"))
      resetLayout_ = true;
    ImGui::EndMenu();
  }

  if (!statusMsg_.empty() && GetTime() < statusUntil_) {
    const float textW = ImGui::CalcTextSize(statusMsg_.c_str()).x;
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail > textW + 16.0f) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - textW - 8.0f);
      ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.40f, 1.0f), "%s",
                         statusMsg_.c_str());
    }
  }

  ImGui::EndMainMenuBar();
}

void EditorApp::DrawShortcuts() {
  if (vpLooking_)
    return;
  ImGuiIO &io = ImGui::GetIO();
  if (io.WantTextInput || ImGui::IsAnyItemActive())
    return;

  const bool ctrl = io.KeyCtrl;
  const bool shift = io.KeyShift;

  if (ctrl && !shift && ImGui::IsKeyPressed(ImGuiKey_Z, false))
    DoUndo();
  else if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_Y, false) ||
                    (shift && ImGui::IsKeyPressed(ImGuiKey_Z, false))))
    DoRedo();
  else if (ctrl && !shift && ImGui::IsKeyPressed(ImGuiKey_S, false))
    SaveCurrentOrAskPath();
  else if (ctrl && shift && ImGui::IsKeyPressed(ImGuiKey_S, false))
    openSaveAs_ = true;
  else if (ctrl && !shift && ImGui::IsKeyPressed(ImGuiKey_N, false))
    NewScene();
  else if (ctrl && !shift && ImGui::IsKeyPressed(ImGuiKey_D, false))
    DuplicateSelected();
  else if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
    DeleteSelected();
  else if (!ctrl && mode_ == EditorMode::Editing) {
    if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
      gizmo_.mode = GizmoMode::Translate;
      viewportDirty_ = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
      gizmo_.mode = GizmoMode::Rotate;
      viewportDirty_ = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
      gizmo_.mode = GizmoMode::Scale;
      viewportDirty_ = true;
    }
  }
}

// ------------------------------------------------------------------ viewport +
// toolbar + gizmo

void EditorApp::DrawViewportPanel(engine::EngineContext &ctx) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  const bool open = ImGui::Begin("Viewport", nullptr,
                                 ImGuiWindowFlags_NoScrollbar |
                                     ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();

  vpHovered_ = false;
  if (open) {
    // Barra de ferramentas compacta: Gizmos + Snap + Play-in-Editor
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 4));
    if (ImGui::BeginChild("vp_toolbar", ImVec2(0, 30), false,
                          ImGuiWindowFlags_NoScrollbar)) {
      ImGui::SetCursorPos(ImVec2(6, 4));

      auto modeBtn = [&](const char *lbl, GizmoMode m) {
        const bool active = (gizmo_.mode == m);
        if (active)
          ImGui::PushStyleColor(ImGuiCol_Button,
                                ImVec4(0.28f, 0.52f, 0.85f, 1.0f));
        if (ImGui::SmallButton(lbl)) {
          gizmo_.mode = m;
          viewportDirty_ = true;
        }
        if (active)
          ImGui::PopStyleColor();
      };

      ImGui::BeginDisabled(mode_ == EditorMode::Playing);
      modeBtn("Mover (W)", GizmoMode::Translate);
      ImGui::SameLine();
      modeBtn("Girar (E)", GizmoMode::Rotate);
      ImGui::SameLine();
      modeBtn("Escalar (R)", GizmoMode::Scale);
      ImGui::SameLine();
      ImGui::Checkbox("Snap", &gizmo_.snapEnabled);
      ImGui::SameLine();
      if (ImGui::Checkbox("Anim", &animPreviewEnabled_))
        viewportDirty_ = true;
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Rodar preview de animações no modo Editing");
      ImGui::EndDisabled();

      ImGui::SameLine(0.0f, 20.0f);
      if (mode_ == EditorMode::Editing) {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.18f, 0.55f, 0.28f, 1.0f));
        if (ImGui::SmallButton("Play"))
          StartPlay();
        ImGui::PopStyleColor();
      } else {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(0.75f, 0.22f, 0.22f, 1.0f));
        if (ImGui::SmallButton("Stop"))
          StopPlay();
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton(ctx.time.paused ? "Retomar" : "Pausar")) {
          ctx.time.paused = !ctx.time.paused;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!ctx.time.paused);
        if (ImGui::SmallButton("Step"))
          ctx.time.RequestStep();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Ticks: %llu",
                            static_cast<unsigned long long>(playFixedTicks_));
      }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    EnsureViewportSize(static_cast<int>(avail.x), static_cast<int>(avail.y));

    const ImVec2 imageOrigin = ImGui::GetCursorScreenPos();
    if (viewportRt_.id != 0) {
      rlImGuiImageRenderTexture(&viewportRt_);
      vpHovered_ = ImGui::IsItemHovered();

      const ImVec2 mouse = ImGui::GetMousePos();
      const Vector2 localMouse{mouse.x - imageOrigin.x,
                               mouse.y - imageOrigin.y};

      // Interação do Gizmo 3D (antes do picking, para clicar num eixo não
      // desmarcar a entidade)
      bool gizmoConsumed = false;
      if (mode_ == EditorMode::Editing && !vpLooking_ && selected_.IsValid() &&
          scene_.IsAlive(selected_)) {
        engine::BoneAttachment *ba =
            scene_.Get<engine::BoneAttachment>(selected_);
        Matrix boneLocal = MatrixIdentity();
        const bool hasActiveBone =
            ba &&
            TryGetEntityBoneMatrix(ba->targetEntity, ba->boneName, boneLocal);
        const bool lmbPressed =
            vpHovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        const bool lmbDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);

        if (hasActiveBone) {
          engine::Transform3D offsetT{ba->offsetPos, ba->offsetRotDeg,
                                      ba->offsetScale};
          const Matrix boneWorld = MatrixMultiply(
              boneLocal, ResolveEntityWorldMatrix(ba->targetEntity));
          const GizmoResult gr = gizmo_.Update(
              camera_, vpW_, vpH_, localMouse, lmbPressed, lmbDown,
              ImGui::GetIO().KeyCtrl, offsetT, boneWorld);
          gizmoConsumed = gr.hovered || gr.active;
          if (gizmo_.HoveredAxis() != lastGizmoHover_) {
            lastGizmoHover_ = gizmo_.HoveredAxis();
            viewportDirty_ = true;
          }
          if (gr.changed) {
            ba->offsetPos = offsetT.position;
            ba->offsetRotDeg = offsetT.rotationDeg;
            ba->offsetScale = offsetT.scale;
            sceneDirty_ = true;
            viewportDirty_ = true;
          }
          if (gr.finished)
            CommitEdit();
        } else if (engine::Transform3D *t =
                       scene_.Get<engine::Transform3D>(selected_)) {
          const Entity parent = scene_.Parent(selected_);
          const Matrix parentWorld = parent.IsValid()
                                         ? ResolveEntityWorldMatrix(parent)
                                         : MatrixIdentity();
          const GizmoResult gr =
              gizmo_.Update(camera_, vpW_, vpH_, localMouse, lmbPressed,
                            lmbDown, ImGui::GetIO().KeyCtrl, *t, parentWorld);
          gizmoConsumed = gr.hovered || gr.active;
          if (gizmo_.HoveredAxis() != lastGizmoHover_) {
            lastGizmoHover_ = gizmo_.HoveredAxis();
            viewportDirty_ = true;
          }
          if (gr.changed) {
            sceneDirty_ = true;
            viewportDirty_ = true;
          }
          if (gr.finished)
            CommitEdit();
        }
      } else if (lastGizmoHover_ != -1) {
        lastGizmoHover_ = -1;
        gizmo_.Cancel();
      }

      if (vpHovered_ && !vpLooking_ && !gizmoConsumed &&
          ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        PickAt(localMouse.x, localMouse.y);
      }

      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
          if (payload->DataSize == sizeof(uint64_t)) {
            const AssetGuid guid{*static_cast<const uint64_t *>(payload->Data)};
            const auto *entry = db_.Find(guid);
            if (entry) {
              if (IsModelPath(entry->relPath))
                InstantiateModel(guid);
              else if (LowerExt(entry->relPath) == ".prefab")
                InstantiatePrefabAsset(guid, Entity{}, true);
            }
          }
        }
        ImGui::EndDragDropTarget();
      }
    }

    ImGui::SetCursorScreenPos(
        ImVec2(imageOrigin.x + 8.0f, imageOrigin.y + 6.0f));
    ImGui::TextColored(
        ImVec4(0.85f, 0.85f, 0.90f, 0.75f),
        "RMB + WASD/QE: câmera | Scroll: zoom | W/E/R: gizmo | Ctrl: snap");
  }
  ImGui::End();
}

// ------------------------------------------------------------------ hierarquia
// em árvore

void EditorApp::DrawEntityNode(Entity e) {
  const bool hasKids = scene_.HasChildren(e);
  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                             ImGuiTreeNodeFlags_SpanAvailWidth |
                             ImGuiTreeNodeFlags_DefaultOpen;
  if (!hasKids)
    flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
  if (e == selected_)
    flags |= ImGuiTreeNodeFlags_Selected;

  const std::string &name = scene_.Name(e);
  char label[160];
  std::snprintf(label, sizeof(label), "%s##e%u_%u",
                name.empty() ? "(sem nome)" : name.c_str(), e.index,
                e.generation);

  const bool open = ImGui::TreeNodeEx(label, flags);
  if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
    selected_ = e;
    viewportDirty_ = true;
  }

  if (ImGui::BeginPopupContextItem()) {
    selected_ = e;
    if (ImGui::MenuItem("Criar Filho"))
      CreateEntity("Filho", e);
    if (ImGui::MenuItem("Duplicar"))
      DuplicateSelected();
    if (ImGui::MenuItem("Salvar como Prefab...", nullptr, false,
                        mode_ == EditorMode::Editing)) {
      savePrefabEntity_ = e;
      const std::string base = name.empty() ? "prefab" : name;
      savePrefabPath_ = "prefabs/" + base + ".prefab";
      openSavePrefab_ = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Deletar"))
      DeleteSelected();
    ImGui::EndPopup();
  }

  // Drag-and-drop para reparenting e instanciação de prefabs como filhos
  if (ImGui::BeginDragDropSource()) {
    ImGui::SetDragDropPayload(kPayloadEntity, &e, sizeof(Entity));
    ImGui::Text("%s", name.empty() ? "(sem nome)" : name.c_str());
    ImGui::EndDragDropSource();
  }
  if (ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *p = ImGui::AcceptDragDropPayload(kPayloadEntity)) {
      if (p->DataSize == sizeof(Entity)) {
        const Entity dragged = *static_cast<const Entity *>(p->Data);
        if (scene_.SetParent(dragged, e))
          CommitEdit();
      }
    }
    if (const ImGuiPayload *p =
            ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
      if (p->DataSize == sizeof(uint64_t)) {
        const AssetGuid guid{*static_cast<const uint64_t *>(p->Data)};
        const auto *entry = db_.Find(guid);
        if (entry && LowerExt(entry->relPath) == ".prefab") {
          InstantiatePrefabAsset(guid, e, false);
        }
      }
    }
    ImGui::EndDragDropTarget();
  }

  if (hasKids && open) {
    // Coleta filhos antes de iterar caso o drag-and-drop mude a árvore durante
    // o desenho
    std::vector<Entity> kids;
    scene_.ForEachChild(e, [&](Entity c) { kids.push_back(c); });
    for (Entity c : kids)
      DrawEntityNode(c);
    ImGui::TreePop();
  }
}

void EditorApp::DrawHierarchy() {
  if (!ImGui::Begin("Hierarquia")) {
    ImGui::End();
    return;
  }

  if (ImGui::Button("+ Entidade"))
    CreateEntity("Entidade");
  ImGui::SameLine();
  const bool hasSel = selected_.IsValid() && scene_.IsAlive(selected_);
  ImGui::BeginDisabled(!hasSel);
  if (ImGui::Button("+ Filho"))
    CreateEntity("Filho", selected_);
  ImGui::SameLine();
  if (ImGui::Button("Del"))
    DeleteSelected();
  ImGui::EndDisabled();
  ImGui::Separator();

  std::vector<Entity> roots;
  scene_.ForEachRoot([&](Entity e) { roots.push_back(e); });
  for (Entity r : roots)
    DrawEntityNode(r);

  // Área vazia abaixo da árvore funciona como alvo para desanexar para a raiz
  const ImVec2 rem = ImGui::GetContentRegionAvail();
  if (rem.y > 24.0f) {
    ImGui::InvisibleButton("##hier_root_drop", ImVec2(-1.0f, rem.y));
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *p =
              ImGui::AcceptDragDropPayload(kPayloadEntity)) {
        if (p->DataSize == sizeof(Entity)) {
          const Entity dragged = *static_cast<const Entity *>(p->Data);
          if (scene_.SetParent(dragged, Entity{}))
            CommitEdit();
        }
      }
      ImGui::EndDragDropTarget();
    }
  }

  if (ImGui::BeginPopupContextWindow("hier_ctx",
                                     ImGuiPopupFlags_NoOpenOverItems |
                                         ImGuiPopupFlags_MouseButtonRight)) {
    if (ImGui::MenuItem("Nova Entidade"))
      CreateEntity("Entidade");
    ImGui::EndPopup();
  }

  ImGui::End();
}

// ------------------------------------------------------------------ inspector
// (reflexão)

void EditorApp::DrawProperty(const PropInfo &p, void *data) {
  ImGui::PushID(p.name.c_str());
  const bool hasRange = p.max > p.min;
  bool changed = false;

  switch (p.type) {
  case PropType::Bool: {
    changed = ImGui::Checkbox(p.name.c_str(), &p.As<bool>(data));
    break;
  }
  case PropType::Int: {
    int &v = p.As<int>(data);
    if (inspectorDirectInput_) {
      changed = ImGui::InputInt(p.name.c_str(), &v);
      if (changed && hasRange)
        v = std::clamp(v, static_cast<int>(p.min), static_cast<int>(p.max));
    } else {
      changed = hasRange ? ImGui::SliderInt(p.name.c_str(), &v,
                                            static_cast<int>(p.min),
                                            static_cast<int>(p.max))
                         : ImGui::DragInt(p.name.c_str(), &v);
    }
    break;
  }
  case PropType::Float: {
    float &v = p.As<float>(data);
    if (inspectorDirectInput_) {
      changed = ImGui::InputFloat(p.name.c_str(), &v, 0.0f, 0.0f, "%.3f");
      if (changed && hasRange)
        v = std::clamp(v, p.min, p.max);
    } else {
      changed = hasRange ? ImGui::SliderFloat(p.name.c_str(), &v, p.min, p.max)
                         : ImGui::DragFloat(p.name.c_str(), &v, 0.05f);
    }
    break;
  }
  case PropType::Vec3: {
    Vector3 &v = p.As<Vector3>(data);
    float arr[3] = {v.x, v.y, v.z};
    const bool edited = inspectorDirectInput_
                            ? ImGui::InputFloat3(p.name.c_str(), arr, "%.3f")
                            : ImGui::DragFloat3(p.name.c_str(), arr, 0.05f);
    if (edited) {
      v = Vector3{arr[0], arr[1], arr[2]};
      changed = true;
    }
    break;
  }
  case PropType::Color: {
    ::Color &c = p.As<::Color>(data);
    float rgba[4] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
    if (ImGui::ColorEdit4(p.name.c_str(), rgba)) {
      auto toByte = [](float x) -> unsigned char {
        return static_cast<unsigned char>(
            std::clamp(std::lround(x * 255.0f), 0l, 255l));
      };
      c = ::Color{toByte(rgba[0]), toByte(rgba[1]), toByte(rgba[2]),
                  toByte(rgba[3])};
      changed = true;
    }
    break;
  }
  case PropType::String: {
    changed = ImGui::InputText(p.name.c_str(), &p.As<std::string>(data));
    break;
  }
  case PropType::Asset: {
    AssetGuid &g = p.As<AssetGuid>(data);
    const auto *cur = g.IsValid() ? db_.Find(g) : nullptr;
    const std::string preview =
        cur ? cur->relPath
            : (g.IsValid() ? "(ausente: " + g.ToString() + ")" : "(nenhum)");

    if (ImGui::BeginCombo(p.name.c_str(), preview.c_str())) {
      if (ImGui::Selectable("(nenhum)", !g.IsValid())) {
        g = AssetGuid{};
        changed = true;
      }
      for (const auto &entry : db_.Entries()) {
        // Oculta texturas/arquivos internos de pacotes .gltf (incluindo
        // subpastas) quando Deps está desligado
        if (!showAssetDeps_) {
          const std::string ext = LowerExt(entry.relPath);
          if (ext != ".gltf") {
            const std::string dir =
                fs::path(entry.relPath).parent_path().generic_string();
            if (IsInsideAnyBundle(dir, gltfBundleDirs_))
              continue;
          }
        }
        const bool sel = (entry.guid == g);
        if (ImGui::Selectable(entry.relPath.c_str(), sel)) {
          g = entry.guid;
          changed = true;
        }
      }
      ImGui::EndCombo();
    }

    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
        if (payload->DataSize == sizeof(uint64_t)) {
          g = AssetGuid{*static_cast<const uint64_t *>(payload->Data)};
          changed = true;
        }
      }
      ImGui::EndDragDropTarget();
    }
    break;
  }
  case PropType::EntityRef: {
    Entity &ref = p.As<Entity>(data);
    std::string previewLabel = "(nenhuma)";
    if (ref.IsValid()) {
      if (scene_.IsAlive(ref)) {
        const std::string &rn = scene_.Name(ref);
        previewLabel =
            (rn.empty() ? "(sem nome)" : rn) + " #" + std::to_string(ref.index);
      } else {
        previewLabel = "(inválida)";
      }
    }

    if (ImGui::BeginCombo(p.name.c_str(), previewLabel.c_str())) {
      if (ImGui::Selectable("(nenhuma)", !ref.IsValid())) {
        ref = Entity{};
        changed = true;
      }
      scene_.ForEachEntity([&](Entity cand) {
        const std::string &cn = scene_.Name(cand);
        char itemLbl[160];
        std::snprintf(itemLbl, sizeof(itemLbl), "%s #%u##ref_%u_%u",
                      cn.empty() ? "(sem nome)" : cn.c_str(), cand.index,
                      cand.index, cand.generation);
        const bool isSel = (cand == ref);
        if (ImGui::Selectable(itemLbl, isSel)) {
          ref = cand;
          changed = true;
        }
      });
      ImGui::EndCombo();
    }

    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload(kPayloadEntity)) {
        if (payload->DataSize == sizeof(Entity)) {
          const Entity dropped = *static_cast<const Entity *>(payload->Data);
          if (scene_.IsAlive(dropped)) {
            ref = dropped;
            changed = true;
          }
        }
      }
      ImGui::EndDragDropTarget();
    }
    break;
  }
  }

  AfterWidget(changed);
  ImGui::PopID();
}

void EditorApp::DrawAnimatorInspector(Entity e, engine::Animator &anim) {
  const TypeInfo *ti = types_.Find("Animator");
  if (!ti)
    return;

  // 1. Campo animationSet (opcional; se vazio usa o próprio modelo da entidade)
  for (const PropInfo &p : ti->props) {
    if (p.name == "animationSet") {
      DrawProperty(p, &anim);
      break;
    }
  }

  // 2. Dropdown de clips disponíveis
  const AssetGuid setGuid = ResolveAnimSetGuid(e, anim);
  const AnimSetCache *set = GetOrLoadAnimSet(setGuid);

  bool changed = false;
  const std::string clipPreview =
      !anim.currentClip.empty()
          ? anim.currentClip
          : (set && !set->clipNames.empty() ? set->clipNames[0]
                                            : "(sem clips)");
  if (ImGui::BeginCombo("currentClip", clipPreview.c_str())) {
    if (set) {
      for (const std::string &cn : set->clipNames) {
        const bool sel = (anim.currentClip == cn) ||
                         (anim.currentClip.empty() && cn == set->clipNames[0]);
        if (ImGui::Selectable(cn.c_str(), sel)) {
          anim.currentClip = cn;
          anim.timeSec = 0.0f;
          changed = true;
        }
      }
    } else {
      ImGui::TextDisabled("Nenhum clip encontrado no asset.");
    }
    ImGui::EndCombo();
  }
  AfterWidget(changed);

  // 3. Controles de reprodução + Timeline Scrubber
  if (set) {
    if (const ModelAnimation *clip = FindClipInSet(*set, anim.currentClip)) {
      const float duration =
          (clip->frameCount > 1)
              ? static_cast<float>(clip->frameCount - 1) / kAnimFps
              : 0.0f;
      const int curFrame = ComputeAnimFrame(anim, *clip);

      if (ImGui::SmallButton(anim.playing ? "Pausar##anim" : "Tocar##anim")) {
        anim.playing = !anim.playing;
        viewportDirty_ = true;
      }
      ImGui::SameLine();
      ImGui::TextDisabled("Frame %d / %d (%.2fs)", curFrame,
                          std::max(0, clip->frameCount - 1), duration);

      if (duration > 0.0f) {
        float t = anim.timeSec;
        if (ImGui::SliderFloat("Timeline", &t, 0.0f, duration, "%.2fs")) {
          anim.timeSec = t;
          anim.playing =
              false; // pausa ao arrastar o scrubber para inspeção precisa
          viewportDirty_ = true;
        }
      }
    }
  }

  // 4. Demais propriedades (speed, loop)
  for (const PropInfo &p : ti->props) {
    if (p.name == "speed" || p.name == "loop") {
      DrawProperty(p, &anim);
    }
  }
}

void EditorApp::DrawBoneAttachmentInspector(engine::BoneAttachment &ba) {
  const TypeInfo *ti = types_.Find("BoneAttachment");
  if (!ti)
    return;

  // 1. targetEntity (combo + drag-and-drop da Hierarquia)
  for (const PropInfo &p : ti->props) {
    if (p.name == "targetEntity") {
      DrawProperty(p, &ba);
      break;
    }
  }

  // 2. Dropdown com os ossos reais do modelo de targetEntity
  const ModelInfo *targetModel =
      (ba.targetEntity.IsValid() && scene_.IsAlive(ba.targetEntity))
          ? GetModelInfo(EntityRenderModelGuid(ba.targetEntity))
          : nullptr;
  bool changed = false;
  const std::string bonePreview =
      ba.boneName.empty() ? "(selecionar osso)" : ba.boneName;
  if (ImGui::BeginCombo("boneName", bonePreview.c_str())) {
    if (ImGui::Selectable("(nenhum)", ba.boneName.empty())) {
      ba.boneName.clear();
      changed = true;
    }
    if (targetModel && !targetModel->boneNames.empty()) {
      for (const std::string &bn : targetModel->boneNames) {
        const bool sel = (ba.boneName == bn);
        if (ImGui::Selectable(bn.c_str(), sel)) {
          ba.boneName = bn;
          changed = true;
        }
      }
    } else {
      ImGui::TextDisabled("Alvo sem esqueleto/ossos carregados.");
    }
    ImGui::EndCombo();
  }
  AfterWidget(changed);

  // 3. Offsets (posição, rotação, escala)
  for (const PropInfo &p : ti->props) {
    if (p.name == "offsetPos" || p.name == "offsetRotDeg" ||
        p.name == "offsetScale") {
      DrawProperty(p, &ba);
    }
  }
}

void EditorApp::DrawInspector() {
  if (!ImGui::Begin("Inspector")) {
    ImGui::End();
    return;
  }

  if (!selected_.IsValid() || !scene_.IsAlive(selected_)) {
    ImGui::TextDisabled("Nenhuma entidade selecionada.");
    ImGui::End();
    return;
  }

  std::string name = scene_.Name(selected_);
  if (ImGui::InputText("Nome", &name)) {
    scene_.SetName(selected_, std::move(name));
    AfterWidget(true);
  }
  const Entity parent = scene_.Parent(selected_);
  ImGui::TextDisabled(
      "Handle #%u (gen %u) | Pai: %s", selected_.index, selected_.generation,
      parent.IsValid() ? scene_.Name(parent).c_str() : "(raiz)");

  ImGui::Checkbox("Digitação direta nos campos numéricos",
                  &inspectorDirectInput_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Ligado: clique simples digita direto. Desligado: "
                      "arraste com o mouse ou dê duplo clique / Ctrl+Clique.");
  }
  ImGui::Separator();

  if (const auto *pi = scene_.Get<engine::PrefabInstance>(selected_)) {
    const auto *entry = pi->prefab.IsValid() ? db_.Find(pi->prefab) : nullptr;
    ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Prefab: %s",
                       entry ? entry->relPath.c_str() : "(ausente)");
    ImGui::BeginDisabled(mode_ == EditorMode::Playing || !entry);
    if (ImGui::SmallButton("Aplicar ao Prefab") && entry) {
      SaveEntityAsPrefab(selected_, assetsRoot_ / entry->relPath);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("Desvincular")) {
      scene_.Remove<engine::PrefabInstance>(selected_);
      CommitEdit();
    }
    ImGui::Separator();
  }

  for (size_t i = 0; i < types_.Count(); ++i) {
    const TypeInfo &ti = types_.At(i);
    void *comp = ti.get(scene_, selected_);
    if (!comp)
      continue;

    ImGui::PushID(ti.name.c_str());
    bool keep = true;
    const bool expanded = ImGui::CollapsingHeader(
        ti.name.c_str(), &keep, ImGuiTreeNodeFlags_DefaultOpen);
    if (!keep) {
      ti.remove(scene_, selected_);
      CommitEdit();
      ImGui::PopID();
      continue;
    }
    if (expanded) {
      if (ti.name == "Transform") {
        const auto *ba = scene_.Get<engine::BoneAttachment>(selected_);
        const bool lockedByBone = ba && ba->targetEntity.IsValid() &&
                                  scene_.IsAlive(ba->targetEntity) &&
                                  !ba->boneName.empty();
        if (lockedByBone) {
          ImGui::TextColored(
              ImVec4(0.95f, 0.78f, 0.30f, 1.0f),
              "Controlado por BoneAttachment (use offsets ou Gizmo 3D)");
        }
        ImGui::BeginDisabled(lockedByBone);
        for (const PropInfo &p : ti.props)
          DrawProperty(p, comp);
        ImGui::EndDisabled();
      } else if (ti.name == "Animator") {
        DrawAnimatorInspector(selected_,
                              *static_cast<engine::Animator *>(comp));
      } else if (ti.name == "BoneAttachment") {
        DrawBoneAttachmentInspector(
            *static_cast<engine::BoneAttachment *>(comp));
      } else if (ti.name == "SkinnedMeshRenderer") {
        auto *smr = static_cast<engine::SkinnedMeshRenderer *>(comp);
        for (const PropInfo &p : ti.props) {
          if (p.name != "hiddenMeshMask")
            DrawProperty(p, comp);
        }
        if (const ModelInfo *mi = GetModelInfo(smr->model);
            mi && mi->meshCount > 1) {
          if (ImGui::TreeNode("Submeshes Visíveis (Body Masking)")) {
            const int count = std::min(mi->meshCount, 32);
            for (int m = 0; m < count; ++m) {
              bool vis = ((static_cast<uint32_t>(smr->hiddenMeshMask) >> m) &
                          1u) == 0u;
              char lbl[48];
              std::snprintf(lbl, sizeof(lbl), "Submesh %d", m);
              if (ImGui::Checkbox(lbl, &vis)) {
                if (vis)
                  smr->hiddenMeshMask &= ~(1 << m);
                else
                  smr->hiddenMeshMask |= (1 << m);
                AfterWidget(true);
              }
            }
            ImGui::TreePop();
          }
        }
      } else {
        for (const PropInfo &p : ti.props)
          DrawProperty(p, comp);
      }
    }
    ImGui::PopID();
  }

  ImGui::Separator();
  if (ImGui::Button("+ Adicionar Componente"))
    ImGui::OpenPopup("add_comp_popup");
  if (ImGui::BeginPopup("add_comp_popup")) {
    bool anyAvailable = false;
    for (size_t i = 0; i < types_.Count(); ++i) {
      const TypeInfo &ti = types_.At(i);
      if (ti.getConst(scene_, selected_) != nullptr)
        continue;
      anyAvailable = true;
      if (ImGui::MenuItem(ti.name.c_str())) {
        ti.add(scene_, selected_);
        CommitEdit();
      }
    }
    if (!anyAvailable)
      ImGui::TextDisabled("Todos os componentes já foram adicionados.");
    ImGui::EndPopup();
  }

  ImGui::End();
}

// ------------------------------------------------------------------ asset
// browser & preview

void EditorApp::RebuildAssetFilter() {
  gltfBundleDirs_.clear();
  assetFolders_.clear();
  assetFilterIdx_.clear();

  const auto &entries = db_.Entries();

  // 1. Identifica apenas pastas dedicadas a um .gltf (ex: models/Hero/Hero.gltf
  // -> bundle "models/Hero").
  //    Evita engolir pastas genéricas como "models/" caso um .gltf esteja solto
  //    lá dentro.
  for (const auto &e : entries) {
    if (LowerExt(e.relPath) == ".gltf") {
      const fs::path p(e.relPath);
      const fs::path parent = p.parent_path();
      if (!parent.empty() && parent.filename() == p.stem()) {
        gltfBundleDirs_.push_back(parent.generic_string());
      }
    }
  }
  std::sort(gltfBundleDirs_.begin(), gltfBundleDirs_.end());
  gltfBundleDirs_.erase(
      std::unique(gltfBundleDirs_.begin(), gltfBundleDirs_.end()),
      gltfBundleDirs_.end());

  // 2. Coleta pastas reais em assets/ (incluindo pastas vazias criadas pelo
  // usuário).
  std::error_code ec;
  if (fs::is_directory(assetsRoot_, ec)) {
    for (fs::recursive_directory_iterator it(assetsRoot_, ec), end;
         !ec && it != end; it.increment(ec)) {
      if (!it->is_directory(ec))
        continue;
      const std::string rel =
          fs::relative(it->path(), assetsRoot_, ec).generic_string();
      if (ec || rel.empty() || rel[0] == '.')
        continue;
      // Oculta pastas de bundle .gltf e suas subpastas internas (ex:
      // Hero/textures) quando Deps está desligado.
      if (!showAssetDeps_ && IsInsideAnyBundle(rel, gltfBundleDirs_))
        continue;
      assetFolders_.push_back(rel);
    }
  }
  std::sort(assetFolders_.begin(), assetFolders_.end());

  // Se a pasta selecionada deixou de existir, volta para a raiz.
  if (!currentFolder_.empty() &&
      !std::binary_search(assetFolders_.begin(), assetFolders_.end(),
                          currentFolder_)) {
    currentFolder_.clear();
  }

  // 3. Filtra assets visíveis (por busca global se houver texto, ou pela pasta
  // atual).
  const bool searching = !assetFilter_.empty();
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto &e = entries[i];
    const std::string ext = LowerExt(e.relPath);
    const std::string dir = fs::path(e.relPath).parent_path().generic_string();
    const bool inBundle =
        !dir.empty() && IsInsideAnyBundle(dir, gltfBundleDirs_);

    // Oculta texturas/arquivos auxiliares dentro de bundles .gltf (inclusive
    // subpastas) quando Deps está desligado.
    if (!showAssetDeps_ && inBundle && ext != ".gltf")
      continue;

    if (searching) {
      if (ContainsCaseInsensitive(e.relPath, assetFilter_))
        assetFilterIdx_.push_back(i);
    } else {
      // Para .gltf em pasta bundle (ex: models/Hero/Hero.gltf), exibe-o
      // diretamente na pasta pai ("models").
      std::string logicalFolder = dir;
      if (!showAssetDeps_ && inBundle && ext == ".gltf" &&
          std::binary_search(gltfBundleDirs_.begin(), gltfBundleDirs_.end(),
                             dir)) {
        logicalFolder = fs::path(dir).parent_path().generic_string();
      }
      if (logicalFolder == currentFolder_) {
        assetFilterIdx_.push_back(i);
      }
    }
  }

  assetFilterApplied_ = assetFilter_;
  assetFilterDirty_ = false;
}

void EditorApp::DrawFolderTreeNode(const std::string &folderRel,
                                   const std::string &label) {
  // Coleta filhos diretos desta pasta
  std::vector<std::string> children;
  const std::string prefix =
      folderRel.empty() ? std::string{} : (folderRel + "/");
  for (const std::string &f : assetFolders_) {
    if (!prefix.empty() && f.rfind(prefix, 0) != 0)
      continue;
    const std::string tail = f.substr(prefix.size());
    if (tail.find('/') == std::string::npos)
      children.push_back(f);
  }

  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                             ImGuiTreeNodeFlags_SpanAvailWidth |
                             ImGuiTreeNodeFlags_DefaultOpen;
  if (children.empty())
    flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
  if (currentFolder_ == folderRel)
    flags |= ImGuiTreeNodeFlags_Selected;

  const std::string idLabel = label + "##dir_" + folderRel;
  const bool open = ImGui::TreeNodeEx(idLabel.c_str(), flags);
  if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
    currentFolder_ = folderRel;
    assetFilterDirty_ = true;
  }

  if (ImGui::BeginPopupContextItem()) {
    if (ImGui::MenuItem("Nova Subpasta...")) {
      currentFolder_ = folderRel;
      newFolderName_.clear();
      openNewFolder_ = true;
    }
    if (!folderRel.empty()) {
      ImGui::BeginDisabled(mode_ == EditorMode::Playing);
      if (ImGui::MenuItem("Renomear Pasta...")) {
        renameIsFolder_ = true;
        renameFolderRel_ = folderRel;
        renameNewName_ = fs::path(folderRel).filename().string();
        openRenameModal_ = true;
      }
      if (ImGui::MenuItem("Deletar Pasta...")) {
        deleteIsFolder_ = true;
        deleteFolderRel_ = folderRel;
        deleteLabel_ = "assets/" + folderRel;
        openDeleteModal_ = true;
      }
      ImGui::EndDisabled();
    }
    ImGui::EndPopup();
  }

  // Arrastar um asset sobre uma pasta move o asset (e seu .meta / bundle .gltf)
  // para ela!
  if (ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *payload =
            ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
      if (payload->DataSize == sizeof(uint64_t)) {
        MoveAssetToFolder(
            AssetGuid{*static_cast<const uint64_t *>(payload->Data)},
            folderRel);
      }
    }
    ImGui::EndDragDropTarget();
  }

  if (!children.empty() && open) {
    for (const std::string &child : children) {
      const std::string childName = fs::path(child).filename().string();
      DrawFolderTreeNode(child, childName);
    }
    ImGui::TreePop();
  }
}

void EditorApp::DrawAssetBrowser(engine::EngineContext &) {
  if (!ImGui::Begin("Assets")) {
    ImGui::End();
    return;
  }

  const bool importing = importFuture_.valid();
  ImGui::BeginDisabled(importing || mode_ == EditorMode::Playing);
  if (ImGui::Button(importing ? "Importando..." : "+ Importar..."))
    OpenImportDialog();
  ImGui::SameLine();
  if (ImGui::Button("+ Pasta")) {
    newFolderName_.clear();
    openNewFolder_ = true;
  }
  ImGui::EndDisabled();

  ImGui::SameLine();
  const bool scanning = dbFuture_.valid();
  ImGui::BeginDisabled(scanning);
  if (ImGui::Button(scanning ? "Escaneando..." : "Re-escanear"))
    StartAssetScan();
  ImGui::EndDisabled();

  ImGui::SameLine();
  ImGui::SetNextItemWidth(200.0f);
  if (ImGui::InputTextWithHint("##asset_filter", "Filtrar assets...",
                               &assetFilter_)) {
    assetFilterDirty_ = true;
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("Deps", &showAssetDeps_)) {
    assetFilterDirty_ = true;
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Mostrar texturas/arquivos auxiliares dentro de pacotes .gltf");
  }

  ImGui::SameLine();
  ImGui::TextDisabled("Pasta: assets/%s", currentFolder_.c_str());
  ImGui::Separator();

  if (assetFilterDirty_ || assetFilterApplied_ != assetFilter_) {
    RebuildAssetFilter();
  }

  // Layout de 2 colunas: árvore de pastas à esquerda, conteúdo à direita
  const float leftW = 190.0f;
  if (ImGui::BeginChild("asset_folders_pane", ImVec2(leftW, 0), true)) {
    DrawFolderTreeNode("", "assets");
  }
  ImGui::EndChild();

  ImGui::SameLine();

  if (ImGui::BeginChild("asset_list_pane", ImVec2(0, 0), false)) {
    // Coleta subpastas diretas da pasta atual quando não há filtro de busca
    // ativo
    std::vector<std::string> directSubfolders;
    if (assetFilter_.empty()) {
      const std::string prefix =
          currentFolder_.empty() ? std::string{} : (currentFolder_ + "/");
      for (const std::string &f : assetFolders_) {
        if (!prefix.empty() && f.rfind(prefix, 0) != 0)
          continue;
        const std::string tail = f.substr(prefix.size());
        if (tail.find('/') == std::string::npos)
          directSubfolders.push_back(f);
      }
    }

    // Entrada ".." para subir um nível (e aceitar drop de assets para a pasta
    // pai)
    if (assetFilter_.empty() && !currentFolder_.empty()) {
      const std::string parentFolder =
          fs::path(currentFolder_).parent_path().generic_string();
      if (ImGui::Selectable("[DIR]  ..", false,
                            ImGuiSelectableFlags_AllowDoubleClick) &&
          ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        currentFolder_ = parentFolder;
        assetFilterDirty_ = true;
      }
      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
          if (payload->DataSize == sizeof(uint64_t)) {
            MoveAssetToFolder(
                AssetGuid{*static_cast<const uint64_t *>(payload->Data)},
                parentFolder);
          }
        }
        ImGui::EndDragDropTarget();
      }
    }

    // Subpastas diretas (duplo clique abre; arrastar asset sobre a pasta move
    // para dentro dela)
    ImGui::PushID("subfolders");
    for (size_t i = 0; i < directSubfolders.size(); ++i) {
      const std::string &sub = directSubfolders[i];
      ImGui::PushID(static_cast<int>(i));
      const std::string label = "[DIR]  " + fs::path(sub).filename().string();
      if (ImGui::Selectable(label.c_str(), false,
                            ImGuiSelectableFlags_AllowDoubleClick) &&
          ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        currentFolder_ = sub;
        assetFilterDirty_ = true;
      }
      if (ImGui::BeginPopupContextItem()) {
        ImGui::BeginDisabled(mode_ == EditorMode::Playing);
        if (ImGui::MenuItem("Renomear Pasta...")) {
          renameIsFolder_ = true;
          renameFolderRel_ = sub;
          renameNewName_ = fs::path(sub).filename().string();
          openRenameModal_ = true;
        }
        if (ImGui::MenuItem("Deletar Pasta...")) {
          deleteIsFolder_ = true;
          deleteFolderRel_ = sub;
          deleteLabel_ = "assets/" + sub;
          openDeleteModal_ = true;
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
      }
      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload *payload =
                ImGui::AcceptDragDropPayload(kPayloadAssetGuid)) {
          if (payload->DataSize == sizeof(uint64_t)) {
            MoveAssetToFolder(
                AssetGuid{*static_cast<const uint64_t *>(payload->Data)}, sub);
          }
        }
        ImGui::EndDragDropTarget();
      }
      ImGui::PopID();
    }
    ImGui::PopID();

    if (directSubfolders.empty() && assetFilterIdx_.empty()) {
      ImGui::TextDisabled(
          assetFilter_.empty()
              ? "Pasta vazia. Clique em '+ Importar...', arraste arquivos para "
                "a janela ou mova assets para cá."
              : "Nenhum asset corresponde ao filtro.");
    } else if (!assetFilterIdx_.empty()) {
      const auto &entries = db_.Entries();
      ImGui::PushID("assets");
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(assetFilterIdx_.size()));
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const auto &e = entries[assetFilterIdx_[static_cast<size_t>(row)]];
          ImGui::PushID(static_cast<int>(row));

          const std::string displayName =
              assetFilter_.empty() ? fs::path(e.relPath).filename().string()
                                   : e.relPath;
          char label[280];
          std::snprintf(label, sizeof(label), "%s  %s", AssetBadge(e.relPath),
                        displayName.c_str());
          const bool isSel = (preview_.guid == e.guid);
          if (ImGui::Selectable(label, isSel,
                                ImGuiSelectableFlags_AllowDoubleClick)) {
            SelectAssetForPreview(e.guid);
          }

          if (ImGui::IsItemHovered() &&
              ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const std::string ext = LowerExt(e.relPath);
            if (ext == ".scene")
              OpenScene(assetsRoot_ / e.relPath);
            else if (ext == ".prefab")
              InstantiatePrefabAsset(e.guid, Entity{}, true);
            else if (IsModelPath(e.relPath))
              InstantiateModel(e.guid);
          }

          if (ImGui::BeginPopupContextItem()) {
            SelectAssetForPreview(e.guid);
            const std::string ext = LowerExt(e.relPath);
            if (ext == ".scene" && ImGui::MenuItem("Abrir Cena"))
              OpenScene(assetsRoot_ / e.relPath);
            if (ext == ".prefab" && ImGui::MenuItem("Instanciar na Cena"))
              InstantiatePrefabAsset(e.guid, Entity{}, true);
            if (IsModelPath(e.relPath) && ImGui::MenuItem("Instanciar na Cena"))
              InstantiateModel(e.guid);
            ImGui::Separator();
            ImGui::BeginDisabled(mode_ == EditorMode::Playing);
            if (ImGui::MenuItem("Renomear...")) {
              renameIsFolder_ = false;
              renameAssetGuid_ = e.guid;
              renameNewName_ = fs::path(e.relPath).stem().string();
              openRenameModal_ = true;
            }
            if (ImGui::MenuItem("Deletar...")) {
              deleteIsFolder_ = false;
              deleteAssetGuid_ = e.guid;
              deleteLabel_ = e.relPath;
              openDeleteModal_ = true;
            }
            ImGui::EndDisabled();
            ImGui::EndPopup();
          }

          if (ImGui::BeginDragDropSource(
                  ImGuiDragDropFlags_SourceAllowNullID)) {
            const uint64_t raw = e.guid.value;
            ImGui::SetDragDropPayload(kPayloadAssetGuid, &raw, sizeof(raw));
            ImGui::Text("%s", displayName.c_str());
            ImGui::EndDragDropSource();
          }

          ImGui::PopID();
        }
      }
      ImGui::PopID();
    }
  }
  ImGui::EndChild();

  ImGui::End();
}

void EditorApp::DrawAssetPreview() {
  if (!ImGui::Begin("Preview")) {
    ImGui::End();
    return;
  }

  if (!preview_.guid.IsValid()) {
    ImGui::TextDisabled(
        "Selecione um asset no painel Assets para inspecionar.");
    ImGui::End();
    return;
  }

  ImGui::TextWrapped("%s", preview_.relPath.c_str());
  ImGui::TextDisabled("GUID: %s", preview_.guid.ToString().c_str());
  ImGui::Separator();

  if (preview_.isModel) {
    if (const ModelInfo *mi = GetModelInfo(preview_.guid)) {
      ImGui::Text("Meshes: %d   |   Materiais: %d", mi->meshCount,
                  mi->materialCount);
      ImGui::Text("Triângulos: %d", mi->triangleCount);
      const Vector3 sz = Vector3Subtract(mi->bounds.max, mi->bounds.min);
      ImGui::Text("Dimensões (m): %.2f x %.2f x %.2f", sz.x, sz.y, sz.z);
      if (ImGui::Button("Instanciar na Cena"))
        InstantiateModel(preview_.guid);

      if (preview_.animCount > 0) {
        ImGui::Separator();
        ImGui::Text("Animações (%d):", preview_.animCount);
        for (const std::string &an : preview_.animNames) {
          ImGui::BulletText("%s", an.c_str());
        }
      }
    } else {
      ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f),
                         "Falha ao carregar modelo.");
    }
  } else if (preview_.isAudio) {
    if (preview_.audioLoaded) {
      const float len = GetMusicTimeLength(preview_.audioStream);
      const float played = GetMusicTimePlayed(preview_.audioStream);
      if (ImGui::Button(preview_.audioPlaying ? "Parar" : "Tocar")) {
        if (preview_.audioPlaying) {
          StopMusicStream(preview_.audioStream);
          preview_.audioPlaying = false;
        } else {
          PlayMusicStream(preview_.audioStream);
          preview_.audioPlaying = true;
        }
      }
      ImGui::SameLine();
      ImGui::Text("%.1fs / %.1fs", played, len);
      if (preview_.audioPlaying && len > 0.0f && played >= len - 0.05f) {
        preview_.audioPlaying = false;
      }
    } else {
      ImGui::TextDisabled("Áudio indisponível para preview.");
    }
  } else if (LowerExt(preview_.relPath) == ".scene") {
    if (ImGui::Button("Abrir Cena"))
      OpenScene(assetsRoot_ / preview_.relPath);
  } else if (LowerExt(preview_.relPath) == ".prefab") {
    if (ImGui::Button("Instanciar Prefab na Cena"))
      InstantiatePrefabAsset(preview_.guid, Entity{}, true);
  } else {
    ImGui::TextDisabled("Sem preview dedicado para este tipo de arquivo.");
  }

  ImGui::End();
}

// ------------------------------------------------------------------ profiler

void EditorApp::DrawProfiler(engine::EngineContext &ctx) {
  if (!ImGui::Begin("Profiler")) {
    ImGui::End();
    return;
  }

  const engine::Profiler &prof = ctx.profiler;
  const engine::FrameSample &last = prof.Last();
  const float cpuMs = std::max(
      0.0f, last.totalMs - last.ms[static_cast<size_t>(Phase::Present)]);

  ImGui::Text("FPS: %d   |   Frame: %.2f ms   |   CPU (sem VSync): %.2f ms",
              ctx.window.GetFPS(), last.totalMs, cpuMs);
  const engine::RenderStats &rs = ctx.renderer.GetLastFrameStats();
  ImGui::Text("Entidades: %zu   |   Malhas visíveis: %u (culled: %u)   |   "
              "Undo: %zu (%zu KB)",
              scene_.Count(), rs.visibleStatic + rs.visibleActors,
              rs.culledByFrustum, undo_.UndoCount(), undo_.Bytes() / 1024);

  std::array<float, engine::Profiler::kHistory> samples{};
  const size_t n = prof.Count();
  float maxMs = 16.67f;
  for (size_t i = 0; i < n; ++i) {
    const auto &s = prof.Get(n - 1 - i);
    const float v =
        std::max(0.0f, s.totalMs - s.ms[static_cast<size_t>(Phase::Present)]);
    samples[i] = v;
    if (v > maxMs)
      maxMs = v;
  }
  ImGui::PlotLines("CPU ms", samples.data(), static_cast<int>(n), 0, nullptr,
                   0.0f, maxMs, ImVec2(-1.0f, 64.0f));

  if (ImGui::BeginTable("phase_tbl", 2,
                        ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
                            ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("Fase");
    ImGui::TableSetupColumn("Tempo (ms)");
    ImGui::TableHeadersRow();
    for (size_t p = 0; p < static_cast<size_t>(Phase::Count); ++p) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(PhaseName(static_cast<Phase>(p)));
      ImGui::TableSetColumnIndex(1);
      ImGui::Text("%.3f", last.ms[p]);
    }
    ImGui::EndTable();
  }

  ImGui::End();
}

// ------------------------------------------------------------------ modais

void EditorApp::DrawModals() {
  if (openSaveAs_) {
    openSaveAs_ = false;
    if (!scenePath_.empty()) {
      std::error_code ec;
      const fs::path rel = fs::relative(scenePath_, assetsRoot_, ec);
      if (!ec && !rel.empty())
        saveAsName_ = rel.generic_string();
    }
    ImGui::OpenPopup("Salvar Cena Como");
  }

  if (ImGui::BeginPopupModal("Salvar Cena Como", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Caminho relativo a assets/:");
    ImGui::SetNextItemWidth(340.0f);
    const bool enter = ImGui::InputText("##save_as_path", &saveAsName_,
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Salvar", ImVec2(120, 0)) || enter) &&
        !saveAsName_.empty()) {
      if (SaveScene(assetsRoot_ / saveAsName_))
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(120, 0)))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  if (openRecovery_) {
    openRecovery_ = false;
    ImGui::OpenPopup("Recuperar Autosave");
  }

  if (ImGui::BeginPopupModal("Recuperar Autosave", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextWrapped("Foi encontrado um autosave mais recente que a última "
                       "versão salva. Deseja restaurá-lo?");
    ImGui::Spacing();
    if (ImGui::Button("Restaurar", ImVec2(120, 0))) {
      OpenScene(recoveryTarget_, true);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Descartar", ImVec2(120, 0))) {
      std::error_code ec;
      fs::remove(recoveryPath_, ec);
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  if (openNewFolder_) {
    openNewFolder_ = false;
    ImGui::OpenPopup("Nova Pasta");
  }

  if (ImGui::BeginPopupModal("Nova Pasta", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Criar dentro de assets/%s", currentFolder_.c_str());
    ImGui::SetNextItemWidth(260.0f);
    const bool enter = ImGui::InputText("##new_folder_name", &newFolderName_,
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Criar", ImVec2(120, 0)) || enter) &&
        !newFolderName_.empty()) {
      if (CreateAssetFolder(currentFolder_, newFolderName_))
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(120, 0)))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  if (openSavePrefab_) {
    openSavePrefab_ = false;
    ImGui::OpenPopup("Salvar Prefab");
  }

  if (ImGui::BeginPopupModal("Salvar Prefab", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Caminho relativo a assets/:");
    ImGui::SetNextItemWidth(340.0f);
    const bool enter = ImGui::InputText("##save_prefab_path", &savePrefabPath_,
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Salvar", ImVec2(120, 0)) || enter) &&
        !savePrefabPath_.empty()) {
      if (SaveEntityAsPrefab(savePrefabEntity_, assetsRoot_ / savePrefabPath_))
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(120, 0)))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  if (openRenameModal_) {
    openRenameModal_ = false;
    ImGui::OpenPopup("Renomear");
  }

  if (ImGui::BeginPopupModal("Renomear", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("%s", renameIsFolder_ ? "Novo nome da pasta:"
                                      : "Novo nome do asset:");
    ImGui::SetNextItemWidth(280.0f);
    const bool enter = ImGui::InputText("##rename_input", &renameNewName_,
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Renomear", ImVec2(120, 0)) || enter) &&
        !renameNewName_.empty()) {
      const bool ok = renameIsFolder_
                          ? RenameAssetFolder(renameFolderRel_, renameNewName_)
                          : RenameAsset(renameAssetGuid_, renameNewName_);
      if (ok)
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(120, 0)))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  if (openDeleteModal_) {
    openDeleteModal_ = false;
    ImGui::OpenPopup("Confirmar Exclusão");
  }

  if (ImGui::BeginPopupModal("Confirmar Exclusão", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextWrapped("Tem certeza que deseja excluir permanentemente '%s'%s?",
                       deleteLabel_.c_str(),
                       deleteIsFolder_ ? " e todo o seu conteúdo" : "");
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 1.0f));
    if (ImGui::Button("Excluir", ImVec2(120, 0))) {
      if (deleteIsFolder_)
        DeleteAssetFolder(deleteFolderRel_);
      else
        DeleteAsset(deleteAssetGuid_);
      ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(120, 0)))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  if (openStartupModal_) {
    openStartupModal_ = false;
    ImGui::OpenPopup("Abrir Cena do Projeto");
  }

  if (ImGui::BeginPopupModal("Abrir Cena do Projeto", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextDisabled("Projeto: %s", projectDir_.string().c_str());
    ImGui::Separator();

    if (dbFuture_.valid()) {
      ImGui::TextDisabled("Escaneando cenas em assets/...");
    } else {
      bool anyScene = false;
      if (ImGui::BeginChild("startup_scenes", ImVec2(380.0f, 180.0f), true)) {
        for (const auto &entry : db_.Entries()) {
          if (LowerExt(entry.relPath) != ".scene")
            continue;
          anyScene = true;
          if (ImGui::Selectable(entry.relPath.c_str(), false)) {
            OpenScene(assetsRoot_ / entry.relPath);
            ImGui::CloseCurrentPopup();
          }
        }
        if (!anyScene) {
          ImGui::TextDisabled("Nenhuma cena (.scene) encontrada em assets/.");
        }
      }
      ImGui::EndChild();
    }

    ImGui::Spacing();
    if (ImGui::Button("Nova Cena Vazia", ImVec2(180.0f, 0.0f))) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

} // namespace editor