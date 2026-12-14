#pragma once

// ===========================================================================
// B5-A (v2.5.3 Texture Displacement, batch A): per-volume texture layer stack
// management + async preview/bake pipeline + texture library, over the
// upstream v2.5.3 libslic3r engine that is already compiled in.
//
// Source truth (REUSED, not reimplemented):
//   third_party/OrcaSlicer/src/libslic3r/TextureDisplacement.{hpp,cpp}
//     -- TextureDisplacementLayer / TextureDisplacementOptions /
//        build_texture_displacement() (the real bake), DisplacementProgressFn,
//        transfer_facet_paint / transfer_uv_channel (bake commit carriers),
//        TEXTURE_DISPLACEMENT_MAX_LAYERS (8 slots).
//   third_party/OrcaSlicer/src/libslic3r/Model.hpp:928-1005
//     -- ModelVolume::texture_displacement_facets_0..7 + the layer stack +
//        whole-stack options on the volume (the single source of truth).
//   third_party/OrcaSlicer/src/slic3r/GUI/Jobs/TextureDisplacement{Preview,Bake}Job.cpp
//   third_party/OrcaSlicer/src/slic3r/GUI/Gizmos/GLGizmoTextureDisplacement.cpp
//     -- the orchestration this service ports to Qt (worker snapshot ->
//        build_texture_displacement -> GUI-thread commit; slot free-list on
//        add; slot mask reset on remove; adjacent slot swaps on reorder;
//        preview runs with v2_max_triangles_k = 0; bake commit transfers the
//        4 standard paint channels + model UV across a topology change and
//        clears the consumed layer masks).
//
// Architecture (core-architecture rules):
//   - The ModelVolume layer stack IS the truth; this service mutates it and
//     never keeps a parallel copy (no 双真值镜像).
//   - Zero heavy data across QML: preview/bake meshes stay in C++
//     (previewMesh()); QML sees only QVariantList layer summaries, a progress
//     float and Q_INVOKABLE commands.
//   - No main-thread blocking: preview/bake run on QtConcurrent's pool with
//     an atomic cancel token + DisplacementProgressFn progress; the result
//     commits on the GUI thread under a revision (volume id) guard.
// ===========================================================================

// libslic3r headers go before any Qt-bearing header (the MeshEditService
// rule: some libslic3r/TBB transitives use `emit` as an identifier, which
// Qt's empty emit macro would break).
#include <libslic3r/Point.hpp>
#include <libslic3r/TextureDisplacement.hpp>

#include "core/rendering/TexturePreviewRenderData.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QByteArray>
#include <functional>
#include <memory>
#include <atomic>
#include <array>
#include <map>

#include "core/services/ProjectService.h" // PaintKind + slot routing + rawModel()

class UndoRedoManager;

namespace OWzx {

class TextureDisplacementService final : public QObject
{
  Q_OBJECT

public:
  explicit TextureDisplacementService(ProjectService *project, QObject *parent = nullptr);
  ~TextureDisplacementService() override;

  /// The undo/redo sink for layer-stack edits and bake commits. Injected by
  /// EditorViewModel (which owns the manager wiring) before the first edit.
  void setUndoRedoManager(UndoRedoManager *manager) { m_undoManager = manager; }
  /// Optional palette provider (GUI-thread): maps the active filament colours
  /// to a TextureColorSettings for a bake. When unset the service builds one
  /// from ProjectService::plateFilamentColours() itself.
  using ColorSettingsProvider =
      std::function<Slic3r::TextureColorSettings(const Slic3r::ModelVolume &)>;
  void setColorSettingsProvider(ColorSettingsProvider provider)
  {
    m_colorSettingsProvider = std::move(provider);
  }
  /// Build the default Lab palette quantizer from the project's filament
  /// colours. Public so the editor/tests can inspect what a bake will use.
  Slic3r::TextureColorSettings buildColorSettings(const Slic3r::ModelVolume &mv) const;
  /// PaintEngine cache re-sync hook, injected by EditorViewModel (bound to
  /// resyncPaintSelector). (obj, vol, kind, slot); slot -1 re-syncs every
  /// texture slot of that volume (used after a stack reorder/remove moves
  /// masks between slots). Without the hook undo/redo still restores the
  /// annotations; the next paintAt rebuilds the selector from the model.
  void setPaintResyncHook(std::function<void(int, int, int, int)> hook)
  {
    m_paintResync = std::move(hook);
  }

  // ── Layer stack (upstream add/remove/move_texture_layer + add_texture_layer
  //    free-slot search, GLGizmoTextureDisplacement.cpp:4255-5260) ──────────
  // All ops target one volume of one object and take their own undo step
  // (upstream wraps each in Plater::TakeSnapshot). layerIndex is the index
  // into the slot-sorted stack the layer summaries expose (NOT the raw
  // ModelVolume vector order).

  /// Import an image file (PNG/JPEG/BMP/WebP -- anything QImage decodes) as a
  /// new layer: converted to the 8-bit grayscale PNG bytes decode_height_
  /// texture() understands (upstream converts in the GUI layer for the same
  /// reason). Returns the new stack index, -1 on failure (lastError()).
  int addTextureLayerFromFile(int objectIndex, int volumeIndex, const QString &imagePath);
  /// Import a colour image preserving its RGB bytes as a colour PNG so the
  /// heightmap and the per-triangle filament colour come from the SAME source
  /// (upstream DecodedHeightTexture::has_color()). The height is its luminance.
  int addColorTextureLayerFromFile(int objectIndex, int volumeIndex,
                                   const QString &imagePath);
  /// Programmatic grayscale layer (tests / built-in procedural textures):
  /// `gray` holds width*height 8-bit luminance bytes, encoded to the same
  /// grayscale PNG form as addTextureLayerFromFile. Returns the new stack index.
  int addTextureLayerFromGray(int objectIndex, int volumeIndex, const QString &name,
                              int width, int height, const QByteArray &gray);
  /// Remove one layer: the layer leaves the stack and its slot's paint mask
  /// resets on EVERY model part of the object (upstream remove_texture_layer
  /// :5173-5195 -- a slot is only reusable once freed, and paint left in it on
  /// another part would still bake). Returns true on success.
  bool removeTextureLayer(int objectIndex, int volumeIndex, int layerIndex);
  /// Duplicate one layer onto a fresh slot with the same image + parameters
  /// (the paint mask is NOT copied: a new layer starts unpainted, exactly
  /// like add_texture_layer). Returns the new stack index, -1 on failure.
  int duplicateTextureLayer(int objectIndex, int volumeIndex, int layerIndex);
  /// Reorder: walks adjacent slot swaps (upstream move_texture_layer
  /// :5214-5260 walks swap_layer_slots) so every layer between shifts by one
  /// and keeps its exact paint-mask binding. Slot order = blend order.
  bool moveTextureLayer(int objectIndex, int volumeIndex, int fromLayerIndex, int toLayerIndex);

  /// Session-only layer enablement. Upstream has no per-layer enabled flag
  /// (a disabled layer is a removed one); this flag lives OUTSIDE the
  /// upstream struct, defaults true, is never serialized, and excludes the
  /// layer from preview/bake while keeping its paint mask intact.
  bool setTextureLayerEnabled(int objectIndex, int volumeIndex, int layerIndex, bool enabled);
  bool textureLayerEnabled(int objectIndex, int volumeIndex, int layerIndex) const;

  /// Update one parameter of one layer. `key` maps 1:1 onto the upstream
  /// TextureDisplacementLayer fields (depth_mm, tiling_scale, rotation_deg,
  /// offset_x, offset_y, invert, midlevel, smoothing, edge_smoothing,
  /// edge_smoothing_amount, tile_enabled, tile_mode, projection_mode,
  /// blend_mode, lscm_seam_angle_deg, auto_connect_islands, color_enabled,
  /// name, view_project_projective, view_project_right/up [array of 3],
  /// view_project_matrix [array of 12], preview_adjust.brightness/contrast/
  /// sharpness/blur/hue_deg). Unknown keys fail (no silent writes).
  bool updateTextureLayerParam(int objectIndex, int volumeIndex, int layerIndex,
                               const QString &key, const QVariant &value);
  /// Whole-stack options (upstream TextureDisplacementOptions):
  /// displace_border, smooth_enabled, smooth_strength, smooth_iterations,
  /// smooth_skip_border, pipeline_v2, v2_refine_mm, v2_regularize,
  /// v2_max_triangles_k, v2_relocate.
  bool updateTextureStackOption(int objectIndex, int volumeIndex,
                                const QString &key, const QVariant &value);

  /// Clear one layer's paint mask (undoable paint write, kind 4 + slot).
  bool clearTextureLayerMask(int objectIndex, int volumeIndex, int layerIndex);

  // ── Queries ─────────────────────────────────────────────────────────────
  /// QML-facing layer summaries in slot order (the bake blend order):
  /// {slot, layerIndex, name, enabled, depth, tilingScale, rotation, offsetX,
  /// offsetY, invert, midlevel, smoothing, edgeSmoothing, edgeSmoothingAmount,
  /// tileEnabled, tileMode, projectionMode, blendMode, hasTexture,
  /// paintedFacetCount, imageWidth, imageHeight, projectionModeName,
  /// blendModeName, tileModeName}.
  QVariantList textureLayerSummaries(int objectIndex, int volumeIndex) const;
  /// Whole-stack options summary (the same keys updateTextureStackOption takes).
  QVariantMap textureStackOptions(int objectIndex, int volumeIndex) const;
  /// Number of layers currently in the stack (0 = no stack on this volume).
  int textureLayerCount(int objectIndex, int volumeIndex) const;

  /// Captured per-volume texture state (the layer-stack undo payload):
  /// layers by value (image_data is a shared_ptr handle, so the copy is
  /// cheap and the PNG blob is never duplicated), whole-stack options, the
  /// 8 slot masks and the session enablement flags.
  struct VolumeTextureState
  {
    int volumeIndex = -1;
    quint64 volumeId = 0;
    std::vector<Slic3r::TextureDisplacementLayer> layers;
    Slic3r::TextureDisplacementOptions options;
    Slic3r::TextureDisplacementFacetsData masks; // one mask per slot
    std::array<bool, size_t(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)> enabled; // session-only
  };

  /// Apply one captured volume state (the layer-stack undo command's undo/
  /// redo tail): restores under the volume-id guard, then re-syncs the paint
  /// caches through the injected hook (slot -1 = every texture slot).
  /// Returns false (nothing written) when the volume was replaced meanwhile.
  bool applyTextureStackState(int objectIndex, const VolumeTextureState &state);

  // ── Async preview / bake (upstream PreviewJob / BakeJob) ────────────────
  /// Runs build_texture_displacement over a main-thread snapshot of the
  /// volume on the worker pool (preview skips simplification the same way
  /// upstream preview jobs do: v2_max_triangles_k = 0). Caches the preview
  /// mesh in C++; emits previewReady() + throttled progressChanged().
  /// A second request cancels the in-flight one (single active job).
  bool requestPreview(int objectIndex, int volumeIndex);
  /// Runs the real bake (simplification enabled) and, on completion checked
  /// against the volume id, commits on the GUI thread: set_mesh +
  /// set_new_unique_id + convex hull, the 4 standard paint channels and the
  /// model UV carried across a topology change (transfer_facet_paint /
  /// transfer_uv_channel), consumed layer masks cleared -- all under an
  /// undoable ObjectSnapshotCommand so undo restores the exact pre-bake mesh
  /// + layer stack (upstream TextureDisplacementBakeJob::finalize commit).
  bool requestBake(int objectIndex, int volumeIndex);
  /// Sets the atomic cancel token; the in-flight preview/bake aborts at its
  /// next progress hook (build_texture_displacement returns an EMPTY mesh on
  /// cancel -- never a partial result).
  void cancelActiveJob();

  /// C++-only preview accessor (Batch B's QRhi preview pass). Null when no
  /// preview has been computed for this volume (or a newer request superseded
  /// it). Never crosses QML.
  std::shared_ptr<const indexed_triangle_set>
  previewMesh(int objectIndex, int volumeIndex) const;
  // ── B5-B: render payload (C++-only; travels the TexturePreviewBus) ──────
  /// requestPreview targets the ACTIVE texture layer slot so the payload's
  /// per-triangle paint flags + corner UVs come from the layer the panel is
  /// editing (upstream previews the active layer's patch).
  bool requestPreview(int objectIndex, int volumeIndex, int textureSlot);
  /// The latest render payload for this volume (null before the first
  /// preview or after a bake/clear). Published to TexturePreviewBus at the
  /// same time; RhiViewportSync pulls the bus C++-side, so this accessor is
  /// for tests / direct consumers.
  std::shared_ptr<const TexturePreviewRenderData>
  previewRenderData(int objectIndex, int volumeIndex) const;
  /// Drop the cached preview payload for one volume (mesh replaced, layer
  /// stack mutated): clears the bus sample so the pass renders zero vertices.
  void clearPreviewRenderData(int objectIndex, int volumeIndex);
  /// Stamp the volume-local -> rendered-GL-world chain the NEXT payload build
  /// for this volume carries (the EditorViewModel resolves it from the same
  /// render channel the paint overlay picks through). Identity when never
  /// set (headless use renders the volume-local mesh).
  void setPreviewWorldTransform(int objectIndex, int volumeIndex,
                                const QMatrix4x4 &worldGl);
  /// True while a preview/bake worker is running.
  bool isBusy() const { return m_busy.load(); }
  double lastProgress() const { return m_lastProgress; }
  QString lastStatus() const { return m_lastStatus; }
  QString lastError() const { return m_lastError; }

  // ── Texture library (upstream TextureLibrary, Qt port) ──────────────────
  /// Shipped + user height-map textures: [{name, path, source}] where source
  /// is "shipped"/"user". Shipped = <resources>/textures/displacement (the
  /// walk-up search PresetService::resolveProfilesDir uses); user = the
  /// app-data textures/displacement dir. Sorted: shipped by name, then user
  /// by name.
  QVariantList availableLibraryTextures() const;
  /// Import one image into the user library as 8-bit grayscale PNG (the
  /// conversion upstream import_texture_to_library does in the GUI layer).
  /// Returns the stored library path, empty on failure.
  QString importTextureToLibrary(const QString &sourcePath);

signals:
  /// A preview completed for (objectIndex, volumeIndex). `revision` is the
  /// service generation the result belongs to (stale results never emit).
  void previewReady(int objectIndex, int volumeIndex, int revision);
  /// Throttled (whole-percent) job progress. statusText is a Chinese tr()
  /// string like the other services' user-facing status.
  void progressChanged(double progress, const QString &statusText);
  /// A bake finished committing (ok=true) or failed/was cancelled (ok=false,
  /// error describes why). Emitted on the GUI thread AFTER the commit (or
  /// failure) is fully applied; listeners refresh scene/slice state here.
  void bakeFinished(int objectIndex, int volumeIndex, bool ok, const QString &error);
  /// busy/progress/status cluster carrier (single fine-grained signal, not
  /// the coarse stateChanged).
  void jobStateChanged();
  /// Layer stack mutated by any service op (also fired by undo/redo of a
  /// stack command routed back through the service).
  void layerStackChanged(int objectIndex, int volumeIndex);

private:
  /// Captured per-volume worker input (upstream TextureDisplacement{Preview,
  /// Bake}Volume): everything build_texture_displacement() needs, copied on
  /// the GUI thread so the worker never touches the live Model.
  struct VolumeBakeInput
  {
    int objectIndex = -1;
    int volumeIndex = -1;
    quint64 volumeId = 0;             // staleness guard (set_new_unique_id on replace)
    indexed_triangle_set base_mesh;
    std::vector<Slic3r::TextureDisplacementLayer> layers;
    Slic3r::TextureDisplacementFacetsData facets_data;
    Slic3r::TextureDisplacementOptions options;
    Slic3r::Transform3d volume_to_world = Slic3r::Transform3d::Identity();
    std::vector<Slic3r::Vec2f> model_uv;
    Slic3r::Vec3d texture_anchor = Slic3r::Vec3d::Zero();
    float resting_drop = 0.f;
    // GUI-owned perceptual palette for per-triangle filament colour; empty
    // when no layer opts into colour mapping.
    Slic3r::TextureColorSettings colorSettings;
    Slic3r::ColorQuantizeFn colorQuantize;
    Slic3r::ColorQuantizeFn colorQuantizePure;
  };

  // ── internals ───────────────────────────────────────────────────────────
  Slic3r::ModelVolume *volumeAt(int objectIndex, int volumeIndex) const;
  Slic3r::ModelObject *objectAt(int objectIndex) const;
  /// The slot-sorted stack view (summaries + remove/move indices address it).
  std::vector<const Slic3r::TextureDisplacementLayer *>
  sortedLayers(const Slic3r::ModelVolume &mv) const;
  /// Slot-sorted indices into mv.texture_displacement_layers.
  std::vector<int> sortedLayerIndices(const Slic3r::ModelVolume &mv) const;
  /// First unused slot across the volume's layers (upstream add_texture_layer
  /// free-slot search), -1 when the 8 slots are taken.
  int firstFreeSlot(const Slic3r::ModelVolume &mv) const;
  bool layerEnabledFlag(int objectIndex, quint64 volumeId, int slot) const;
  void setLayerEnabledFlag(int objectIndex, quint64 volumeId, int slot, bool enabled);
  /// Capture/restore one volume's full texture state (layers by value --
  /// image_data is a shared handle -- + options + 8 masks + enabled flags).
  VolumeTextureState captureVolumeState(int objectIndex, int volumeIndex) const;
  /// Returns true when the state was restored (volume id still matches);
  /// false (silently skipped) when the volume was replaced meanwhile.
  bool restoreVolumeState(int objectIndex, const VolumeTextureState &state);
  /// Invoke the injected paint re-sync hook (no-op without one). slot -1
  /// means "every texture slot of this volume".
  void resyncPaintCaches(int objectIndex, int volumeIndex, int kind, int slot)
  {
    if (m_paintResync)
      m_paintResync(objectIndex, volumeIndex, kind, slot);
  }
  /// Push the before/after stack command (no-op without a manager).
  void pushStackCommand(int objectIndex, VolumeTextureState before, VolumeTextureState after,
                        const QString &text);
  /// Encode 8-bit gray bytes -> grayscale PNG (the GUI-side conversion the
  /// upstream TextureLibrary does with wx; QImage is the Qt equivalent).
  static QByteArray grayToPng(int width, int height, const QByteArray &gray);
  /// Encode a QImage as a colour PNG (RGB888) preserving colour for mapping.
  static QByteArray imageToPng(const QImage &image);
  /// Common tail of the two add paths: slot search + layer push + undo +
  /// notify. Returns the stack index or -1.
  int pushNewLayer(int objectIndex, int volumeIndex, Slic3r::TextureDisplacementLayer &&layer,
                   const QString &undoText);
  /// Main-thread snapshot of the volume for a worker run (mirrors
  /// texture_displacement_bake_volume / the preview job's input gather).
  void snapshotFromVolume(Slic3r::ModelVolume &mv, VolumeBakeInput &input, bool isPreview) const;
  void buildColorQuantizers(const Slic3r::TextureColorSettings &settings,
                            VolumeBakeInput &input) const;
  void runJob(VolumeBakeInput input, bool isPreview, int previewSlot);
  void finishJob(int generation, const VolumeBakeInput &input,
                 std::shared_ptr<indexed_triangle_set> result,
                 bool canceled, bool isPreview, int previewSlot,
                 const QString &workerError,
                 const std::vector<uint8_t> &triangleColor = {});
  void commitBake(const VolumeBakeInput &input, indexed_triangle_set &&result,
                  const std::vector<uint8_t> &triangleColor = {});
  /// Build the B5-B render payload (GUI thread, right after the preview
  /// result lands): paint flags transferred onto the displaced topology,
  /// per-corner UVs when the topology matches the base mesh, the decoded
  /// height field and the wrapping projections' patch frame. Returns a null
  /// pointer when the volume was replaced meanwhile.
  std::shared_ptr<const TexturePreviewRenderData>
  buildPreviewPayload(const VolumeBakeInput &input, const indexed_triangle_set &displaced,
                      int previewSlot) const;
  void reportProgress(int percent, int generation = -1);

  ProjectService *m_project = nullptr;
  ColorSettingsProvider m_colorSettingsProvider;
  /// PaintEngine cache re-sync hook (EditorViewModel::resyncPaintSelector),
  /// invoked by applyTextureStackState and the mask clear.
  std::function<void(int, int, int, int)> m_paintResync;
  UndoRedoManager *m_undoManager = nullptr;

  // Job plumbing: one active job, an atomic cancel token shared_ptr'ed with
  // the worker (so a token never dangles even if the service dies mid-run),
  // and a generation counter that guards stale completions (a new request or
  // a cancel invalidates every older one).
  std::atomic<bool> m_busy{false};
  std::shared_ptr<std::atomic<bool>> m_activeCancel;
  std::atomic<int> m_generation{1};
  double m_lastProgress = 0.0;
  QString m_lastStatus;
  QString m_lastError;
  struct PreviewCacheEntry
  {
    int generation = 0;
    quint64 volumeId = 0;
    std::shared_ptr<const indexed_triangle_set> mesh;
    // B5-B: the render payload published to TexturePreviewBus with the mesh.
    std::shared_ptr<const TexturePreviewRenderData> renderData;
  };
  std::map<std::pair<int, int>, PreviewCacheEntry> m_previewCache;
  /// Volume-local -> GL world chain stamped by the VM before a preview
  /// request (row-major 16); carried into the payload build.
  std::map<std::pair<int, int>, std::array<float, 16>> m_previewWorldGl;
  /// Session-only layer enablement keyed (objectIndex, volumeId) -> slot.
  std::map<std::pair<int, quint64>,
           std::array<bool, size_t(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)>>
      m_layerEnabled;
  /// paintedFacetCount cache keyed (volumeId, slot) -> (annotation timestamp,
  /// count) so summary refreshes never rebuild a TriangleSelector unless the
  /// mask actually changed.
  mutable std::map<std::pair<quint64, int>,
                   std::pair<quint64, int>>
      m_paintCountCache;
  void touchLayerStack(int objectIndex, int volumeIndex);

  QString userTextureDir() const;
  QString resolveShippedTexturesDir() const;
};

} // namespace OWzx
