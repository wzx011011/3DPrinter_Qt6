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
  const int index = svc->addTextureLayerFromFile(obj, vol, imagePath);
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
  const bool ok = svc->requestPreview(obj, vol);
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
  const QString dest = svc->importTextureToLibrary(sourcePath);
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
