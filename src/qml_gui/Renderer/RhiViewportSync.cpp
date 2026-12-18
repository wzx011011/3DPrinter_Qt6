#include "RhiViewportRenderer.h"
#include "core/rendering/TexturePreviewRenderData.h" // B5-B preview bus
#include "RhiViewport.h"
#include "core/rendering/BedSurfaceLayout.h"
#include "core/rendering/GizmoMath.h"

#include <QColor>
#include <QDebug>
#include <QMatrix4x4>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}

bool assembleVecListEqual(const QVariantList &a, const QVariantList &b)
{
  if (a.size() != b.size())
    return false;
  for (int i = 0; i < a.size(); ++i) {
    const QVector3D va = a.at(i).value<QVector3D>();
    const QVector3D vb = b.at(i).value<QVector3D>();
    if (va != vb)
      return false;
  }
  return true;
}
} // namespace

void RhiViewportRenderer::synchronize(QQuickRhiItem *item)
{
  // FIX5M-B3: GPU-matrix indexed draw path is ON by default so dragging a
  // multi-million-triangle model updates one 64B UBO matrix instead of
  // rebuilding/uploading hundreds of megabytes of vertex soup per frame.
  // OWZX_B3_INDEXED=0 remains available as a diagnostic fallback.
  if (!m_indexedPathLatched) {
    m_indexedPathLatched = true;
    if (qEnvironmentVariableIsSet("OWZX_B3_INDEXED"))
      m_indexedPathArmed = qEnvironmentVariableIntValue("OWZX_B3_INDEXED") > 0;
    else
      m_indexedPathArmed = true;
  }
  auto *viewport = qobject_cast<RhiViewport *>(item);
  if (viewport == nullptr)
    return;
  m_viewport = viewport; // B5-B: uploadCameraUniform mirrors the clip matrix here
  // FIX5M: skip everything for hidden canvases. Prepare/Preview/Assemble
  // are persistent siblings toggled by `visible` (Plater.qml ARCH-07);
  // without this gate each of the three RhiViewports parsed the same
  // blob and built its own ~1GB of soup + GPU buffers -- 3x memory, and
  // the tripled 400MB staging burst crashed the AMD D3D driver.
  // isVisible() is the LOCAL flag, so walk the parent chain for the
  // effective visibility a StackLayout actually controls.
  {
    bool effectivelyVisible = true;
    for (const QQuickItem *it = viewport; it; it = it->parentItem()) {
      if (!it->isVisible()) { effectivelyVisible = false; break; }
    }
    if (!effectivelyVisible || viewport->window() == nullptr)
      return;
  }

  const bool canvasTypeChanged = (m_lastCanvasType != viewport->m_canvasType);
  m_canvasType = viewport->m_canvasType;
  if (canvasTypeChanged) {
    m_lastCanvasType = m_canvasType;
    m_batchMatrixUboDirty = true;
    if (!indexedModelPathActive())
      m_modelVertexBufferUploaded = false;
    m_prepareScene.markCameraDirty();
    m_prepareScene.markDirty(PrepareSceneData::seedMaskForCanvas(m_canvasType));
  }
  m_sceneGeneration = viewport->m_sceneGeneration;
  m_showSelectedOutline = viewport->m_showSelectedOutline;

  // 5.2 batch 3: rebuild the hidden assemble volume set from the viewport's
  // key list (compact [sourceObjectIndex, volumeIndex] pairs). The tint is
  // applied only on the CanvasAssembleView render path (InstancedModelPass);
  // Prepare/Preview ignore the set entirely, and picking is untouched --
  // hidden volumes stay pickable exactly like upstream, where the picking
  // pass ignores GLVolume::visible (GLCanvas3D.cpp:3107-3117 only flips
  // render colors).
  const QSet<QPair<int, int>> nextAssembleHiddenPairs =
      RhiViewport::assembleHiddenPairsFromKeys(viewport->m_assembleHiddenVolumeKeys);
  if (nextAssembleHiddenPairs != m_assembleHiddenPairs) {
    m_assembleHiddenPairs = nextAssembleHiddenPairs;
    m_instancedModelFrameDirty = true;
  }
  // Phase 91 (ASMEXPLODE-02): mirror upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596). On the GPU-matrix indexed path, explosion offsets are
  // folded into BatchBlock matrices (64B UBO update, no VB rebuild); the legacy
  // soup fallback re-uploads model vertices. Prepare/Preview are unaffected.
  m_explosionRatio = viewport->m_explosionRatio;
  if (!qFuzzyCompare(m_explosionRatio, m_lastExplosionRatio))
  {
    m_lastExplosionRatio = m_explosionRatio;
    m_batchMatrixUboDirty = true;
    m_instancedModelFrameDirty = true;
    if (!indexedModelPathActive())
      m_modelVertexBufferUploaded = false;
    else
      m_prepareScene.markDirty(PrepareSceneData::DirtySceneBuffers);
    // Connector guide lines appear/disappear when the ratio crosses 1.0.
    m_assemblyConnectorBufferUploaded = false;
  }
  const auto sceneSnap = viewport->currentSceneSnapshot();
  const auto previewSnap = viewport->currentPreviewSnapshot();
  m_sceneSnapshot = sceneSnap;
  const auto &section = viewport->m_paintSection;
  const bool paintSceneChanged = m_paintScene != section.scene();
  m_paintScene = section.scene();
  if (m_paintScene)
    m_showSelectedOutline = false;
  if (m_sectionFill != section.fill()) {
    m_sectionFill = section.fill();
    m_sectionCount = 0;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPaintSection);
  }
  m_cameraInteracting = viewport->m_cameraInteracting;
  if (!sceneSnap || sceneSnap->isEmpty()) {
    m_chunkCacheDirty = true;
    m_opaqueDrawGroups.clear();
    m_translucentDraws.clear();
    m_ghostDrawGroups.clear();
    m_shadowDrawGroups.clear();
  } else {
    for (const OWzx::SceneBatchSnapshot &b : sceneSnap->batches) {
      if (b.chunk && b.chunk->hasLod1()) {
        const auto cacheIt = m_chunkGpuCache.find(b.chunk->chunkId);
        if (cacheIt == m_chunkGpuCache.end() || !cacheIt->second.lod1Ib) {
          m_chunkCacheDirty = true;
          break;
        }
      }
    }
  }
  {
    qsizetype meshBytes = 0;
    if (sceneSnap) {
      for (const OWzx::SceneBatchSnapshot &b : sceneSnap->batches) {
        if (b.chunk) {
          meshBytes += qsizetype(b.chunk->positions.size() * sizeof(float));
          meshBytes += qsizetype(b.chunk->indices.size() * sizeof(quint32));
        }
      }
    }
    m_meshBytes = int(std::min<qsizetype>(meshBytes, std::numeric_limits<int>::max()));
    m_previewBytes = previewSnap ? int(previewSnap->packedGcv1Data.size()) : 0;
  }
  QList<int> activeObjectIndices;
  activeObjectIndices.reserve(viewport->m_activePlateObjectIndices.size());
  for (const QVariant &value : viewport->m_activePlateObjectIndices)
    activeObjectIndices.append(value.toInt());
  QList<int> batchSourceObjectIndices;
  if (sceneSnap) {
    batchSourceObjectIndices.reserve(sceneSnap->batches.size());
    for (const OWzx::SceneBatchSnapshot &b : sceneSnap->batches)
      batchSourceObjectIndices.append(b.sourceObjectIndex);
  }
  const bool filterActiveSources = (viewport->m_canvasType == RhiViewport::CanvasPreview);

  // Phase 138 (ASM-01): build the sourceObjectIndex -> assemble offset map by
  // zipping m_assembleOffsets with the parallel meshBatchSourceObjectIndices
  // list. Skip zero offsets (they translate nothing). Used by buildModelVertices
  // on the CanvasAssembleView path.
  // OWZX-PERF (2026-11-09): QVariant's operator== has no registered equality
  // for QVector3D elements, so list compare fell back to unequal for
  // value-identical lists — the ViewModel getter builds a fresh list per
  // binding evaluation, and the mismatch reset the model upload flag at frame
  // rate (a full 15M-corner rebuild every frame on the assemble canvas).
  // Compare element values directly instead.
  bool assembleChanged = false;
  if (!assembleVecListEqual(m_assembleOffsets, viewport->m_assembleOffsets))
  {
    m_assembleOffsets = viewport->m_assembleOffsets;
    assembleChanged = true;
  }
  if (!assembleVecListEqual(m_assembleRotations, viewport->m_assembleRotations))
  {
    m_assembleRotations = viewport->m_assembleRotations;
    assembleChanged = true;
  }
  if (!assembleVecListEqual(m_assembleScales, viewport->m_assembleScales))
  {
    m_assembleScales = viewport->m_assembleScales;
    assembleChanged = true;
  }
  if (assembleChanged)
  {
    m_batchMatrixUboDirty = true;
    m_instancedModelFrameDirty = true;
    if (!indexedModelPathActive())
      m_modelVertexBufferUploaded = false;
    else
      m_prepareScene.markDirty(PrepareSceneData::DirtySceneBuffers);
  }
  m_assembleOffsetBySource.clear();
  m_assembleOffsetBySource.reserve(m_assembleOffsets.size() * 2);
  m_assembleTransformBySource.clear();
  m_assembleTransformBySource.reserve(m_assembleOffsets.size() * 2);
  {
    const int offsetCount = int(m_assembleOffsets.size());
    const int rotCount = int(m_assembleRotations.size());
    const int scaleCount = int(m_assembleScales.size());
    const int idxCount = batchSourceObjectIndices.size();
    const int pairCount = std::min({offsetCount, idxCount});
    for (int i = 0; i < pairCount; ++i)
    {
      const QVector3D off = m_assembleOffsets[i].value<QVector3D>();
      const bool hasRot = i < rotCount;
      const bool hasScale = i < scaleCount;
      const QVector3D rot = hasRot ? m_assembleRotations[i].value<QVector3D>() : QVector3D();
      const QVector3D scl = hasScale ? m_assembleScales[i].value<QVector3D>() : QVector3D(1.0f, 1.0f, 1.0f);
      const bool offZero = (off.x() == 0.0f && off.y() == 0.0f && off.z() == 0.0f);
      const bool rotZero = (rot.x() == 0.0f && rot.y() == 0.0f && rot.z() == 0.0f);
      const bool sclIdentity = (scl.x() == 1.0f && scl.y() == 1.0f && scl.z() == 1.0f);
      // Keep the legacy offset-only map populated (other readers + the regression
      // slot anchor on its presence); the composed transform is the source of truth
      // for rendering once any non-translate component is present.
      if (!offZero)
        m_assembleOffsetBySource.insert(batchSourceObjectIndices[i], off);
      if (offZero && rotZero && sclIdentity)
        continue; // identity — no compose needed
      // Build translate * rotateZ * rotateY * rotateX * scale (matches the
      // gizmo Euler XYZ convention used by EditorViewModel assembleRotation).
      QMatrix4x4 m;
      m.translate(off);
      if (!rotZero)
      {
        m.rotate(rot.z(), QVector3D(0.0f, 0.0f, 1.0f));
        m.rotate(rot.y(), QVector3D(0.0f, 1.0f, 0.0f));
        m.rotate(rot.x(), QVector3D(1.0f, 0.0f, 0.0f));
      }
      if (!sclIdentity)
        m.scale(scl);
      m_assembleTransformBySource.insert(batchSourceObjectIndices[i], m);
    }
  }
  const quint64 incomingTopoRev = sceneSnap ? sceneSnap->topologyRevision : 0;
  const quint64 incomingXformRev = sceneSnap ? sceneSnap->transformRevision : 0;
  const bool modelGenerationChanged =
      (incomingTopoRev != m_syncedSceneTopologyRevision)
      || (m_modelGeneration != viewport->m_modelGeneration);
  // PREVIEW-BED: bed params ride every synchronize instead of only the
  // sceneGeneration change -- an externally-opened G-code session never
  // loads a model, so the generation never bumped and setBed never ran,
  // leaving the PrepareSceneData default (zero-size) bed: the preview
  // rendered the toolpath over a void with no plate grid. The setters are
  // diff-guarded (rebuild only on a real change), so this costs nothing on
  // a steady frame.
  if (rhiPreviewPerfEnabled())
    fprintf(stderr, "[BED-DIAG] sync bed=(%.1f x %.1f) origin=(%.1f, %.1f) shape=%d show=%d gen %u->%u\n",
            viewport->m_bedWidth, viewport->m_bedDepth, viewport->m_bedOriginX,
            viewport->m_bedOriginY, viewport->m_bedShapeType, int(viewport->m_showBed),
            m_sceneGeneration, viewport->m_sceneGeneration);
  m_prepareScene.setBed(viewport->m_bedWidth,
                        viewport->m_bedDepth,
                        viewport->m_bedOriginX,
                        viewport->m_bedOriginY,
                        viewport->m_bedShapeType,
                        viewport->m_bedDiameter);
  m_prepareScene.setBedExcludeAreas(viewport->m_bedExcludeAreas);
  m_prepareScene.setShowBed(viewport->m_showBed);
  if (m_sceneGeneration != viewport->m_sceneGeneration) {
    m_sceneGeneration = viewport->m_sceneGeneration;
  }
  // v5.16 (HTLIMIT): diff-checked like the bedtype gates (no scene churn).
  m_prepareScene.setHeightLimit(viewport->m_bedHeightLimitActive
                                    && viewport->m_bedHeightToRod > 0.0f,
                                viewport->m_bedHeightToRod,
                                viewport->m_bedHeightToLid);
  // Q9 (OUTOFBED): preset printable_height becomes the print-volume top
  // clamp (upstream z_data = {0, printable_height}, GLCanvas3D.cpp:7183/
  // 7189). 0 keeps it unbounded; the setter is nearlyEqual-guarded so a
  // repeated call without a preset change costs nothing.
  m_prepareScene.setPrintableHeight(viewport->m_bedPrintableHeight);
  m_prepareScene.setExtruderPrintableAreas(viewport->m_bedExtruderAreas);
  // IDEX/IQEX parallel zones (multi-nozzle batch B): forwarded with the
  // imex_viz_theme palette key; the setter is diff-guarded so primary-mode /
  // non-IMEX sessions (empty list) cost nothing.
  m_prepareScene.setImexParallelZones(viewport->m_imexParallelZones,
                                      viewport->m_imexVizTheme);
  // v2.5.3 collision volumes (B2): forwarded like the parallel zones; the
  // setter is diff-guarded so sessions without volumes cost nothing.
  m_prepareScene.setCollisionVolumes(viewport->m_collisionVolumes);
  // ── B5-B texture-displacement preview surface ──
  // Light knobs (mode / uniform floats / resolved target) from the viewport
  // properties, then the heavy payload straight off the C++ bus (revision-
  // stamped; the attach is diff-guarded so a steady frame costs nothing).
  m_prepareScene.setTexturePreviewSurface(
      viewport->m_texturePreviewMode,
      [&viewport] {
        QVector<float> uniforms;
        uniforms.reserve(viewport->m_texturePreviewUniforms.size());
        for (const QVariant &u : viewport->m_texturePreviewUniforms)
          uniforms.append(float(u.toDouble()));
        return uniforms;
      }(),
      viewport->m_texturePreviewObject, viewport->m_texturePreviewVolume);
  {
    const auto sample = OWzx::TexturePreviewBus::instance().latest(
        viewport->m_texturePreviewObject, viewport->m_texturePreviewVolume);
    m_prepareScene.attachTexturePreviewPayload(sample.data, sample.revision);
  }
  {
    QVector<float> heights;
    heights.reserve(viewport->m_bedExtruderHeights.size());
    for (const QVariant &h : viewport->m_bedExtruderHeights)
      heights.append(float(h.toDouble()));
    m_prepareScene.setExtruderPrintableHeights(heights);
  }
  // P15.1 (COLOR): an extruder-color change alone must re-tint the mesh even
  // when the model data itself did not change; a signature mismatch forces
  // the setModelMeshData re-run below.
  bool extruderColorsChanged = false;
  {
    QString signature;
    for (const QVariant &color : viewport->m_extrudersColors)
      signature += color.toString();
    if (signature != m_extrudersColorsSignature) {
      m_extrudersColorsSignature = signature;
      extruderColorsChanged = true;
    }
  }
  const bool activeFilterChanged =
      (filterActiveSources != m_lastFilterActiveSources)
      || (filterActiveSources && (m_parsedActiveSources != activeObjectIndices));
  const bool needSceneRebuild =
      paintSceneChanged || extruderColorsChanged
      || (incomingTopoRev != m_syncedSceneTopologyRevision)
      || (m_parsedPlateContext != viewport->m_currentPlateIndex)
      || (m_parsedPlateCount != viewport->m_plateCount)
      || activeFilterChanged;
  if (needSceneRebuild) {
    m_instancedModelFrameDirty = true;
    m_lastFilterActiveSources = filterActiveSources;
    m_syncedSceneTopologyRevision = incomingTopoRev;
    m_syncedSceneTransformRevision = incomingXformRev;
    m_parsedPlateContext = viewport->m_currentPlateIndex;
    m_parsedPlateCount = viewport->m_plateCount;
    m_parsedActiveSources = activeObjectIndices;
    m_modelGeneration = viewport->m_modelGeneration;
    m_prepareScene.setPlateContext(viewport->m_currentPlateIndex,
                                   viewport->m_plateCount,
                                   activeObjectIndices);
    m_extrudersColorsParsed.clear();
    m_extrudersColorsParsed.reserve(viewport->m_extrudersColors.size());
    for (const QVariant &value : viewport->m_extrudersColors) {
      const QColor color(value.toString());
      if (color.isValid())
        m_extrudersColorsParsed.append(QVector4D(
            float(color.redF()), float(color.greenF()), float(color.blueF()), 1.0f));
    }
    m_prepareScene.setSceneSnapshot(m_paintScene ? m_paintScene : sceneSnap,
                                    activeObjectIndices,
                                    filterActiveSources,
                                    m_extrudersColorsParsed,
                                    /*expandIndexedToSoup=*/!m_indexedPathArmed,
                                    /*composeWorld=*/!m_indexedPathArmed,
                                    /*metadataOnly=*/m_indexedPathArmed);
    ++m_parsedSceneContentKey;
  } else {
    m_modelGeneration = viewport->m_modelGeneration;
    if (sceneSnap && incomingXformRev != m_syncedSceneTransformRevision) {
      m_syncedSceneTransformRevision = incomingXformRev;
      m_prepareScene.setInstanceTransforms(sceneSnap->extractWorldTransforms());
    }
  }
  const int prevSelectedSourceObjectIndex = m_prepareScene.selectedSourceObjectIndex();
  const QList<int> prevSelectedSourceObjectIndices = m_prepareScene.selectedSourceObjectIndices();
  m_prepareScene.setSelectedSourceObjectIndex(viewport->m_selectedSourceObjectIndex);
  // P15.11 (MULTICENTER): mirror the full multi-selection so the renderer's
  // union paths (gizmo pivot, selection-center sphere, corner-tick highlight)
  // cover every selected object (upstream Selection::get_bounding_box()).
  {
    QList<int> selectedIndices;
    selectedIndices.reserve(viewport->m_selectedSourceObjectIndices.size());
    for (const QVariant &entry : viewport->m_selectedSourceObjectIndices)
      selectedIndices.append(entry.toInt());
    m_prepareScene.setSelectedSourceObjectIndices(selectedIndices);
  }
  // PER-INSTANCE-SEL: mirror the instance-scoped selection row (-1 = object
  // level). The highlight box, gizmo pivot and the instanced-pass brighten
  // filter batches by it.
  const int prevSelectedInstanceIndex = m_prepareScene.selectedInstanceIndex();
  m_prepareScene.setSelectedInstanceIndex(viewport->m_selectedInstanceIndex);
  // Instanced model buffer bakes per-instance selectionParam (1.25x brighten +
  // Fresnel rim); re-arm it whenever selection changes even with a stationary camera.
  if (prevSelectedSourceObjectIndex != m_prepareScene.selectedSourceObjectIndex()
      || prevSelectedSourceObjectIndices != m_prepareScene.selectedSourceObjectIndices()
      || prevSelectedInstanceIndex != m_prepareScene.selectedInstanceIndex()) {
    m_instancedModelFrameDirty = true;
    m_highlightVertexBufferUploaded = false;
  }
  m_prepareScene.setHoveredSourceObjectIndex(viewport->m_hoveredSourceObjectIndex);
  // P15.4 (SELBOX): mirror the gizmo-drag flag. Upstream skips the selection
  // outline while a gizmo runs (if (!m_gizmos.is_running()),
  // GLCanvas3D.cpp:7367); a flag change re-uploads the outline buffer.
  const bool prevGizmoDragging = m_gizmoDragging;
  m_gizmoDragging = viewport->m_gizmoDragging;
  if (m_gizmoDragging != prevGizmoDragging)
    m_highlightVertexBufferUploaded = false;
  // Batch 4B: gizmo hover/drag handle ids + rotate-dial inputs. All of them
  // feed the shared CameraBlock gizmoFx vec4 (hover/drag recolor in the lit
  // grabber shader) or the dynamic dial batches; a change arms the camera
  // channel (kCameraFeedMask includes DirtyCamera) so uploadCameraUniform
  // refreshes gizmoFx the same frame -- never a static-buffer rebuild.
  {
    const int nextHoverHandle = viewport->m_hoveredGizmoHandle;
    const int nextDragHandle = viewport->m_gizmoDragging ? viewport->m_gizmoAxis : 0;
    const int nextDialAxis = (viewport->m_gizmoDragging
                              && viewport->m_gizmoDragMode == RhiViewport::GizmoRotate)
        ? viewport->m_gizmoAxis : 0;
    const float nextSectorStart = viewport->m_gizmoRotateSectorStart;
    const float nextDialAngle = viewport->m_gizmoRotateSnappedAngle;
    if (nextHoverHandle != m_hoveredGizmoHandle
        || nextDragHandle != m_draggedGizmoHandle
        || nextDialAxis != m_gizmoRotateDialAxis
        || nextSectorStart != m_gizmoRotateSectorStart
        || nextDialAngle != m_gizmoRotateDialAngle) {
      m_hoveredGizmoHandle = nextHoverHandle;
      m_draggedGizmoHandle = nextDragHandle;
      m_gizmoRotateDialAxis = nextDialAxis;
      m_gizmoRotateSectorStart = nextSectorStart;
      m_gizmoRotateDialAngle = nextDialAngle;
      m_gizmoRotateDialActive = nextDialAxis != 0;
      m_prepareScene.markCameraDirty();
    }
  }
  const QSize pixelSize = renderTarget() ? renderTarget()->pixelSize() : QSize(int(viewport->width()), int(viewport->height()));
  const float aspect = pixelSize.height() > 0
      ? float(std::max(1, pixelSize.width())) / float(std::max(1, pixelSize.height()))
      : 1.0f;
  m_cameraMvp = viewport->cameraMvp(aspect);
  // v5.15 (MODELLIT): raw world->eye matrix for the gouraud lighting in
  // model_lit.vert (no clip-space correction — lighting is view-relative).
  m_cameraView = viewport->m_camera.viewMatrix();
  // v5.16 (NAVIGATOR): mirror the bottom-left navigator cube state. The rect
  // scales from item-logical to render-target pixels so the cube keeps its
  // 128 logical px footprint at any device pixel ratio. S2: the mirrored
  // inputs are the channel's content key — any change arms DirtyNavigator
  // (the former per-frame rebuild cache moved here; a resize re-arms via the
  // aspect-corrected camera MVP below).
  {
    const NavigatorCube::RectF itemRect = viewport->navigatorRect();
    const float itemW = float(std::max(1.0, viewport->width()));
    const float itemH = float(std::max(1.0, viewport->height()));
    const QSize px = renderTarget() != nullptr ? renderTarget()->pixelSize() : QSize(int(itemW), int(itemH));
    const float sx = float(px.width()) / itemW;
    const float sy = float(px.height()) / itemH;
    NavigatorCube::RectF nextRect;
    nextRect.x = itemRect.x * sx;
    nextRect.y = itemRect.y * sy;
    nextRect.w = itemRect.w * sx;
    nextRect.h = itemRect.h * sy;
    const bool nextEnabled = viewport->m_navigatorEnabled;
    const int nextHoverBox = viewport->m_navigatorHoverBox;
    const QVector3D nextHoverNormal = viewport->m_navigatorHoverFaceNormal;
    const bool rectChanged =
        nextRect.x != m_navigatorRect.x || nextRect.y != m_navigatorRect.y
        || nextRect.w != m_navigatorRect.w || nextRect.h != m_navigatorRect.h;
    if (nextEnabled != m_navigatorEnabled || rectChanged
        || nextHoverBox != m_navigatorHoverBox
        || nextHoverNormal != m_navigatorHoverFaceNormal)
      m_prepareScene.markDirty(PrepareSceneData::DirtyNavigator);
    m_navigatorEnabled = nextEnabled;
    m_navigatorRect = nextRect;
    m_navigatorHoverBox = nextHoverBox;
    m_navigatorHoverFaceNormal = nextHoverNormal;
  }
  // v5.15 (BEDTEX): pick up a pending bed texture path change. S2: the
  // boolean is the documented GUI→render thread handoff; arming the
  // DirtyBedTexture channel here is what makes a texture-only change reach
  // the GPU on the next frame instead of stranding until an unrelated scene
  // dirty flag opens the old scene gate.
  // PREVIEW-BEDTEX 2026-10-19: this is now a PATH-DIFF mirror, not a
  // one-shot latch -- resetPreviewGpuState (fired by window maximize /
  // resize) wipes the loaded texture AND the remembered path, and the GUI
  // never changes the URL again, so the one-shot latch stranded the preview
  // without its branded bed texture for the rest of the session. Diffing
  // the live viewport URL against the renderer-side memory re-arms after
  // every GPU reset for free.
  {
    const QString liveTexPath = viewport->m_bedTextureUrl.toLocalFile();
    if (liveTexPath != m_pendingBedTexturePath
        || (viewport->m_bedTextureDirty && liveTexPath == m_pendingBedTexturePath
            && m_bedTextureImage.isNull() && !liveTexPath.isEmpty())) {
      viewport->m_bedTextureDirty = false;
      m_pendingBedTexturePath = liveTexPath;
      m_bedTextureDirty = true;
      m_prepareScene.markDirty(PrepareSceneData::DirtyBedTexture);
    }
  }
  // PLATEICONS-GL (Q2): pull the icon atlas + ground quad batch through two
  // independent latches (explicit dirty flags -- byte-wise payload
  // comparisons ran on every synchronize). The 2048x2048 atlas image only
  // crosses threads when it was actually re-rasterized; a quad-only hover
  // swap stages just the vertex batch. S2: each pulled half arms its own
  // registry channel, so a hover reaches the GPU the frame it happened
  // regardless of scene dirt.
  if (viewport->m_plateIconAtlasSyncDirty) {
    viewport->m_plateIconAtlasSyncDirty = false;
    m_plateIconAtlasPending = viewport->m_plateIconAtlas;
    m_plateIconAtlasCacheKey = viewport->m_plateIconAtlas.cacheKey();
    m_plateIconAtlasUploadPending = true;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPlateIconAtlas);
  }
  if (viewport->m_plateIconQuadSyncDirty) {
    viewport->m_plateIconQuadSyncDirty = false;
    m_plateIconQuadBytesSync = viewport->m_plateIconQuadBytes;
    m_plateIconQuadUploadPending = true;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPlateIconQuads);
  }

  // v5.16 (BEDMODEL/BEDTYPE-TEX) + Batch 4B: bed_model stream + bed-type
  // gates. The bed MODEL no longer bakes the current plate's grid offset --
  // the cached bake covers EVERY plate and re-bakes only when the STL
  // generation or the plate LAYOUT (count / bed size / origin) changes, so
  // a plate switch neither re-parses the stream nor re-uploads the mesh.
  // The current-plate grid offset still anchors the BBL bed-type strips.
  {
    // P15.9 (PLATEANCHOR): the current-plate grid offset comes from the
    // shared PrepareSceneData::plateGridOffset helper (same layout as the
    // bed geometry and the RhiViewport plateAnchors projection).
    const int plateCount = viewport->m_plateCount;
    const int plateIndex = plateCount > 0 ? viewport->m_currentPlateIndex : 0;
    float offsetXF = 0.0f;
    float offsetZF = 0.0f;
    PrepareSceneData::plateGridOffset(plateIndex, plateCount,
                                      viewport->m_bedWidth,
                                      viewport->m_bedDepth,
                                      offsetXF, offsetZF);
    m_bedTypePlateOffsetX = offsetXF;
    m_bedTypePlateOffsetZ = offsetZF;

    // S2 + Batch 4B: the arm key is the bake key (generation + layout), NOT
    // the current-plate offset. m_lastBedModelGridOffset* now only tracks
    // the BBL strip anchor for diagnostics.
    const quint64 incomingBakeKey = OWzx::BedSurfaceLayout::bedModelBakeKey(
        viewport->m_bedModelGeneration,
        plateCount > 0 ? plateCount : 1,
        viewport->m_bedWidth, viewport->m_bedDepth,
        viewport->m_bedOriginX, viewport->m_bedOriginY);
    if (viewport->m_bedModelGeneration != m_bedModelGeneration
        || incomingBakeKey != m_syncedBedModelBakeKey) {
      m_bedModelGeneration = viewport->m_bedModelGeneration;
      m_bedModelMeshBytes = viewport->m_bedModelMeshData;
      m_syncedBedModelBakeKey = incomingBakeKey;
      m_bedModelUploaded = false;
      m_prepareScene.markDirty(PrepareSceneData::DirtyBedModel);
    }
    const bool typeActive = viewport->m_bedTypeTexturesActive;
    if (typeActive != m_bedTypeActive
        || viewport->m_bedCaliLinesActive != m_bedCaliActive
        || viewport->m_bedTypeImagesDir != m_bedTypeImagesDir) {
      m_bedTypeActive = typeActive;
      m_bedCaliActive = viewport->m_bedCaliLinesActive;
      m_bedTypeImagesDir = viewport->m_bedTypeImagesDir;
      releaseBedTypeParts();
      m_prepareScene.markDirty(PrepareSceneData::DirtyBedTypeParts);
    }
    if (viewport->m_currentPlateBedType != m_bedTypeIndex) {
      m_bedTypeIndex = viewport->m_currentPlateBedType;
      // Different bed type -> different part set; drop the stale quads.
      releaseBedTypeParts();
      m_prepareScene.markDirty(PrepareSceneData::DirtyBedTypeParts);
    }
  }
  if (viewport->m_cameraDirty) {
    m_prepareScene.markCameraDirty();
    viewport->m_cameraDirty = false;
  }
  // P15.3 (OUTOFBED): upstream _render_background swaps the background to
  // ERROR_BG_LIGHT_COLOR {0.753, 0.192, 0.039} while any model-part volume
  // sits outside the print volume (GLCanvas3D.cpp:7069-7097, _is_any_volume_outside;
  // error color defined at :84-85, identical in the dark theme).
  // PREVIEW-ALIGN 2026-10-19: the preview canvas uses the upstream light
  // background (DEFAULT_BG_LIGHT_COLOR {0.906,0.906,0.906}, GLCanvas3D.cpp:93
  // -- user ruling: preview matches the upstream screenshot) so the DUMMY
  // gray solid print reads like upstream. NOTE: the upstream
  // anyVolumeOutside error-red swap applies to MODEL volumes only
  // (_is_any_volume_outside); a gcode-only session has no volumes, and its
  // presentation macro legitimately travels past the plate edge, so the
  // preview background keeps the plain surface (never the error-red swap).
  // F8 (R1B-03): the preview viewport follows the theme like the prepare
  // viewport — the unconditional light pin predated the dark theme and left
  // a glaring light canvas in dark mode.
  const QColor prevClearColor = m_clearColor;
  if (m_canvasType == RhiViewport::CanvasPreview)
    m_clearColor = ThemeState::instance().isDark() ? QColor(54, 54, 56)
                                                   : QColor(231, 231, 231);
  else if (m_prepareScene.anyVolumeOutside())
    m_clearColor = QColor(int(0.753f * 255.0f), int(0.192f * 255.0f), int(0.039f * 255.0f));
  else if (!ThemeState::instance().isDark())
    // 2026-10-26 pixel audit: the light theme's prepare viewport matches the
    // upstream light background (same value as the preview branch; the old
    // vp-5 pin predated the light theme recalibration).
    m_clearColor = QColor(231, 231, 231);
  else
    // vp-5 (VIEWBG): design-reference clear color #363638 (prepare_ref.png
    // background sampling rgb(54,54,56)); the former QColor(86,87,93) read
    // ~32 gray levels too bright against the adjudicated target.
    m_clearColor = QColor(54, 54, 56);
  if (m_clearColor != prevClearColor)
    m_prepareScene.markDirty(PrepareSceneData::DirtyNavigator);

  // ── Phase 26: Preview segment pipeline — store preview data + control props ──
  // Revision numbers are local to a store. A different store can publish a
  // different immutable package with the same revision.
  const quint64 incomingPreviewRev = previewSnap ? previewSnap->revision : 0;
  const quint64 incomingPreviewGeomRev = previewSnap ? previewSnap->geometryRevision : 0;
  if (m_syncedPreviewRevision != incomingPreviewRev || m_previewSnapshot != previewSnap) {
    const bool prevGeometryChanged =
        (m_syncedPreviewGeometryRevision != incomingPreviewGeomRev)
        || !m_previewSnapshot || !previewSnap
        || m_previewSnapshot->package != previewSnap->package;
    m_syncedPreviewRevision = incomingPreviewRev;
    m_previewSnapshot = previewSnap;
    // Batch 3A: the ghost-shell raft offset rides the package (upstream
    // SlicingParameters::object_print_z_min; shells raise by it when raft
    // layers are active, GCodeViewer.cpp:3146-3155).
    m_shellZOffsetMm = previewSnap && previewSnap->package
        ? previewSnap->package->shellZOffsetMm : 0.f;
    if (previewSnap && previewSnap->package) {
      if (prevGeometryChanged) {
        m_syncedPreviewGeometryRevision = incomingPreviewGeomRev;
        m_previewData.clear();
        resetPreviewGpuState(false);
        // Build only on the first visible preview draw, outside the Qt Quick
        // sync barrier. Other canvases can observe intermediate publications.
        m_previewInstancedMode = true;
      } else {
        m_previewUniformDirty = true;
        m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewSegment);
      }
    } else {
      m_syncedPreviewGeometryRevision = incomingPreviewGeomRev;
      m_previewData = previewSnap ? previewSnap->packedGcv1Data : QByteArray{};
      parsePreviewSegments();
      qInfo("[RHI] preview payload bytes=%d vertices=%u spans=%d",
            int(m_previewData.size()),
            m_previewSegmentVertexCount,
            int(m_previewDrawSpans.size()));
    }
  }
  if (canvasTypeChanged && m_canvasType != RhiViewport::CanvasPreview
      && m_previewGpuCache.active()) {
    // A hidden preview is subject to the same budget as other inactive plates.
    m_previewGpuCache.deactivate();
    m_previewFirstFrameDone = false;
  }
  const int prevLayerMin = m_layerMin;
  const int prevLayerMax = m_layerMax;
  const int prevMoveEnd = m_moveEnd;
  const bool prevShowTravel = m_showTravelMoves;
  const int prevGcodeViewMode = m_gcodeViewMode;
  m_layerMin = viewport->m_layerMin;
  m_layerMax = viewport->m_layerMax;
  // Q3 (CAP-GATE): arm the sequential-range cap channel through the pure
  // seam PrepareSceneData::previewCapUploadArmed -- only a REAL moveEnd
  // change or a known-stale GPU-side cap (renderer boot, or the
  // resetPreviewGpuState above that a payload swap just ran) arms it. The
  // former unconditional arm neutered the change detection: every playback
  // frame with moveEnd > 0 re-ran rebuildPreviewCap's linear span scan and
  // re-uploaded the cap buffer even with the slider parked.
  if (PrepareSceneData::previewCapUploadArmed(viewport->m_moveEnd, m_moveEnd,
                                              m_previewCapMoveEnd))
    m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewCap);
  m_moveEnd = viewport->m_moveEnd;
  m_showTravelMoves = viewport->m_showTravelMoves;
  m_gcodeViewMode = viewport->m_gcodeViewMode;
  // Batch 3A: a slider/view-options change now only refreshes the 1KB
  // PreviewBlock UBO -- the per-instance filtering lives in the line/marker
  // vertex shaders, so no CPU span walk and no buffer re-upload happen here.
  if (m_previewInstancedMode
      && (m_layerMin != prevLayerMin || m_layerMax != prevLayerMax
          || m_moveEnd != prevMoveEnd || m_showTravelMoves != prevShowTravel
          || m_gcodeViewMode != prevGcodeViewMode)) {
    m_previewUniformDirty = true;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewSegment);
  }

  // ── Phase 238 (PREV-02): tool-marker state mirrored from RhiViewport.
  // markerX/Y/Z + showMarker already existed as Q_PROPERTYs (bound to
  // previewVm.toolX/Y/Z in PreviewPage.qml, updated on every playback tick by
  // PreviewViewModel::updateToolPositionData) but were never consumed. A
  // position or visibility change arms the DirtyToolMarker channel (S2: the
  // visibility compare also covers a parked marker whose showMarker flips —
  // the old flag-only path missed that toggle until the next move).
  const bool prevShowMarker = m_showMarker;
  m_markerX = viewport->m_markerX;
  m_markerY = viewport->m_markerY;
  m_markerZ = viewport->m_markerZ;
  m_showMarker = viewport->m_showMarker;
  // Batch 3A: ghost-shell visibility toggle (PreviewPage options panel ->
  // PreviewViewModel.showShells -> this renderer gate).
  m_showShells = viewport->m_showShells;
  if (m_markerX != m_lastMarkerX || m_markerY != m_lastMarkerY
      || m_markerZ != m_lastMarkerZ || m_showMarker != prevShowMarker)
  {
    m_lastMarkerX = m_markerX;
    m_lastMarkerY = m_markerY;
    m_lastMarkerZ = m_markerZ;
    // Batch 4A (transform-only nozzle): a move re-arms ONLY the 16-byte
    // NozzleBlock offset UBO write. The static nozzle mesh uploads once per
    // device and is never rebuilt on playback ticks -- the old code cleared
    // m_toolMarkerBufferUploaded here, which rebuilt vertices +
    // uploadStaticBuffer every 24ms of playback.
    m_nozzleOffsetDirty = true;
    m_prepareScene.markDirty(PrepareSceneData::DirtyToolMarker);
  }

  m_conflictActive = viewport->m_conflictActive;
  m_conflictHeightMm = viewport->m_conflictHeightMm;
  if (m_conflictActive != m_lastConflictActive
      || !qFuzzyCompare(m_conflictHeightMm, m_lastConflictHeightMm))
  {
    m_lastConflictActive = m_conflictActive;
    m_lastConflictHeightMm = m_conflictHeightMm;
    m_conflictPlaneBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyToolMarker);
  }

  // ── Phase 67: Gizmo state pipeline ──
  // Read gizmoMode/cutAxis/cutPosition from the viewport item and compute
  // gizmoCenter from the selected object's AABB. setGizmoMode already calls
  // update() on the item (RhiViewport.cpp:321), so this synchronize runs on
  // the next frame after any QML state change. The diagnostic log fires only
  // on actual state deltas to avoid spamming once per frame.
  const int prevGizmoMode = m_gizmoMode;
  const int prevCutAxis = m_cutAxis;
  const float prevCutPosition = m_cutPosition;
  const bool prevCutPlaneFlipped = m_cutPlaneFlipped;
  const QVector3D prevGizmoCenter = m_gizmoCenter;
  m_gizmoMode = viewport->m_gizmoMode;
  const QString prevSidebarField = m_sidebarField;
  const bool prevUniformScale = m_uniformScale;
  m_sidebarField = viewport->m_sidebarField;
  m_uniformScale = viewport->m_uniformScale;
  // P15.11 (SIDEBAR-LOCAL-AXES): mirror the selected object's local-axis
  // orientation for the sidebar hint arrows ({rx, ry, rz} degrees, slic3r
  // frame; empty list = identity). A change rebuilds the shared gizmo buffer
  // together with the field/scale changes so the arrows re-orient on the
  // next frame after a selection change (Selection.cpp:2003-2020).
  const QVector3D prevHintLocalRotation = m_hintLocalRotationDegrees;
  const int prevCoordinatesType = m_coordinatesType;
  m_hintLocalRotationDegrees =
      viewport->m_hintLocalRotation.size() >= 3
          ? QVector3D(viewport->m_hintLocalRotation.at(0).toFloat(),
                      viewport->m_hintLocalRotation.at(1).toFloat(),
                      viewport->m_hintLocalRotation.at(2).toFloat())
          : QVector3D(0.f, 0.f, 0.f);
  m_coordinatesType = viewport->m_coordinatesType;
  if (m_sidebarField != prevSidebarField || m_uniformScale != prevUniformScale
      || m_hintLocalRotationDegrees != prevHintLocalRotation
      || m_coordinatesType != prevCoordinatesType)
  {
    m_gizmoVertexBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyGizmoBuffer);
  }
  m_cutAxis = viewport->m_cutAxis;
  m_cutPosition = viewport->m_cutPosition;
  m_cutPlaneFlipped = viewport->m_cutPlaneFlipped;
  if (m_cutPlaneFlipped != prevCutPlaneFlipped)
    m_cutPlaneDirty = true; // flip changes the shared frame's normal/v
  m_gizmoCenter = computeGizmoCenter();
  m_cameraEye = viewport->m_camera.eye();
  // The 0.75 mm selection-center sphere now lives in its own world-space
  // buffer (m_selectionCenterBuffer) rendered without camera-distance scaling,
  // so only a selection-center position change updates that tiny buffer and
  // zooming/orbiting never rebuilds the static gizmo vertex buffer.
  if (m_gizmoCenter != prevGizmoCenter) {
    m_selectionCenterBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyGizmoBuffer);
  }
  if (m_gizmoMode != prevGizmoMode || m_cutAxis != prevCutAxis ||
      !qFuzzyCompare(m_cutPosition, prevCutPosition) ||
      m_gizmoCenter != prevGizmoCenter)
  {
    qInfo("[RHI] gizmo state: mode=%d cutAxis=%d cutPos=%.3f center=(%.2f,%.2f,%.2f)",
          m_gizmoMode, m_cutAxis, double(m_cutPosition),
          double(m_gizmoCenter.x()), double(m_gizmoCenter.y()), double(m_gizmoCenter.z()));
  }
  if (modelGenerationChanged ||
      m_gizmoMode != prevGizmoMode || m_cutAxis != prevCutAxis ||
      !qFuzzyCompare(m_cutPosition, prevCutPosition) ||
      prevSelectedSourceObjectIndex != m_prepareScene.selectedSourceObjectIndex() ||
      m_gizmoCenter != prevGizmoCenter)
  {
    m_cutPlaneDirty = true;
    m_cutPlaneFillBufferUploaded = false;
    m_cutPlaneOutlineBufferUploaded = false;
  }

  // Phase 92 (ASMMEASURE-02): mirror the two Assembly-measure selection indices
  // and force an overlay re-upload when they change OR the gizmo mode flips
  // to/from GizmoAssemblyMeasure (19). This closes the re-render loop:
  // selection change -> viewmodel stateChanged -> QML binding ->
  // RhiViewport setter -> update() -> synchronize() copies here ->
  // uploadAssemblyMeasureBuffers rebuilds the overlay.
  m_assemblyMeasureSelectedA = viewport->m_assemblyMeasureSelectedA;
  m_assemblyMeasureSelectedB = viewport->m_assemblyMeasureSelectedB;
  if (m_assemblyMeasureSelectedA != m_assemblyMeasureLastSelectedA
      || m_assemblyMeasureSelectedB != m_assemblyMeasureLastSelectedB
      || m_gizmoMode != prevGizmoMode)
  {
    m_assemblyMeasureLastSelectedA = m_assemblyMeasureSelectedA;
    m_assemblyMeasureLastSelectedB = m_assemblyMeasureSelectedB;
    m_assemblyMeasureLineBufferUploaded = false;
    m_assemblyMeasureTriBufferUploaded = false;
    m_assemblyMeasureValueBufferUploaded = false;
  }

  const bool prevShowWipeTower = m_showWipeTower;
  const float prevWipeTowerWidth = m_wipeTowerWidth;
  const float prevWipeTowerDepth = m_wipeTowerDepth;
  const float prevWipeTowerHeight = m_wipeTowerHeight;
  const float prevWipeTowerX = m_wipeTowerX;
  const float prevWipeTowerZ = m_wipeTowerZ;
  const bool prevWipeTowerHasRealMesh = m_wipeTowerHasRealMesh;
  const std::vector<float> prevWipeTowerMeshVertices = m_wipeTowerMeshVertices;
  m_showWipeTower = viewport->m_showWipeTower;
  m_wipeTowerWidth = viewport->m_wipeTowerWidth;
  m_wipeTowerDepth = viewport->m_wipeTowerDepth;
  m_wipeTowerHeight = viewport->m_wipeTowerHeight;
  m_wipeTowerX = viewport->m_wipeTowerX;
  m_wipeTowerZ = viewport->m_wipeTowerZ;
  // Phase 109 (WTMESH-05): pull the Option B real-mesh state from the viewport
  // item. The mesh vertices are flattened XYZ triples (libslic3r world frame);
  // the builder applies the upstream Y -> Qt Z transform. The dirty-flag
  // comparison uses size + content equality so a re-slice that produces the
  // same hull does NOT trigger a rebuild, but a real change does.
  m_wipeTowerHasRealMesh = viewport->m_wipeTowerHasRealMesh;
  m_wipeTowerMeshVertices = viewport->m_wipeTowerMeshVertices;
  if (m_showWipeTower != prevShowWipeTower ||
      !qFuzzyCompare(m_wipeTowerWidth, prevWipeTowerWidth) ||
      !qFuzzyCompare(m_wipeTowerDepth, prevWipeTowerDepth) ||
      !qFuzzyCompare(m_wipeTowerHeight, prevWipeTowerHeight) ||
      !qFuzzyCompare(m_wipeTowerX, prevWipeTowerX) ||
      !qFuzzyCompare(m_wipeTowerZ, prevWipeTowerZ) ||
      m_wipeTowerHasRealMesh != prevWipeTowerHasRealMesh ||
      m_wipeTowerMeshVertices != prevWipeTowerMeshVertices)
  {
    m_wipeTowerDirty = true;
    m_wipeTowerBufferUploaded = false;
  }

  // Phase 121 (PAINT-02/PAINT-03): mirror the paint overlay payload + brush
  // params from the viewport item. The payload is the EditorViewModel byte
  // stream (world-transformed painted facets); brush fields drive the sphere
  // cursor. A change to the payload forces an overlay re-upload; the brush
  // cursor re-uploads when its inputs change (handled in renderBrushCursor).
  const QByteArray prevClearanceOutline = m_sequentialClearanceOutline;
  const QByteArray prevClearanceFill = m_sequentialClearanceFill;
  const QByteArray prevHeightFill = m_sequentialHeightFill;
  const bool prevClearanceActive = m_sequentialClearanceActive;
  const bool prevClearancePreviewMode = m_sequentialClearancePreviewMode;
  m_sequentialClearanceOutline = viewport->m_sequentialClearanceOutline;
  m_sequentialClearanceFill = viewport->m_sequentialClearanceFill;
  m_sequentialHeightFill = viewport->m_sequentialHeightFill;
  m_sequentialClearanceActive = viewport->m_sequentialClearanceActive;
  m_sequentialClearancePreviewMode = viewport->m_sequentialClearancePreviewMode;
  if (prevClearanceOutline != m_sequentialClearanceOutline ||
      prevClearanceFill != m_sequentialClearanceFill ||
      prevHeightFill != m_sequentialHeightFill ||
      prevClearanceActive != m_sequentialClearanceActive ||
      prevClearancePreviewMode != m_sequentialClearancePreviewMode)
    m_prepareScene.markDirty(PrepareSceneData::DirtySequentialClearance);

  const quint64 prevPaintOverlayGen = m_paintOverlayGeneration;
  const QVariantList prevExtrudersColors = m_extrudersColors;
  const auto previousPlane = m_paintPlane;
  const bool prevPaintOverhangsOnly = m_paintOnOverhangsOnly;
  const float prevPaintOverhangAngle = m_paintOverhangAngle;
  const float prevBrushRadius = m_brushRadius;
  const int prevBrushCursorType = m_brushCursorType;
  const int prevMmuPaintTool = m_mmuPaintTool;
  const double prevBrushHeightRange = m_brushHeightRange;
  const int prevBrushButtonState = m_brushButtonState;
  const QVector3D prevBrushWorldNormal = m_brushCursorWorldNormal;
  const QVector3D prevBrushWorldHit = m_brushCursorWorldHit;
  const bool prevBrushHasHit = m_brushCursorHasHit;
  if (viewport->m_paintOverlayGeneration != m_paintOverlayGeneration) {
    m_paintOverlayData = viewport->m_paintOverlayData;
    m_paintOverlayGeneration = viewport->m_paintOverlayGeneration;
  }
  m_extrudersColors = viewport->m_extrudersColors;
  m_paintPlane = section.plane();
  m_paintOnOverhangsOnly = viewport->m_paintOnOverhangsOnly;
  m_paintOverhangAngle = viewport->m_paintOverhangAngle;
  m_brushRadius = viewport->m_brushRadius;
  m_brushCursorType = viewport->m_brushCursorType;
  m_mmuPaintTool = viewport->m_mmuPaintTool;
  m_brushHeightRange = viewport->m_brushHeightRange;
  m_paintState = viewport->m_paintState;
  m_brushButtonState = viewport->m_brushButtonState;
  m_brushCursorWorldHit = viewport->m_brushCursorWorldHit;
  m_brushCursorWorldNormal = viewport->m_brushCursorWorldNormal;
  m_brushCursorHasHit = viewport->m_brushCursorHasHit;
  if (m_paintOverlayGeneration != prevPaintOverlayGen
      || m_extrudersColors != prevExtrudersColors
      || m_gizmoMode != prevGizmoMode) {
    m_paintOverlayBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPaintOverlay);
  }
  if (previousPlane != m_paintPlane
      || m_paintOnOverhangsOnly != prevPaintOverhangsOnly
      || !qFuzzyCompare(m_paintOverhangAngle, prevPaintOverhangAngle)
      || m_gizmoMode != prevGizmoMode) {
    m_prepareScene.markDirty(PrepareSceneData::DirtyCameraUniform);
  }
  // S2 (PAINT-03): the brush cursor's content key is its mirrored input set
  // (surface hit / normal / radius / cursor type / MMU tool / height
  // range / button state). A parked cursor stays untouched.
  if (m_brushRadius != prevBrushRadius || m_brushCursorType != prevBrushCursorType
      || m_mmuPaintTool != prevMmuPaintTool
      || !qFuzzyCompare(m_brushHeightRange, prevBrushHeightRange)
      || m_brushButtonState != prevBrushButtonState
      || m_brushCursorHasHit != prevBrushHasHit
      || (m_brushCursorHasHit && (m_brushCursorWorldHit != prevBrushWorldHit
                                  || m_brushCursorWorldNormal != prevBrushWorldNormal))
      || m_gizmoMode != prevGizmoMode)
    m_prepareScene.markDirty(PrepareSceneData::DirtyBrushCursor);

  // Phase HOLLOW: drain-hole marker byte stream (same pipe as paint overlay).
  const QByteArray prevHollowMarker = m_hollowMarkerData;
  m_hollowMarkerData = viewport->m_hollowMarkerData;
  if (m_hollowMarkerData != prevHollowMarker) {
    m_hollowMarkerBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyHollowMarker);
  }

  // AU-3: brim-ear marker byte stream (same pipe as hollow).
  const QByteArray prevBrimEarsMarker = m_brimEarsMarkerData;
  m_brimEarsMarkerData = viewport->m_brimEarsMarkerData;
  if (m_brimEarsMarkerData != prevBrimEarsMarker) {
    m_brimEarsMarkerBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyBrimEarsMarker);
  }
  const QVariantList prevVlhOverlay = m_variableLayerHeightOverlayData;
  m_variableLayerHeightOverlayData = viewport->m_variableLayerHeightOverlayData;
  if (m_variableLayerHeightOverlayData != prevVlhOverlay) {
    m_variableLayerHeightOverlayUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPaintOverlay); // reuse overlay upload path trigger
  }

  // v5.13: connector-pin marker byte stream (same pipe pattern).
  const QByteArray prevAdvCutMarker = m_advancedCutMarkerData;
  m_advancedCutMarkerData = viewport->m_advancedCutMarkerData;
  if (m_advancedCutMarkerData != prevAdvCutMarker) {
    m_advancedCutMarkerBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyAdvancedCutMarker);
  }

  // 5.2 B6: contour part overlay byte stream (same pipe pattern).
  const QByteArray prevCutContourOverlay = m_cutContourOverlayData;
  m_cutContourOverlayData = viewport->m_cutContourOverlayData;
  if (m_cutContourOverlayData != prevCutContourOverlay) {
    m_cutContourOverlayBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyCutContourOverlay);
  }

  // Phase 240 (GIZ-05): measure overlay line stream (same pipe pattern).
  const QByteArray prevMeasureOverlay = m_measureOverlayData;
  m_measureOverlayData = viewport->m_measureOverlayData;
  if (m_measureOverlayData != prevMeasureOverlay) {
    m_measureOverlayBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyMeasureOverlay);
  }

  // Phase 240 (GIZ-03): flatten hover facet stream (same pipe pattern).
  const QByteArray prevFlattenHover = m_flattenHoverData;
  m_flattenHoverData = viewport->m_flattenHoverData;
  if (m_flattenHoverData != prevFlattenHover) {
    m_flattenHoverBufferUploaded = false;
    m_prepareScene.markDirty(PrepareSceneData::DirtyFlattenHover);
  }

  // Phase 240 (GIZ-04): cut-plane tilt + gizmo-mode rotation state. A change
  // to either rotation or the plane grab state marks the cut plane dirty so
  // the rotated quad re-uploads.
  const float prevCutRotX = m_cutRotationX;
  const float prevCutRotY = m_cutRotationY;
  const float prevCutRotZ = m_cutRotationZ;
  m_cutRotationX = viewport->m_cutRotationX;
  m_cutRotationY = viewport->m_cutRotationY;
  m_cutRotationZ = viewport->m_cutRotationZ;
  if (!qFuzzyCompare(prevCutRotX, m_cutRotationX)
      || !qFuzzyCompare(prevCutRotY, m_cutRotationY)
      || !qFuzzyCompare(prevCutRotZ, m_cutRotationZ))
    m_cutPlaneDirty = true;

  // Render-side per-role visibility mask (no repack). The viewport carries a
  // 20-element QVariantList of bools indexed by canonical libvgcode role; convert
  // to QVector<bool> for the draw-range skip check. Missing entries default visible.
  const QVector<bool> prevRoleVisibility = m_roleVisibility;
  if (viewport->m_roleVisibility.size() >= 20)
  {
    m_roleVisibility.resize(20);
    for (int i = 0; i < 20; ++i)
      m_roleVisibility[i] = viewport->m_roleVisibility.at(i).toBool();
  }
  else
  {
    m_roleVisibility.clear();
  }
  if (m_previewInstancedMode && m_roleVisibility != prevRoleVisibility) {
    m_previewUniformDirty = true;
    m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewSegment);
  }

  // Phase 95 (THUMBCAP-03) + MP-THUMB: mirror ONE queued thumbnail capture
  // request per synchronize from the item (GUI thread) to the renderer, and
  // only while the renderer is idle (no capture armed, no readback in
  // flight). Mirrors the m_fitRequestCount/m_viewPreset pattern: the item
  // keeps the FIFO queue, the renderer keeps a single active request. The
  // former single-slot copy overwrote itself when a multi-plate sweep queued
  // plates 0..N-1 in one tick, silently capturing only the last plate.
  RhiViewport::pruneThumbnailQueue(viewport->m_thumbnailQueue,
                                   viewport->m_plateCount);
  if (!viewport->m_thumbnailQueue.isEmpty()
      && !m_thumbnailRequestPending && !m_thumbnailReadbackInFlight) {
    const RhiViewport::ThumbnailRequest request =
        viewport->m_thumbnailQueue.takeFirst();
    m_thumbnailRequestPending = true;
    m_thumbnailPlateIndex = request.plateIndex;
    m_thumbnailVariant = request.variant;
    m_thumbnailSize = request.size;
    // MP-THUMB layer 2: the capture camera must frame the CAPTURED plate's
    // grid cell (upstream select_plate_view + zoom_to_box), not the live
    // viewport pose — with 7 plates the live pose looks at the current
    // plate, so every non-current capture came out blank / neighbor-shifted.
    // A plate thumbnail has a square canvas with no preview overlays.
    m_thumbnailCameraMvp = RhiViewport::thumbnailCameraMvpForPlate(
        viewport->m_camera, request.plateIndex, viewport->m_plateCount,
        viewport->m_bedWidth, viewport->m_bedDepth, viewport->m_bedOriginX,
        viewport->m_bedOriginY, viewport->m_bedShapeType,
        viewport->m_bedDiameter);
    m_thumbnailCameraMvpValid = true;
  } else if (m_thumbnailRequestPending && !m_thumbnailCameraMvpValid) {
    // A capture armed by an earlier frame but not yet rendered (e.g. the RT
    // build failed once): give it a plate-framed MVP for its own plate too.
    m_thumbnailCameraMvp = RhiViewport::thumbnailCameraMvpForPlate(
        viewport->m_camera, m_thumbnailPlateIndex, viewport->m_plateCount,
        viewport->m_bedWidth, viewport->m_bedDepth, viewport->m_bedOriginX,
        viewport->m_bedOriginY, viewport->m_bedShapeType,
        viewport->m_bedDiameter);
    m_thumbnailCameraMvpValid = true;
  }

  // Cache the item pointer only for queued GUI-thread delivery. It is never
  // dereferenced for render-side state.
  m_viewportItem = viewport;

  // ── S2: end-of-synchronize change-key → registry conversion ─────────────
  // The synchronize-local change keys (m_cutPlaneDirty / m_wipeTowerDirty,
  // set by the input compares above) arm their registry channels. The flags
  // themselves are consumed by the upload functions' internal gates (which
  // rebuild from the changed inputs) and reset there on success — so a
  // failed upload retries with the flag still armed, and render()'s single
  // rule reads only the registry. On the preview canvas these channels never
  // route (the upload functions never run, so the flags would never reset):
  // skip the mark so the stored word cannot accumulate unroutable bits.
  if (m_canvasType != RhiViewport::CanvasPreview) {
    if (m_cutPlaneDirty)
      m_prepareScene.markDirty(PrepareSceneData::DirtyCutPlane);
    if (m_wipeTowerDirty)
      m_prepareScene.markDirty(PrepareSceneData::DirtyWipeTower);
  }
}

