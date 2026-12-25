#pragma once

#include "gizmo.h"
#include "undo_stack.h"

#include "engine/assets/asset_database.h"
#include "engine/assets/asset_watcher.h"
#include "engine/core/game_app.h"
#include "engine/scene/behavior.h"
#include "engine/scene/components.h"
#include "engine/scene/scene_serializer.h"
#include "engine/servers/rendering_server.h"
#include "engine/ui/hud_renderer.h"

#include "raylib.h"

#include <filesystem>
#include <future>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

enum class EditorMode : uint8_t { Editing, Playing };

class EditorApp final : public engine::IGameApp {
public:
  explicit EditorApp(std::filesystem::path projectDir);

  bool OnInit(engine::EngineContext &ctx) override;
  void FixedUpdate(engine::EngineContext &ctx, float fixedDt) override;
  void Update(engine::EngineContext &ctx, float dt) override;
  void Render(engine::EngineContext &ctx, float alpha) override;
  void RenderOverlay(engine::EngineContext &ctx) override;
  void OnShutdown(engine::EngineContext &ctx) override;

private:
  struct ModelInfo {
    engine::ModelHandle handle{};
    BoundingBox bounds{};
    float pivotRadius = 1.0f;
    int meshCount = 0;
    int materialCount = 0;
    int triangleCount = 0;
    int boneCount = 0;
    std::vector<std::string> boneNames;
    bool valid = false;
  };

  struct AnimSetCache {
    ModelAnimation *anims = nullptr;
    int count = 0;
    std::vector<std::string> clipNames;
    bool valid = false;
  };

  struct RemappedClipCache {
    ModelAnimation anim{};
    bool valid = false;
  };

  struct OcclusionMaskCacheEntry {
    engine::ModelOcclusionMask mask{};
    std::vector<uint64_t> referencedGuids;
  };

  struct AssetPreviewState {
    engine::AssetGuid guid{};
    std::string relPath;
    bool isModel = false;
    bool isAudio = false;
    int animCount = 0;
    std::vector<std::string> animNames;
    Music audioStream{};
    bool audioLoaded = false;
    bool audioPlaying = false;
  };

  struct ImportResult {
    int imported = 0;
    int skipped = 0;
    int failed = 0;
  };

  // --- documento (editor_app.cpp)
  void NewScene();
  void OpenScene(const std::filesystem::path &absPath,
                 bool fromAutosave = false);
  bool SaveScene(const std::filesystem::path &absPath);
  void SaveCurrentOrAskPath();
  std::filesystem::path AutosavePath() const;
  void AutosaveIfNeeded(bool force);
  void RemoveAutosave();
  void UpdateWindowTitle();

  // --- Play-in-Editor (editor_app.cpp)
  void StartPlay();
  void StopPlay();

  // --- edição / undo (editor_app.cpp)
  EditorState CaptureState() const;
  void RestoreState(EditorState &state, bool markDirty = true);
  int SelectionOrdinal() const;
  engine::Entity EntityFromOrdinal(int ordinal) const;
  void CommitEdit();
  void AfterWidget(bool changed);
  void DoUndo();
  void DoRedo();
  engine::Entity CreateEntity(const std::string &name,
                              engine::Entity parent = {});
  void DeleteSelected();
  void DuplicateSelected();
  engine::Entity InstantiateModel(engine::AssetGuid guid);
  engine::Entity InstantiatePrefabAsset(engine::AssetGuid guid,
                                        engine::Entity parent = {},
                                        bool placeInFrontOfCamera = true);
  bool SaveEntityAsPrefab(engine::Entity root,
                          const std::filesystem::path &absPath);

  // --- assets & hot reload (editor_app.cpp)
  void StartAssetScan();
  void PollAssetScan();
  void PollAssetWatcher();
  void PollDroppedFiles();
  void PollAssetImport();
  void OpenImportDialog();
  void ImportAssetFiles(std::vector<std::filesystem::path> files);
  bool CreateAssetFolder(const std::string &parentRel,
                         const std::string &folderName);
  bool MoveAssetToFolder(engine::AssetGuid guid,
                         const std::string &targetFolderRel);
  bool RenameAsset(engine::AssetGuid guid, const std::string &newName);
  bool DeleteAsset(engine::AssetGuid guid);
  bool RenameAssetFolder(const std::string &folderRel,
                         const std::string &newName);
  bool DeleteAssetFolder(const std::string &folderRel);
  void ReleaseAllModels();
  void ReloadModelByRelPath(const std::string &relPath);
  void EnsureModelsLoaded();
  const ModelInfo *GetModelInfo(engine::AssetGuid guid) const;
  void SelectAssetForPreview(engine::AssetGuid guid);
  void StopAudioPreview();
  static bool IsModelPath(const std::string &relPath);
  static bool IsAudioPath(const std::string &relPath);

  // --- animação, skinning e bone sockets (editor_app.cpp)
  static constexpr float kAnimFps = 30.0f;
  engine::AssetGuid ResolveAnimSetGuid(engine::Entity e,
                                       const engine::Animator &anim) const;
  const AnimSetCache *GetOrLoadAnimSet(engine::AssetGuid animSetGuid);
  const ModelAnimation *FindClipInSet(const AnimSetCache &set,
                                      const std::string &clipName) const;
  const ModelAnimation *GetOrRemapClip(engine::AssetGuid modelGuid,
                                       engine::AssetGuid animSetGuid,
                                       const std::string &clipName,
                                       const Model &model,
                                       const ModelAnimation &src);
  int ComputeAnimFrame(const engine::Animator &anim,
                       const ModelAnimation &clip) const;
  const engine::ModelOcclusionMask *
  GetOrBuildOcclusionMask(engine::Entity baseEntity,
                          engine::AssetGuid baseModelGuid,
                          const Model &baseModel);
  void ClearOcclusionMasksForGuid(engine::AssetGuid guid);
  void ClearAllOcclusionMasks();
  void UpdateAnimators(float dt);
  bool TryGetEntityBoneMatrix(engine::Entity target,
                              const std::string &boneName,
                              Matrix &outBoneLocal);
  Matrix ResolveEntityWorldMatrix(engine::Entity e, int depth = 0);
  engine::AssetGuid EntityRenderModelGuid(engine::Entity e) const;

  // --- viewport (editor_app.cpp)
  void UpdateCamera(engine::EngineContext &ctx, float dt);
  void RenderViewportTexture(engine::EngineContext &ctx);
  void EnsureViewportSize(int w, int h);
  void PickAt(float localX, float localY);
  Vector3 CameraForward() const;

  // --- painéis (editor_panels.cpp)
  void DrawDockspace();
  void DrawMenuBar(engine::EngineContext &ctx);
  void DrawShortcuts();
  void DrawViewportPanel(engine::EngineContext &ctx);
  void DrawHierarchy();
  void DrawEntityNode(engine::Entity e);
  void DrawInspector();
  void DrawAnimatorInspector(engine::Entity e, engine::Animator &anim);
  void DrawBoneAttachmentInspector(engine::BoneAttachment &ba);
  void DrawRigidBodyInspector(engine::RigidBody &rb);
  void DrawColliderInspector(engine::Collider &col);
  void DrawCharacterControllerInspector(engine::CharacterController &cc);
  void DrawLightInspector(engine::LightComponent &light);
  void DrawBehaviorInspector(engine::BehaviorComponent &bc);
  void DrawPhysicsDebugShapes(engine::DebugDraw &dd);
  bool TryResolveMainGameCamera(Camera3D &outCam, float &outNear,
                                float &outFar,
                                std::string *outName = nullptr);
  bool HasParentMeshCollider(engine::Entity e) const;
  bool IsMeshColliderAnchorChild(engine::Entity e) const;
  bool ApplyMagneticSnapToChild(engine::Entity e, bool forceSnap = false);
  void MoveConnectedMagneticSiblings(engine::Entity anchor,
                                     Vector3 anchorPrevPos, Vector3 delta);
  std::string MakeNextDuplicateName(const std::string &srcName) const;
  void DrawProperty(const engine::PropInfo &p, void *data);
  void DrawAssetBrowser(engine::EngineContext &ctx);
  void DrawFolderTreeNode(const std::string &folderRel,
                          const std::string &label);
  void DrawAssetPreview();
  void DrawProfiler(engine::EngineContext &ctx);
  void DrawModals();
  void RebuildAssetFilter();

  // projeto
  std::filesystem::path projectDir_;
  std::filesystem::path assetsRoot_;
  std::filesystem::path scenePath_;
  std::string iniPath_;

  // modo e documento
  EditorMode mode_ = EditorMode::Editing;
  EditorState playSnapshot_;
  bool dirtyBeforePlay_ = false;
  uint64_t playFixedTicks_ = 0;

  engine::Scene scene_;
  engine::TypeRegistry types_;
  engine::BehaviorRegistry behaviorRegistry_;
  engine::BehaviorRunner behaviors_;
  engine::Entity selected_{};
  UndoStack undo_;
  EditorState baseline_;
  bool sceneDirty_ = false;
  bool pendingEdit_ = false;
  bool modelsDirty_ = true;
  std::string lastTitle_;
  double lastAutosave_ = 0.0;

  // assets & watcher
  engine::AssetDatabase db_;
  std::future<engine::AssetDatabase> dbFuture_;
  engine::AssetSnapshot watchSnap_;
  bool watchInitialized_ = false;
  std::future<engine::AssetSnapshot> watchFuture_;
  std::future<ImportResult> importFuture_;
  double lastWatchScan_ = 0.0;

  std::unordered_map<uint64_t, ModelInfo> models_;
  std::unordered_map<uint64_t, AnimSetCache> animSets_;
  std::unordered_map<std::string, RemappedClipCache> remappedClips_;
  std::unordered_map<uint64_t, OcclusionMaskCacheEntry> occlusionMasks_;
  std::vector<size_t> assetFilterIdx_;
  std::vector<std::string> assetFolders_;
  std::vector<std::string> gltfBundleDirs_;
  std::string currentFolder_;
  std::string assetFilter_;
  std::string assetFilterApplied_;
  bool showAssetDeps_ = false;
  bool assetFilterDirty_ = true;
  bool openNewFolder_ = false;
  std::string newFolderName_;
  AssetPreviewState preview_;

  // viewport & gizmo
  engine::EngineContext *ctx_ = nullptr;
  RenderTexture2D viewportRt_{};
  int vpW_ = 0;
  int vpH_ = 0;
  bool viewportDirty_ = true;
  bool vpHovered_ = false;
  bool vpLooking_ = false;
  bool showGrid_ = true;
  bool showColliders_ = true;
  bool useGameCameraInPlay_ = true;
  bool animPreviewEnabled_ = true;
  Gizmo gizmo_{};
  int lastGizmoHover_ = -1;

  Vector3 camPos_{6.0f, 5.0f, 8.0f};
  float yaw_ = -2.2f;
  float pitch_ = -0.45f;
  float moveSpeed_ = 8.0f;
  Camera3D camera_{};

  // UI
  bool openStartupModal_ = false;
  bool inspectorDirectInput_ = true;
  bool resetLayout_ = false;
  bool dockBuilt_ = false;
  bool openSaveAs_ = false;
  std::string saveAsName_ = "scenes/nova_cena.scene";
  std::filesystem::path recoveryPath_;
  std::filesystem::path recoveryTarget_;
  bool openRecovery_ = false;
  std::string statusMsg_;
  double statusUntil_ = 0.0;
  void SetStatus(std::string msg);

  // Modais de Prefab e Gestão de Assets
  bool openSavePrefab_ = false;
  engine::Entity savePrefabEntity_{};
  std::string savePrefabPath_ = "prefabs/novo.prefab";

  bool openCollisionLayersModal_ = false;

  bool openRenameModal_ = false;
  bool renameIsFolder_ = false;
  engine::AssetGuid renameAssetGuid_{};
  std::string renameFolderRel_;
  std::string renameNewName_;

  bool openDeleteModal_ = false;
  bool deleteIsFolder_ = false;
  engine::AssetGuid deleteAssetGuid_{};
  std::string deleteFolderRel_;
  std::string deleteLabel_;
};

} // namespace editor