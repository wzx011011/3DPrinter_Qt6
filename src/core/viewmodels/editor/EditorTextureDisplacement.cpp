// EditorTextureDisplacement.cpp — the EditorViewModel texture-displacement
// (v2.5.3 B5-A) user-facing surface, split out per the PHASE-E-SIZE per-TU
// budget like EditorMultiNozzleSurface.cpp / EditorBedCollisionVolumes.cpp.
//
// Contents:
//  - the lazy TextureDisplacementService instance + its signal wiring
//    (job cluster -> textureDisplacementJobChanged; bakeFinished -> the
//    mesh-replacement refresh choreography; layerStackChanged ->
//    textureDisplacementChanged),
//  - the QML boundary: metadata-only layer summaries + explicit commands
//    targeting the active texture (object, volume).
//
// Source truth: third_party/OrcaSlicer TextureDisplacement{Preview,Bake}Job.cpp
// + GLGizmoTextureDisplacement.cpp (see TextureDisplacementService.h for the
// full mapping). QML never receives mesh/texture bytes from here.

#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/TextureDisplacementService.h"
#include "core/util/LocalPath.h"

#include <QFileInfo>

using namespace OWzx::EditorInternal;
using OWzx::TextureDisplacementService;


// ── service instance + wiring ──────────────────────────────────────────────

OWzx::TextureDisplacementService *EditorViewModel::textureDisplacementService() const
{
  // Lazy construction inside a const getter: the re-sync/refresh lambdas need
  // the non-const this (the same const_cast pattern lazy caches use).
  auto *self = const_cast<EditorViewModel *>(this);
  if (!m_textureDisplacementService && projectService_) {
    m_textureDisplacementService = std::make_unique<TextureDisplacementService>(projectService_);
    // Undo sink: layer ops and the bake commit push their commands here.
    m_textureDisplacementService->setUndoRedoManager(m_undoManager);
    // PaintEngine cache re-sync after mask mutations (undo/redo of stack
    // commands route back through this hook).
    m_textureDisplacementService->setPaintResyncHook(
        [self](int obj, int vol, int kind, int slot) {
          self->resyncPaintSelector(obj, vol, kind, slot);
        });
    // Fine-grained job carrier: busy/progress/status re-publish verbatim.
    connect(m_textureDisplacementService.get(),
            &TextureDisplacementService::jobStateChanged, self,
            &EditorViewModel::textureDisplacementJobChanged);
    // B5-B: a finished preview changes the light-channel consumers (the
    // payload itself landed on the C++ bus; the viewport re-reads the small
    // mode/uniform properties through this signal).
    connect(m_textureDisplacementService.get(),
            &TextureDisplacementService::previewReady, self,
            [self](int, int, int) { emit self->texturePreviewChanged(); });
    connect(m_textureDisplacementService.get(),
            &TextureDisplacementService::layerStackChanged, self,
            [self](int, int) { emit self->textureDisplacementChanged(); });
    // Mesh-replacement choreography (the same cluster the drill/simplify
    // paths run): drop paint/measure caches, invalidate slice results for
    // the affected plate, refresh the mesh cache + scene snapshot.
    connect(m_textureDisplacementService.get(),
            &TextureDisplacementService::bakeFinished, self,
            [self](int objectIndex, int volumeIndex, bool ok, const QString &error) {
              Q_UNUSED(objectIndex)
              Q_UNUSED(volumeIndex)
              if (ok) {
                self->invalidateMeasureEngine();
                self->invalidateSliceResultsForCurrentPlate();
                self->refreshMeshCacheAndFitHint();
                emit self->textureDisplacementChanged();
                // Mesh content was replaced: the full topology cluster fans
                // out (scene snapshot + batch tables must rebuild).
                emit self->sceneTopologyChanged();
                emit self->stateChanged();
              } else if (!error.isEmpty()) {
                self->m_textureDisplacementError = error;
                emit self->textureDisplacementJobChanged();
              }
            });
  }
  return m_textureDisplacementService.get();
}

// ── active target resolution ───────────────────────────────────────────────

QVariantList EditorViewModel::textureDisplacementTarget() const
{
  QVariantList out;
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_)
    return out;
  int vol = selectedVolumeIndex();
  // The stack lives on a model part; a non-part (modifier/blocker) selection
  // falls through to the object's first model part (upstream texture_volume
  // resolves the first painted/selected part).
  Slic3r::Model *model = projectService_->rawModel();
  Slic3r::ModelObject *mo =
      model && obj < int(model->objects.size()) ? model->objects[size_t(obj)] : nullptr;
  const bool volIsPart =
      mo && vol >= 0 && vol < int(mo->volumes.size()) && mo->volumes[size_t(vol)] &&
      mo->volumes[size_t(vol)]->is_model_part();
  if (!volIsPart) {
    vol = -1;
    if (mo)
      for (int i = 0; i < int(mo->volumes.size()); ++i)
        if (mo->volumes[size_t(i)] && mo->volumes[size_t(i)]->is_model_part()) {
          vol = i;
          break;
        }
  }
  out.append(obj);
  out.append(vol);
  return out;
}

namespace
{
// Resolve the active (object, volume) or fail; returns false when no valid
// texture target exists (no selection / no model part on it).
bool resolveTextureTarget(const EditorViewModel &vm, ProjectService *project,
                          int &objectIndex, int &volumeIndex)
{
  const QVariantList target = vm.textureDisplacementTarget();
  if (target.size() != 2)
    return false;
  objectIndex = target[0].toInt();
  volumeIndex = target[1].toInt();
  return objectIndex >= 0 && volumeIndex >= 0 && project != nullptr;
}
} // namespace

// ── property forwards ──────────────────────────────────────────────────────

QVariantList EditorViewModel::textureDisplacementLayers() const
{
  if (!m_textureDisplacementService)
    return {};
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return {};
  return m_textureDisplacementService->textureLayerSummaries(obj, vol);
}

int EditorViewModel::activeTextureLayerIndex() const
{
  return clampedTextureSlot(m_activeTextureLayerIndex);
}

void EditorViewModel::setActiveTextureLayerIndex(int index)
{
  const int clamped = clampedTextureSlot(index);
  if (m_activeTextureLayerIndex == clamped)
    return;
  m_activeTextureLayerIndex = clamped;
  // The stroke target + the overlay both follow the slot (upstream
  // set_active_layer reloads the selectors from the new slot's mask).
  emit activeTextureLayerChanged();
  emit paintDataChanged();
}

bool EditorViewModel::textureDisplacementBusy() const
{
  return m_textureDisplacementService ? m_textureDisplacementService->isBusy() : false;
}

double EditorViewModel::textureDisplacementProgress() const
{
  return m_textureDisplacementService ? m_textureDisplacementService->lastProgress() : 0.0;
}

QString EditorViewModel::textureDisplacementStatus() const
{
  return m_textureDisplacementService ? m_textureDisplacementService->lastStatus() : QString();
}

QString EditorViewModel::textureDisplacementError() const
{
  return m_textureDisplacementError;
}

// ── layer stack commands ───────────────────────────────────────────────────

int EditorViewModel::addTextureLayerFromFile(const QString &imagePath)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return -1;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol)) {
    m_textureDisplacementError = tr("未选中可编辑的模型部件");
    emit textureDisplacementJobChanged();
    return -1;
  }
  // IO-01: the QML file dialog hands a percent-encoded file URL; the
  // boundary decodes it (same entry as every other import path).
  const int index = svc->addTextureLayerFromFile(obj, vol,
                                                 OWzx::urlToLocalPath(imagePath));
  m_textureDisplacementError = svc->lastError();
  if (index >= 0) {
    // The new layer becomes the paint target (upstream add_texture_layer
    // opens the new layer as active).
    setActiveTextureLayerIndex(svc->textureLayerSummaries(obj, vol)
                                   .value(index).toMap()
                                   .value(QStringLiteral("slot")).toInt());
    emit textureDisplacementChanged();
  }
  emit textureDisplacementJobChanged();
  return index;
}

int EditorViewModel::addTextureLayerFromGray(const QString &name, int width,
                                             int height, const QByteArray &gray)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return -1;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol)) {
    m_textureDisplacementError = tr("未选中可编辑的模型部件");
    emit textureDisplacementJobChanged();
    return -1;
  }
  const int index = svc->addTextureLayerFromGray(obj, vol, name, width, height, gray);
  m_textureDisplacementError = svc->lastError();
  if (index >= 0) {
    setActiveTextureLayerIndex(svc->textureLayerSummaries(obj, vol)
                                   .value(index).toMap()
                                   .value(QStringLiteral("slot")).toInt());
    emit textureDisplacementChanged();
  }
  emit textureDisplacementJobChanged();
  return index;
}

bool EditorViewModel::removeTextureLayer(int layerIndex)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->removeTextureLayer(obj, vol, layerIndex);
  m_textureDisplacementError = svc->lastError();
  if (ok)
    emit textureDisplacementChanged();
  emit textureDisplacementJobChanged();
  return ok;
}

int EditorViewModel::duplicateTextureLayer(int layerIndex)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return -1;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return -1;
  const int index = svc->duplicateTextureLayer(obj, vol, layerIndex);
  m_textureDisplacementError = svc->lastError();
  if (index >= 0)
    emit textureDisplacementChanged();
  emit textureDisplacementJobChanged();
  return index;
}

bool EditorViewModel::moveTextureLayer(int fromLayerIndex, int toLayerIndex)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->moveTextureLayer(obj, vol, fromLayerIndex, toLayerIndex);
  m_textureDisplacementError = svc->lastError();
  if (ok)
    emit textureDisplacementChanged();
  emit textureDisplacementJobChanged();
  return ok;
}

bool EditorViewModel::updateTextureLayerParam(int layerIndex, const QString &key,
                                              const QVariant &value)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->updateTextureLayerParam(obj, vol, layerIndex, key, value);
  m_textureDisplacementError = svc->lastError();
  if (ok) {
    emit textureDisplacementChanged();
    // Parameter edits change the relief the preview shows (upstream slider
    // release rebuilds the preview) — refresh asynchronously when a preview
    // is already being shown.
    if (!svc->isBusy())
      svc->requestPreview(obj, vol);
  }
  emit textureDisplacementJobChanged();
  return ok;
}

bool EditorViewModel::updateTextureStackOption(const QString &key, const QVariant &value)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->updateTextureStackOption(obj, vol, key, value);
  m_textureDisplacementError = svc->lastError();
  if (ok)
    emit textureDisplacementChanged();
  emit textureDisplacementJobChanged();
  return ok;
}

bool EditorViewModel::setTextureLayerEnabled(int layerIndex, bool enabled)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->setTextureLayerEnabled(obj, vol, layerIndex, enabled);
  if (ok)
    emit textureDisplacementChanged();
  return ok;
}

bool EditorViewModel::clearTextureLayerMask(int layerIndex)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return false;
  const bool ok = svc->clearTextureLayerMask(obj, vol, layerIndex);
  m_textureDisplacementError = svc->lastError();
  if (ok)
    emit textureDisplacementChanged();
  emit textureDisplacementJobChanged();
  return ok;
}

// ── async preview / bake ───────────────────────────────────────────────────

bool EditorViewModel::requestTexturePreview()
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol)) {
    m_textureDisplacementError = tr("未选中可编辑的模型部件");
    emit textureDisplacementJobChanged();
    return false;
  }
  // Stamp the volume-local -> rendered-GL-world chain (the SAME chain the
  // paint overlay and the raycaster resolve through) so the payload's
  // vertices land exactly where the rendered model sits. Resolved per
  // request: instance selection and plate shifts may have moved.
  const VolumeChainSource chainSource = loadVolumeChainSource(projectService_, true);
  const int instance = paintInstanceIndex(obj);
  if (volumeChainResolves(chainSource, obj, vol, instance)) {
    const Slic3r::Transform3d world =
        OWzx::volumeWorldTransform(chainSource.channel.at(
            OWzx::EditorInternal::volumeChainBatch(chainSource, obj, vol, instance)));
    const Eigen::Matrix4d m = world.matrix();
    QMatrix4x4 worldQ;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        worldQ(r, c) = float(m(r, c));
    svc->setPreviewWorldTransform(obj, vol, worldQ);
  }
  // The ACTIVE layer's slot drives the payload's paint flags + corner UVs
  // (upstream previews the active layer's patch).
  const bool ok = svc->requestPreview(obj, vol, clampedTextureSlot(m_activeTextureLayerIndex));
  m_textureDisplacementError = svc->lastError();
  emit textureDisplacementJobChanged();
  return ok;
}

bool EditorViewModel::bakeTextureDisplacement()
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return false;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol)) {
    m_textureDisplacementError = tr("未选中可编辑的模型部件");
    emit textureDisplacementJobChanged();
    return false;
  }
  const bool ok = svc->requestBake(obj, vol);
  m_textureDisplacementError = svc->lastError();
  emit textureDisplacementJobChanged();
  return ok;
}

void EditorViewModel::cancelTextureJob()
{
  if (m_textureDisplacementService)
    m_textureDisplacementService->cancelActiveJob();
}

// ── texture library ────────────────────────────────────────────────────────

QVariantList EditorViewModel::availableLibraryTextures() const
{
  if (!projectService_)
    return {};
  // The library scanner is stateless and needs no undo wiring; a transient
  // instance avoids forcing the lazy service (and its signal wiring) on a
  // pure picker read.
  TextureDisplacementService svc(projectService_);
  return svc.availableLibraryTextures();
}

QString EditorViewModel::importTextureToLibrary(const QString &sourcePath)
{
  TextureDisplacementService *svc = textureDisplacementService();
  if (!svc)
    return {};
  // IO-01: decode the picker URL at the boundary (local paths pass through).
  const QString dest = svc->importTextureToLibrary(OWzx::urlToLocalPath(sourcePath));
  m_textureDisplacementError = svc->lastError();
  emit textureDisplacementJobChanged();
  return dest;
}

// ── C++-only preview accessor ──────────────────────────────────────────────

std::shared_ptr<const indexed_triangle_set>
EditorViewModel::texturePreviewMesh(int objectIndex, int volumeIndex) const
{
  return m_textureDisplacementService
             ? m_textureDisplacementService->previewMesh(objectIndex, volumeIndex)
             : nullptr;
}

// ── B5-B: preview surface light channel ────────────────────────────────────
// The displaced preview MESH travels the C++ TexturePreviewBus (heavy data
// never crosses QML). This section exposes only the light knobs the
// RhiViewport binds (mode / uniform floats / resolved target) plus the UV
// editor + projector helpers.

int EditorViewModel::texturePreviewMode() const
{
  return m_texturePreviewMode;
}

void EditorViewModel::setTexturePreviewMode(int mode)
{
  const int clamped = qBound(0, mode, 3);
  if (m_texturePreviewMode == clamped)
    return;
  m_texturePreviewMode = clamped;
  emit texturePreviewChanged();
}

QVariantList EditorViewModel::texturePreviewUniforms() const
{
  // Contract order consumed by PrepareSceneData::setTexturePreviewSurface
  // (see the extraction there for the field mapping):
  // [0]depthMm [1]tilingScale [2]rotationRad [3]offsetX [4]offsetY
  // [5]invert [6]midlevel [7]projectionMode [8]uvCheckMode [9]checkerFreq
  // [10]texAspect
  QVariantList out;
  if (!m_textureDisplacementService)
    return out;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return out;
  TextureDisplacementService *svc = m_textureDisplacementService.get();
  const QVariantList layers = svc->textureLayerSummaries(obj, vol);
  const int activeSlot = clampedTextureSlot(m_activeTextureLayerIndex);
  for (const QVariant &entry : layers) {
    const QVariantMap row = entry.toMap();
    if (row.value(QStringLiteral("slot")).toInt() == activeSlot) {
      const double deg = row.value(QStringLiteral("rotation")).toDouble();
      out.append(row.value(QStringLiteral("depth")).toDouble());
      out.append(row.value(QStringLiteral("tilingScale")).toDouble());
      out.append(deg * M_PI / 180.0);
      out.append(row.value(QStringLiteral("offsetX")).toDouble());
      out.append(row.value(QStringLiteral("offsetY")).toDouble());
      out.append(row.value(QStringLiteral("invert")).toBool() ? 1.0 : 0.0);
      out.append(row.value(QStringLiteral("midlevel")).toDouble());
      out.append(row.value(QStringLiteral("projectionMode")).toInt());
      out.append(0.0); // uvCheckMode: 0 checker (1 distortion via the panel)
      out.append(8.0); // checkerFreq: squares per uv unit
      // Aspect of the source image (width / height); 1 keeps square tiles.
      const int w = row.value(QStringLiteral("imageWidth")).toInt();
      const int h = row.value(QStringLiteral("imageHeight")).toInt();
      out.append(h > 0 ? double(w) / double(h) : 1.0);
      break;
    }
  }
  return out;
}

int EditorViewModel::texturePreviewObject() const
{
  int obj = -1, vol = -1;
  resolveTextureTarget(*this, projectService_, obj, vol);
  return obj;
}

int EditorViewModel::texturePreviewVolume() const
{
  int obj = -1, vol = -1;
  resolveTextureTarget(*this, projectService_, obj, vol);
  return vol;
}

QVariantList EditorViewModel::computeViewProjectMatrix(
    const QVariantList &viewProjection, double viewportW, double viewportH,
    double frameX, double frameY, double frameW, double frameH,
    const QVariantList &explicitChain) const
{
  // Upstream apply_projection_frame (GLGizmoTextureDisplacement.cpp:3238-
  // 3300): the frame's gate, expressed in the viewport's pixel space, turns
  // window uv = (win - rect_origin) / rect_size into an affine map of the
  // clip coordinates, and multiplying through by clip.w leaves one 3x4
  // matrix (rows u/v/w of proj*view*volume) carrying the perspective divide.
  QVariantList out;
  if (viewProjection.size() != 16 || viewportW < 1.0 || viewportH < 1.0 ||
      frameW < 1.0 || frameH < 1.0 || !projectService_)
    return out;
  // K = proj * view * trafo (the product the renderer would apply to the
  // volume-LOCAL points): compose the camera world->clip matrix with the
  // active volume's local->GL-world chain (the same chain the preview
  // payload's vertices are carried through).
  QMatrix4x4 k;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      k(r, c) = float(viewProjection.at(r * 4 + c).toDouble());
  if (explicitChain.size() == 16) {
    // Tests pin the composition to a known chain (identity in the matrix
    // test) so the window-uv rows are directly observable.
    QMatrix4x4 chain;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        chain(r, c) = float(explicitChain.at(r * 4 + c).toDouble());
    k = k * chain;
  } else if (m_textureDisplacementService) {
    const int obj = m_textureDisplacementService == nullptr
                        ? -1 : texturePreviewObject();
    const int vol = m_textureDisplacementService == nullptr
                        ? -1 : texturePreviewVolume();
    const VolumeChainSource chainSource = loadVolumeChainSource(projectService_, true);
    const int instance = paintInstanceIndex(obj);
    if (obj >= 0 && volumeChainResolves(chainSource, obj, vol, instance)) {
      const Slic3r::Transform3d world =
          OWzx::volumeWorldTransform(chainSource.channel.at(
              OWzx::EditorInternal::volumeChainBatch(chainSource, obj, vol, instance)));
      const Eigen::Matrix4d w = world.matrix();
      QMatrix4x4 chain;
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          chain(r, c) = float(w(r, c));
      k = k * chain;
    }
  }
  // Window-coordinate conversion constants (igl::project convention: y grows
  // downward; the viewport covers the full [0, viewportW/H] surface).
  const double a = viewportW / (2.0 * frameW);
  const double b = (0.0 + viewportW * 0.5 - frameX) / frameW;
  const double c = -viewportH / (2.0 * frameH);
  const double d = (viewportH * 0.5 - 0.0 - frameY) / frameH;
  double rowU[4], rowV[4], rowW[4];
  for (int i = 0; i < 4; ++i) {
    rowU[i] = a * double(k(0, i)) + b * double(k(3, i));
    rowV[i] = c * double(k(1, i)) + d * double(k(3, i));
    rowW[i] = double(k(3, i));
  }
  // Row-major 3x4, applied to the homogeneous LOCAL point p~ by the engine's
  // project_uv_projective(): uv = (row0.p~ / row2.p~, row1.p~ / row2.p~).
  for (int i = 0; i < 4; ++i)
    out.append(rowU[i]);
  for (int i = 0; i < 4; ++i)
    out.append(rowV[i]);
  for (int i = 0; i < 4; ++i)
    out.append(rowW[i]);
  bool finite = true;
  for (const QVariant &v : out)
    finite = finite && qIsFinite(v.toDouble());
  return finite ? out : QVariantList();
}

QVariantList EditorViewModel::textureUvChart(int layerIndex) const
{
  // Upstream PatchUnwrap over the painted patch (compute_patch_unwrap), one
  // island entry per chart: centroid, hand placement (rotation/scale from
  // the layer's islands vector) and the boundary outline decimated for QML.
  QVariantList out;
  TextureDisplacementService *svc = m_textureDisplacementService.get();
  if (!svc || !projectService_)
    return out;
  int obj = -1, vol = -1;
  if (!resolveTextureTarget(*this, projectService_, obj, vol))
    return out;
  OWzx::TextureDisplacementService *service = svc;
  const QVariantList layers = service->textureLayerSummaries(obj, vol);
  if (layerIndex < 0 || layerIndex >= layers.size())
    return out;
  const int slot = layers.at(layerIndex).toMap().value(QStringLiteral("slot")).toInt();

  auto mesh = projectService_->volumeMeshTriangleMesh(obj, vol);
  if (!mesh)
    return out;
  Slic3r::TriangleSelector selector(*mesh);
  if (!projectService_->deserializePaintIntoSelector(
          obj, vol, PaintKind::TextureDisplacement, selector, slot))
    return out;
  std::vector<int> patchSource;
  const indexed_triangle_set patch = selector.get_facets_strict(
      Slic3r::EnforcerBlockerType::ENFORCER, &patchSource);
  if (patch.indices.empty() || patchSource.size() != patch.indices.size())
    return out;
  // The layer comes off the live volume (the service summaries prove it
  // exists; the unwrap needs the full layer struct).
  Slic3r::Model *model = projectService_->rawModel();
  const Slic3r::ModelObject *mo = model ? model->objects[size_t(obj)] : nullptr;
  const Slic3r::ModelVolume *mv = mo ? mo->volumes[size_t(vol)] : nullptr;
  if (!mv)
    return out;
  const auto layerIt = std::find_if(mv->texture_displacement_layers.begin(),
                                    mv->texture_displacement_layers.end(),
                                    [slot](const Slic3r::TextureDisplacementLayer &l) {
                                      return l.slot == slot;
                                    });
  if (layerIt == mv->texture_displacement_layers.end())
    return out;
  const Slic3r::PatchUnwrap unwrap = Slic3r::compute_patch_unwrap(
      patch, layerIt->lscm_seam_angle_deg, layerIt->island_padding_mm,
      layerIt->lscm_seam_edges);
  if (unwrap.empty())
    return out;
  // Per chart: centroid + decimated boundary outline (the unwrap's boundary
  // edges, deduplicated by unwrapped-vertex id).
  QHash<int, QVector<int>> chartOutline;
  for (const auto &edge : unwrap.boundary_edges) {
    // boundary_edges hold indices into unwrap.uvs (PatchUnwrap contract);
    // the chart comes from the unwrapped vertex's chart assignment.
    const int u0 = edge.first;
    if (u0 < 0 || size_t(u0) >= unwrap.vertex_chart.size())
      continue;
    chartOutline[unwrap.vertex_chart[size_t(u0)]].append(u0);
    const int u1 = edge.second;
    if (u1 < 0 || size_t(u1) >= unwrap.vertex_chart.size())
      continue;
    chartOutline[unwrap.vertex_chart[size_t(u1)]].append(u1);
  }
  for (int chart = 0; chart < unwrap.chart_count; ++chart) {
    QVariantMap island;
    island.insert(QStringLiteral("chart"), chart);
    const Slic3r::Vec2f centroid = chart < int(unwrap.chart_centroid.size())
                                       ? unwrap.chart_centroid[size_t(chart)]
                                       : Slic3r::Vec2f::Zero();
    island.insert(QStringLiteral("centroidX"), double(centroid.x()));
    island.insert(QStringLiteral("centroidY"), double(centroid.y()));
    // Hand placement from the layer's island table (TextureIsland), the same
    // apply_island_transform reads.
    if (chart < int(layerIt->islands.size())) {
      island.insert(QStringLiteral("rotation"),
                    double(layerIt->islands[size_t(chart)].rotation_deg));
      island.insert(QStringLiteral("scale"),
                    double(layerIt->islands[size_t(chart)].scale));
    } else {
      island.insert(QStringLiteral("rotation"), 0.0);
      island.insert(QStringLiteral("scale"), 1.0);
    }
    QVariantList outline;
    const QVector<int> loop = chartOutline.value(chart);
    // Deduplicate consecutive repeats and decimate to <=64 points (QML draws
    // a closed polyline; this stays metadata-scale).
    int last = -1;
    int step = std::max(1, int(loop.size()) / 64);
    for (int i = 0; i < loop.size(); i += step) {
      const int v = loop.at(i);
      if (v == last || v < 0 || size_t(v) >= unwrap.uvs.size())
        continue;
      outline.append(double(unwrap.uvs[size_t(v)].x()));
      outline.append(double(unwrap.uvs[size_t(v)].y()));
      last = v;
    }
    island.insert(QStringLiteral("outline"), outline);
    out.append(island);
  }
  return out;
}

QImage EditorViewModel::textureLayerThumbnail(int objectIndex, int volumeIndex,
                                              int layerIndex) const
{
  TextureDisplacementService *svc = m_textureDisplacementService.get();
  if (!svc)
    return QImage();
  const QVariantList layers = svc->textureLayerSummaries(objectIndex, volumeIndex);
  if (layerIndex < 0 || layerIndex >= layers.size())
    return QImage();
  if (!projectService_)
    return QImage();
  Slic3r::Model *model = projectService_->rawModel();
  const Slic3r::ModelObject *mo =
      model && objectIndex >= 0 && objectIndex < int(model->objects.size())
          ? model->objects[size_t(objectIndex)]
          : nullptr;
  const Slic3r::ModelVolume *mv =
      mo && volumeIndex >= 0 && volumeIndex < int(mo->volumes.size())
          ? mo->volumes[size_t(volumeIndex)]
          : nullptr;
  if (!mv)
    return QImage();
  const int slot = layers.at(layerIndex).toMap().value(QStringLiteral("slot")).toInt();
  const auto layerIt = std::find_if(mv->texture_displacement_layers.begin(),
                                    mv->texture_displacement_layers.end(),
                                    [slot](const Slic3r::TextureDisplacementLayer &l) {
                                      return l.slot == slot;
                                    });
  if (layerIt == mv->texture_displacement_layers.end() || layerIt->empty())
    return QImage();
  // Decoded grayscale (or color) source straight from the layer bytes.
  return QImage::fromData(layerIt->image_data->data(),
                          int(layerIt->image_data->size()));
}
