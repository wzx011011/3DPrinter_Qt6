#include "RhiViewport.h"

#ifdef Q_OS_MACOS
#include <malloc/malloc.h>
#endif
#include "RhiViewportRenderer.h"

#include "core/services/PreviewRenderPackage.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoMath.h"
#include "core/rendering/NavigatorCube.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCursor>
#include <QHoverEvent>
#include <QImage>
#include <QMatrix4x4>
#include <QNativeGestureEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSvgRenderer>
#include <QTimer>
#include <QVector4D>
#include <QWheelEvent>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

RhiViewport::RhiViewport(QQuickItem *parent)
    : QQuickRhiItem(parent)
{
  connect(&m_paintSection, &OWzx::PaintSection::fillChanged, this, [this] { update(); });
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  setMirrorVertically(true);
  // EXPERIMENT: MSAA sample count > 1 to trigger QQuickRhiItem internal
  // depth-stencil buffer creation (QQuickRhiItem has no public depth buffer
  // API; this is the only known trigger). Remove if depth test proves
  // unworkable or MSAA visual/perf cost is unacceptable.
  // MSAA 4x helps edge quality but multiplies the per-frame bandwidth budget;
  // at multi-million-vertex scenes it is the difference between 120 Hz and
  // jank on some GPUs. OWZX_MSAA=<n> overrides (benchmark ablation / quality
  // tradeoff); default keeps the established 4x look.
  const int msaaEnv = qEnvironmentVariable("OWZX_MSAA").toInt();
  setSampleCount(msaaEnv >= 1 ? msaaEnv : 4);
  // Default: all 20 canonical libvgcode extrusion roles visible so renderer-side
  // filtering is a no-op until QML binds Plan 03's UI (matches upstream defaults).
  m_roleVisibility.reserve(20);
  for (int i = 0; i < 20; ++i)
    m_roleVisibility.append(true);
  // P14 (CAM-PARITY): seed the camera scene box from the member defaults so
  // the zoom bounds and target validation hold before QML binds the bed.
  updateSceneExtent();
  // Ensure default 220x220 single-plate scenes (where QML bindings match
  // member defaults and setter early-returns trigger) build plate icons +
  // atlas on frame 1 instead of staying invisible until a later resize.
  rebuildPlateIcons();
  // Interactive camera LOD1 settle timer: restores crisp LOD0 120 ms after
  // camera orbit, pan, or zoom finishes.
  m_cameraSettleTimer = new QTimer(this);
  m_cameraSettleTimer->setSingleShot(true);
  m_cameraSettleTimer->setInterval(120);
  connect(m_cameraSettleTimer, &QTimer::timeout, this, [this]() {
    if (m_cameraInteracting) {
      m_cameraInteracting = false;
      emit cameraInteractingChanged();
      update();
    }
  });

  // OWZX-BENCH (2026-11-09): env-gated performance tools, no-op unless the
  // variables are set. OWZX_AUTO_ORBIT=1 drives the orbit path at ~60 Hz so
  // frame pacing can be measured without synthetic OS input (TCC blocks
  // CGEvent posting from this environment). OWZX_FRAME_STATS=1 logs per-frame
  // render timings and a p50/p95 summary per interval.
  if (qEnvironmentVariableIsSet("OWZX_AUTO_ORBIT")) {
    auto *orbitTimer = new QTimer(this);
    connect(orbitTimer, &QTimer::timeout, this, [this]() {
      applyCameraOrbit(2.0f, 1.0f);
    });
    orbitTimer->start(16);
  }
  if (qEnvironmentVariableIsSet("OWZX_FRAME_STATS")) {
    // OWZX-BENCH: one-shot framebuffer proof — capture the rendered frame
    // through the real readback path and dump it for pixel analysis when
    // OWZX_THUMB_DUMP is set.
    if (qEnvironmentVariableIsSet("OWZX_THUMB_DUMP")) {
      auto *capTimer = new QTimer(this);
      capTimer->setSingleShot(true);
      connect(capTimer, &QTimer::timeout, this, [this]() {
        requestThumbnailCapture(0, 256, 0);
      });
      capTimer->start(6000);
    }
  }
  // S6: follow the process-wide theme flag (seeded by the merged chain's
  // single dispatch point, BackendContext::applyTheme, before QML loads).
  // A flip re-rasters the icon atlas with the other SVG variant set + label
  // pen color (one 2048² raster + one re-upload, user-initiated cadence).
  connect(&ThemeState::instance(), &ThemeState::darkChanged, this, [this]()
          {
            m_plateIconAtlasDirty = true;
            rebuildPlateIcons();
            emit darkThemeChanged();
          });
}

QQuickRhiItemRenderer *RhiViewport::createRenderer()
{
  return new RhiViewportRenderer();
}

void RhiViewport::resetCameraGesture()
{
  m_cameraHoverAction = OWzx::CameraNavigation::Disabled;
  m_cameraPanAnchor.reset();
  m_ctrlRotationCenter.reset();
}

bool RhiViewport::event(QEvent *event)
{
  if (event->type() == QEvent::KeyRelease) {
    const int key = static_cast<QKeyEvent *>(event)->key();
    if ((key == Qt::Key_Alt && m_cameraHoverAction == OWzx::CameraNavigation::Rotate)
        || (key == Qt::Key_Shift && m_cameraHoverAction == OWzx::CameraNavigation::Pan))
      resetCameraGesture();
  } else if (event->type() == QEvent::FocusOut || event->type() == QEvent::WindowDeactivate) {
    resetCameraGesture();
  } else if (event->type() == QEvent::NativeGesture) {
    auto *gesture = static_cast<QNativeGestureEvent *>(event);
    // Qt delivers incremental degrees and magnification deltas. Its position
    // and delta are in the same logical pixels as the item projection.
    switch (gesture->gestureType()) {
    case Qt::BeginNativeGesture:
    case Qt::EndNativeGesture:
      resetCameraGesture();
      break;
    case Qt::PanNativeGesture:
      applyCameraPan(gesture->position() - gesture->delta(), gesture->delta(), true);
      break;
    case Qt::RotateNativeGesture:
      resetCameraGesture();
      if (std::isfinite(gesture->value())) {
        m_camera.orbitAround(-float(gesture->value()), 0.f, cameraOrbitPivot(true));
        markCameraInteracting();
        m_cameraDirty = true;
        update();
        emit navigatorLabelsChanged();
      }
      break;
    case Qt::ZoomNativeGesture:
      m_camera.zoomByFactor(1.f + float(gesture->value()));
      markCameraInteracting();
      m_cameraDirty = true;
      update();
      break;
    default:
      return QQuickRhiItem::event(event);
    }
    event->accept();
    return true;
  }
  return QQuickRhiItem::event(event);
}

bool RhiViewport::orbitsScene() const
{
  return m_canvasType == CanvasAssembleView ||
         (m_canvasType == CanvasView3D && (m_gizmoMode == GizmoSupportPaint ||
          m_gizmoMode == GizmoSeamPaint || m_gizmoMode == GizmoMmuSegmentation ||
          m_gizmoMode == GizmoFuzzySkin));
}

QVector3D RhiViewport::cameraOrbitPivot(bool nativeGesture)
{
  // Native gestures always use the current plate, including free-camera mode.
  if (nativeGesture)
    return plateCenter(m_currentPlateIndex);
  if (orbitsScene()) {
    updatePickingMetadata();
    if (m_selectedSourceObjectIndex >= 0 || !m_selectedSourceObjectIndices.isEmpty())
      return currentGizmoCenter();
    const auto scene = currentSceneSnapshot();
    if (scene && scene->hasWorldBounds) {
      const auto &b = scene->worldBounds;
      return QVector3D(b.minX + b.maxX, b.minY + b.maxY, b.minZ + b.maxZ) * .5f;
    }
    return {};
  }
  if (m_freeCamera)
    return m_camera.target();
  // OWzx keeps ordinary constrained rotation centered on the active plate.
  return m_ctrlRotationCenter.value_or(plateCenter(m_currentPlateIndex));
}

QVector3D RhiViewport::cameraPanAnchor(const QPointF &position, bool nativeGesture)
{
  if (m_camera.useOrtho() || width() <= 1. || height() <= 1.)
    return m_camera.target();
  const auto [origin, direction] = GizmoMath::computeRay(
      float(position.x()), float(position.y()), QSize(int(width()), int(height())),
      m_camera.projMatrix(float(width() / height())), m_camera.viewMatrix());
  const auto eye = m_camera.eye();
  const auto forward = m_camera.forwardVector();
  const auto depth = [&](const QVector3D &p) { return QVector3D::dotProduct(p - eye, forward); };
  const auto hit = m_canvasType != CanvasPreview || m_showShells
      ? pickSnapshotRay(origin, direction) : ObjectPicking::Hit{};
  const bool hasModel = hit.isValid() && depth(hit.position) > 1.e-6f;
  const bool bedVisible = m_showBed && m_canvasType != CanvasAssembleView;
  if (bedVisible && std::abs(direction.y()) > 1.e-6f) {
    const float distance = -origin.y() / direction.y();
    const auto bed = origin + distance * direction;
    float nearZ, farZ;
    m_camera.computeNearFar(nearZ, farZ);
    if (distance >= 0.f && depth(bed) >= nearZ && depth(bed) <= farZ) {
      updatePickingMetadata();
      if (m_pickScene.containsCurrentPlatePoint(bed.x(), bed.z())
          && (!hasModel || depth(bed) < depth(hit.position)))
        return bed;
      if (!hasModel && std::abs(forward.y()) >= .05f)
        return bed;
    }
  }
  return hasModel ? hit.position : cameraOrbitPivot(nativeGesture);
}

void RhiViewport::setPreviewCameraFrame(const QRectF &frame)
{
  const auto bounded = frame.isValid() ? frame.intersected(QRectF(0., 0., 1., 1.)) : QRectF{};
  if (m_previewCameraFrame == bounded)
    return;
  m_previewCameraFrame = bounded;
  if (m_canvasType == CanvasPreview) {
    m_camera.setProjectionFrame(bounded);
    m_cameraDirty = true;
    update();
  }
  emit previewCameraFrameChanged();
}

void RhiViewport::setCanvasType(int value)
{
  const int clamped = qBound(int(CanvasView3D), value, int(CanvasAssembleView));
  if (m_canvasType == clamped)
    return;
  resetCameraGesture();
  m_cameraRig[size_t(m_canvasType)] = m_camera;
  m_canvasType = clamped;
  schedulePaintRefresh();

  const size_t slot = size_t(m_canvasType);
  if (m_cameraRigInitialized[slot])
    m_camera = m_cameraRig[slot];
  else {
    m_cameraRigInitialized[slot] = true;
    if (m_canvasType == CanvasAssembleView)
      selectView(QStringLiteral("default"));
  }
  m_camera.setProjectionFrame(m_canvasType == CanvasPreview ? m_previewCameraFrame : QRectF{});
  // A result may have changed while the shared viewport was on another
  // canvas. Resolve it before the mode notification and the first sync.
  if (m_canvasType == CanvasPreview)
    fitPreviewCameraToData();
  m_camera.setFreeCamera(m_freeCamera);
  m_cameraDirty = true;
  emit canvasTypeChanged();
  emit navigatorLabelsChanged();
  emit cameraProjectionChanged();
  update();
}

void RhiViewport::setExplosionRatio(float value)
{
  // Phase 91 (ASMEXPLODE-01): mirror upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596). update() triggers synchronize()+render() so the
  // renderer re-applies the per-volume offset on every change. Guarded against
  // no-op and non-finite values so Prepare/Preview-equivalent rendering (ratio
  // == 1.0) produces zero offset.
  if (qFuzzyCompare(m_explosionRatio, value) || !std::isfinite(value))
    return;
  m_explosionRatio = value;
  emit explosionRatioChanged();
  update();
}

QObject *RhiViewport::renderStore() const
{
  return m_renderStore.data();
}

void RhiViewport::setRenderStore(QObject *store)
{
  auto *typed = qobject_cast<OWzx::SceneRenderStore *>(store);
  if (m_renderStore == typed)
    return;
  if (m_sceneStoreConn)
    disconnect(m_sceneStoreConn);
  if (m_previewStoreConn)
    disconnect(m_previewStoreConn);
  m_renderStore = typed;
  m_pickSnapshotRevision = 0;
  m_pickBatches.clear();
  if (m_renderStore) {
    m_sceneStoreConn = connect(
        m_renderStore, &OWzx::SceneRenderStore::sceneSnapshotChanged, this,
        [this](quint64, quint64, quint64) {
          ++m_sceneGeneration;
          ++m_modelGeneration;
          schedulePaintRefresh();
          update();
        });
    m_previewStoreConn = connect(
        m_renderStore, &OWzx::SceneRenderStore::previewSnapshotChanged, this,
        &RhiViewport::refreshPreviewSnapshot);
  }
  ++m_sceneGeneration;
  ++m_modelGeneration;
  m_previewFitPlateIndex = -1;
  refreshPreviewSnapshot();
  schedulePaintRefresh();
  emit renderStoreChanged();
  update();
}

std::shared_ptr<const OWzx::SceneSnapshot> RhiViewport::currentSceneSnapshot() const
{
  return m_renderStore ? m_renderStore->sceneSnapshot() : nullptr;
}

std::shared_ptr<const OWzx::PreviewPayloadSnapshot> RhiViewport::currentPreviewSnapshot() const
{
  return m_renderStore ? m_previewSnapshot : nullptr;
}

void RhiViewport::refreshPreviewSnapshot()
{
  m_previewSnapshot = m_renderStore ? m_renderStore->previewSnapshot() : nullptr;
  // Display slots are renumbered on reorder/delete. Only the print index
  // identifies the plate across these operations. External files have no key.
  if (m_previewSnapshot && m_previewSnapshot->package && m_currentPlatePrintIndex >= 0) {
    const int key = m_previewSnapshot->package->plateResultKey;
    if (key >= 0 && key != m_currentPlatePrintIndex)
      m_previewSnapshot.reset();
  }
  fitPreviewCameraToData();
  update();
}

void RhiViewport::setSequentialClearanceActive(bool active)
{
  if (m_sequentialClearanceActive == active) return;
  m_sequentialClearanceActive = active;
  update();
}

// P15.11: drag-time preview flag. A flip changes the baked per-vertex color
// (failure blue vs preview gray), so update() re-synchronizes and the renderer
// marks the clearance buffers dirty.
void RhiViewport::setSequentialClearancePreviewMode(bool preview)
{
  if (m_sequentialClearancePreviewMode == preview) return;
  m_sequentialClearancePreviewMode = preview;
  update();
}

void RhiViewport::setSequentialClearanceOutline(const QByteArray &data)
{
  if (m_sequentialClearanceOutline == data) return;
  m_sequentialClearanceOutline = data;
  update();
}

void RhiViewport::setSequentialClearanceFill(const QByteArray &data)
{
  if (m_sequentialClearanceFill == data) return;
  m_sequentialClearanceFill = data;
  update();
}

void RhiViewport::setSequentialHeightFill(const QByteArray &data)
{
  if (m_sequentialHeightFill == data) return;
  m_sequentialHeightFill = data;
  update();
}

void RhiViewport::setLayerMin(int value)
{
  if (m_layerMin == value)
    return;
  m_layerMin = value;
  update();
}

void RhiViewport::setLayerMax(int value)
{
  if (m_layerMax == value)
    return;
  m_layerMax = value;
  update();
}

void RhiViewport::setMoveEnd(int value)
{
  if (m_moveEnd == value)
    return;
  m_moveEnd = value;
  update();
}

void RhiViewport::setShowTravelMoves(bool value)
{
  if (m_showTravelMoves == value)
    return;
  m_showTravelMoves = value;
  update();
}

void RhiViewport::setShowSelectedOutline(bool value)
{
  if (m_showSelectedOutline == value)
    return;
  m_showSelectedOutline = value;
  emit showSelectedOutlineChanged();
  update();
}

void RhiViewport::setShowBed(bool value)
{
  if (m_showBed == value)
    return;
  m_showBed = value;
  ++m_sceneGeneration;
  update();
}

void RhiViewport::setBedWidth(float value)
{
  if (qFuzzyCompare(m_bedWidth, value))
    return;
  m_bedWidth = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
  // PLATEICONS-GL: the icon batch re-anchors with the bed layout/count.
  rebuildPlateIcons();
}

void RhiViewport::setBedDepth(float value)
{
  if (qFuzzyCompare(m_bedDepth, value))
    return;
  m_bedDepth = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
  // PLATEICONS-GL: the icon batch re-anchors with the bed layout/count.
  rebuildPlateIcons();
}

void RhiViewport::setBedOriginX(float value)
{
  if (qFuzzyCompare(m_bedOriginX, value))
    return;
  m_bedOriginX = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
  // PLATEICONS-GL: the icon batch re-anchors with the bed layout/count.
  rebuildPlateIcons();
}

void RhiViewport::setBedOriginY(float value)
{
  if (qFuzzyCompare(m_bedOriginY, value))
    return;
  m_bedOriginY = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
  // PLATEICONS-GL: the icon batch re-anchors with the bed layout/count.
  rebuildPlateIcons();
}

void RhiViewport::setBedShapeType(int value)
{
  if (m_bedShapeType == value)
    return;
  m_bedShapeType = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
}

void RhiViewport::setBedDiameter(float value)
{
  if (qFuzzyCompare(m_bedDiameter, value))
    return;
  m_bedDiameter = value;
  ++m_sceneGeneration;
  updateSceneExtent(true);
  update();
}

void RhiViewport::setBedTextureUrl(const QUrl &value)
{
  if (m_bedTextureUrl == value)
    return;
  m_bedTextureUrl = value;
  m_bedTextureDirty = true;
  emit bedTextureUrlChanged();
  update();
}

// v5.16 setters: plain value + update(); the renderer diff-checks the
// members each synchronize (same pattern as meshData). S2 (protocol 1): the
// bed-model channel keys on the generation bumped here instead of a
// multi-KB byte compare on the render thread per synchronize.
void RhiViewport::setBedModelMeshData(const QByteArray &value)
{
  if (m_bedModelMeshData == value)
    return;
  m_bedModelMeshData = value;
  ++m_bedModelGeneration;
  // PLATEICONS: the overlay quads bake their lift from the model top height,
  // which this mesh defines — rebuild them or the name band stays at the
  // pre-mesh 0.2mm lift and drowns inside the vendor frame solid.
  refreshPlateIconQuads();
  update();
}

RhiViewport::BedModelBounds RhiViewport::bedModelBounds() const
{
  // PLATEICONS: same parse as the renderer's model upload (the stream is
  // [u32 count][x, height, depth] float triples, see
  // EditorViewModel::loadBedModelMesh). Returns the RAW half-extents + top;
  // the renderer centers the solid on the plate with a -0.44 y sit offset,
  // so the caller anchors at plateCenter ± half and lifts above topY-0.44.
  if (m_bedModelBoundsGen != m_bedModelGeneration) {
    m_bedModelBoundsGen = m_bedModelGeneration;
    m_bedModelBoundsCache = {};
    const QByteArray &data = m_bedModelMeshData;
    if (data.size() >= 4) {
      quint32 count = 0;
      std::memcpy(&count, data.constData(), sizeof(count));
      const qsizetype avail = (data.size() - 4) / 12;
      count = quint32(qMin<qsizetype>(count, avail));
      const float *verts = reinterpret_cast<const float *>(data.constData() + 4);
      float minX = 0.0f, maxX = 0.0f, minZ = 0.0f, maxZ = 0.0f;
      for (quint32 i = 0; i < count; ++i) {
        const float x = verts[i * 3];
        const float height = verts[i * 3 + 1];
        const float z = verts[i * 3 + 2];
        m_bedModelBoundsCache.topY = qMax(m_bedModelBoundsCache.topY, height);
        minX = qMin(minX, x);
        maxX = qMax(maxX, x);
        minZ = qMin(minZ, z);
        maxZ = qMax(maxZ, z);
      }
      m_bedModelBoundsCache.halfX = (maxX - minX) * 0.5f;
      m_bedModelBoundsCache.halfZ = (maxZ - minZ) * 0.5f;
      m_bedModelBoundsCache.valid = count > 0;
    }
  }
  return m_bedModelBoundsCache;
}

// v5.16 (EXCLAREA): exclude polygons reshape the bed fill geometry, so they
// bump the scene generation like the other bed-shape properties.
void RhiViewport::setBedExcludeAreas(const QVariantList &value)
{
  if (m_bedExcludeAreas == value)
    return;
  m_bedExcludeAreas = value;
  ++m_sceneGeneration;
  update();
}

// v5.16 (HTLIMIT): plain value + update(); the renderer diff-checks the
// members each synchronize (same pattern as bedTypeTexturesActive).
void RhiViewport::setBedHeightToRod(float value)
{
  if (qFuzzyCompare(m_bedHeightToRod, value))
    return;
  m_bedHeightToRod = value;
  update();
}

void RhiViewport::setBedHeightToLid(float value)
{
  if (qFuzzyCompare(m_bedHeightToLid, value))
    return;
  m_bedHeightToLid = value;
  update();
  updateSceneExtent();
}

void RhiViewport::setBedHeightLimitActive(bool value)
{
  if (m_bedHeightLimitActive == value)
    return;
  m_bedHeightLimitActive = value;
  update();
}

// Q9 (OUTOFBED): plain value + update() like the HTLIMIT setters; the
// renderer forwards it into PrepareSceneData::setPrintableHeight each
// synchronize (that setter is nearlyEqual-guarded, so repeat values cause no
// scene churn) and 0 keeps the print-volume top clamp unbounded.
void RhiViewport::setBedPrintableHeight(float value)
{
  if (qFuzzyCompare(m_bedPrintableHeight, value))
    return;
  m_bedPrintableHeight = value;
  updateSceneExtent();
  update();
}

void RhiViewport::setBedExtruderAreas(const QVariantList &value)
{
  if (m_bedExtruderAreas == value)
    return;
  m_bedExtruderAreas = value;
  update();
}

void RhiViewport::setBedExtruderHeights(const QVariantList &value)
{
  if (m_bedExtruderHeights == value)
    return;
  m_bedExtruderHeights = value;
  update();
}

// IDEX/IQEX parallel zones (multi-nozzle batch B): plain value + update();
// the renderer forwards both into PrepareSceneData::setImexParallelZones each
// synchronize (that setter is diff-guarded, so a repeat call causes no scene
// churn) and an empty list keeps the bed geometry untouched.
void RhiViewport::setImexParallelZones(const QVariantList &value)
{
  if (m_imexParallelZones == value)
    return;
  m_imexParallelZones = value;
  update();
}

void RhiViewport::setImexVizTheme(const QString &value)
{
  if (m_imexVizTheme == value)
    return;
  m_imexVizTheme = value;
  update();
}

// v2.5.3 collision volumes (B2): plain value + update(); the renderer
// forwards it into PrepareSceneData::setCollisionVolumes each synchronize
// (that setter is diff-guarded, so a no-volumes session costs nothing).
void RhiViewport::setCollisionVolumes(const QVariantList &value)
{
  if (m_collisionVolumes == value)
    return;
  m_collisionVolumes = value;
  update();
}

void RhiViewport::setBedTypeTexturesActive(bool value)
{
  if (m_bedTypeTexturesActive == value)
    return;
  m_bedTypeTexturesActive = value;
  update();
}

void RhiViewport::setBedCaliLinesActive(bool value)
{
  if (m_bedCaliLinesActive == value)
    return;
  m_bedCaliLinesActive = value;
  update();
}

void RhiViewport::setBedTypeImagesDir(const QString &value)
{
  if (m_bedTypeImagesDir == value)
    return;
  m_bedTypeImagesDir = value;
  update();
}

void RhiViewport::setCurrentPlateBedType(int value)
{
  if (m_currentPlateBedType == value)
    return;
  m_currentPlateBedType = value;
  update();
}

void RhiViewport::setCurrentPlateIndex(int value)
{
  if (m_currentPlateIndex == value)
    return;
  m_currentPlateIndex = value;
  fitPreviewCameraToData();
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setCurrentPlatePrintIndex(int value)
{
  if (m_currentPlatePrintIndex == value)
    return;
  m_currentPlatePrintIndex = value;
  refreshPreviewSnapshot();
}

void RhiViewport::setPlateCount(int value)
{
  if (m_plateCount == value)
    return;
  const bool addedPlate = value > m_plateCount;
  const auto previousCenter = plateCenter(m_currentPlateIndex);
  m_plateCount = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  updateSceneExtent(addedPlate);
  // Removing a plate can change the number of columns without changing the
  // selected slot. An empty preview follows that slot to its new position.
  if (!addedPlate && m_previewFitHint.isNull() && plateCenter(m_currentPlateIndex) != previousCenter) {
    m_previewFitPlateIndex = -1;
    fitPreviewCameraToData();
  }
  rebuildPlateIcons();
  update();
}

void RhiViewport::setActivePlateObjectIndices(const QVariantList &value)
{
  if (m_activePlateObjectIndices == value)
    return;
  m_activePlateObjectIndices = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setMeshBatchSourceObjectIndices(const QVariantList &value)
{
  if (m_meshBatchSourceObjectIndices == value)
    return;
  m_meshBatchSourceObjectIndices = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setMeshBatchVolumeIndices(const QVariantList &value)
{
  if (m_meshBatchVolumeIndices == value)
    return;
  m_meshBatchVolumeIndices = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setMeshBatchInstanceIndices(const QVariantList &value)
{
  if (m_meshBatchInstanceIndices == value)
    return;
  m_meshBatchInstanceIndices = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

// P15.1/15.2 (COLOR): per-batch render-channel metadata.
void RhiViewport::setMeshBatchVolumeTypes(const QVariantList &value)
{
  if (m_meshBatchVolumeTypes == value)
    return;
  m_meshBatchVolumeTypes = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setMeshBatchExtruderIds(const QVariantList &value)
{
  if (m_meshBatchExtruderIds == value)
    return;
  m_meshBatchExtruderIds = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

void RhiViewport::setMeshBatchPrintableFlags(const QVariantList &value)
{
  if (m_meshBatchPrintableFlags == value)
    return;
  m_meshBatchPrintableFlags = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

// S3 (2026-10-14): per-batch instance->world transform channel. THE cheap
// transform path: content-compare (protocol 2 -- 16 floats per batch, packed
// as QMatrix4x4 variants, is far cheaper than any re-mirror it guards) and
// bump ONLY the instance-transform generation. Deliberately NOT
// m_modelGeneration: the decomposed blob is byte-stable under transform
// edits, and a model-generation bump would re-parse the multi-megabyte
// payload per drag frame -- exactly the cost S3 removes. Legacy world-baked
// blobs ignore the channel scene-side (inert).
namespace
{
  bool instanceTransformVariantsEqual(const QVariantList &left, const QVariantList &right)
  {
    if (left.size() != right.size())
      return false;
    for (int i = 0; i < left.size(); ++i) {
      if (left.at(i).value<QMatrix4x4>() != right.at(i).value<QMatrix4x4>())
        return false;
    }
    return true;
  }
}

void RhiViewport::setMeshBatchInstanceTransforms(const QVariantList &value)
{
  if (instanceTransformVariantsEqual(m_meshBatchInstanceTransforms, value))
    return;
  m_meshBatchInstanceTransforms = value;
  ++m_instanceTransformGeneration;
  update();
}

void RhiViewport::setLayerEditingInputActive(bool value)
{
  m_layerEditingInputActive = value;
}

void RhiViewport::setContextToolInputCaptured(bool value)
{
  m_contextToolInputCaptured = value;
}

// Phase 138 (ASM-01): per-source-object assemble offset. Force a model re-upload
// so buildModelVertices re-applies the per-object translation on the
// CanvasAssembleView branch. Gated to CanvasAssembleView in buildModelVertices,
// so Prepare/Preview are unaffected.
void RhiViewport::setAssembleOffsets(const QVariantList &value)
{
  if (m_assembleOffsets == value)
    return;
  m_assembleOffsets = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}
// Phase 141 (DEBT-04): parallel rotation/scale setters. Same invalidation pattern
// as setAssembleOffsets — bump generations + update() so buildModelVertices re-applies
// the full transform on the CanvasAssembleView branch.
void RhiViewport::setAssembleRotations(const QVariantList &value)
{
  if (m_assembleRotations == value)
    return;
  m_assembleRotations = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}
void RhiViewport::setAssembleScales(const QVariantList &value)
{
  if (m_assembleScales == value)
    return;
  m_assembleScales = value;
  ++m_sceneGeneration;
  ++m_modelGeneration;
  update();
}

// 5.2 batch 3: hidden assemble volume keys. update() triggers
// synchronize() so the renderer rebuilds its hidden-pair set and the next
// assemble frame tints the newly hidden batches.
void RhiViewport::setAssembleHiddenVolumeKeys(const QVariantList &value)
{
  if (m_assembleHiddenVolumeKeys == value)
    return;
  m_assembleHiddenVolumeKeys = value;
  update();
}

QSet<QPair<int, int>> RhiViewport::assembleHiddenPairsFromKeys(const QVariantList &keys)
{
  QSet<QPair<int, int>> pairs;
  pairs.reserve(keys.size());
  for (const QVariant &entry : keys) {
    const QVariantList pair = entry.toList();
    if (pair.size() != 2)
      continue;
    pairs.insert({pair.at(0).toInt(), pair.at(1).toInt()});
  }
  return pairs;
}

bool RhiViewport::assembleBatchShouldTint(const QSet<QPair<int, int>> &hiddenPairs,
                                          int canvasType, int sourceObjectIndex,
                                          int volumeIndex)
{
  // Upstream set_selected_visible only mutates the CanvasAssembleView render
  // state (GLCanvas3D.cpp:3107-3117); Prepare/Preview canvases are untouched.
  if (canvasType != CanvasAssembleView)
    return false;
  if (sourceObjectIndex < 0 || volumeIndex < 0)
    return false;
  return hiddenPairs.contains({sourceObjectIndex, volumeIndex});
}

void RhiViewport::setSelectedSourceObjectIndex(int value)
{
  if (m_selectedSourceObjectIndex == value)
    return;
  m_selectedSourceObjectIndex = value;
  schedulePaintRefresh();
  update();
}

// PER-INSTANCE-SEL: instance-scoped selection mirror. update() triggers
// synchronize(), which pushes the row into PrepareSceneData and re-arms the
// instanced-frame + highlight uploads so the new scope paints immediately
// even under a stationary camera.
void RhiViewport::setSelectedInstanceIndex(int value)
{
  if (m_selectedInstanceIndex == value)
    return;
  m_selectedInstanceIndex = value;
  update();
}

// P15.11 (MULTICENTER): full multi-selection setter. update() triggers
// synchronize() so the renderer re-unions the selection AABBs (gizmo pivot,
// selection-center sphere, corner-tick highlight) on the next frame.
void RhiViewport::setSelectedSourceObjectIndices(const QVariantList &value)
{
  if (m_selectedSourceObjectIndices == value)
    return;
  m_selectedSourceObjectIndices = value;
  update();
}

void RhiViewport::setHoveredSourceObjectIndex(int value)
{
  if (m_hoveredSourceObjectIndex == value)
    return;
  m_hoveredSourceObjectIndex = value;
  update();
}

void RhiViewport::setAssemblyMeasureSelectedA(int value)
{
  // Phase 92 (ASMMEASURE-02): overlay selection index A. update() triggers
  // synchronize()+render() so the renderer re-uploads and re-draws the
  // Assembly measurement overlay anchored to the new selection.
  if (m_assemblyMeasureSelectedA == value)
    return;
  m_assemblyMeasureSelectedA = value;
  emit assemblyMeasureSelectionChanged();
  update();
}

void RhiViewport::setAssemblyMeasureSelectedB(int value)
{
  // Phase 92 (ASMMEASURE-02): overlay selection index B (see setAssemblyMeasureSelectedA).
  if (m_assemblyMeasureSelectedB == value)
    return;
  m_assemblyMeasureSelectedB = value;
  emit assemblyMeasureSelectionChanged();
  update();
}

void RhiViewport::setShowWipeTower(bool value)
{
  if (m_showWipeTower == value)
    return;
  m_showWipeTower = value;
  update();
}

void RhiViewport::setWipeTowerWidth(float value)
{
  if (qFuzzyCompare(m_wipeTowerWidth, value))
    return;
  m_wipeTowerWidth = value;
  update();
}

void RhiViewport::setWipeTowerDepth(float value)
{
  if (qFuzzyCompare(m_wipeTowerDepth, value))
    return;
  m_wipeTowerDepth = value;
  update();
}

void RhiViewport::setWipeTowerHeight(float value)
{
  if (qFuzzyCompare(m_wipeTowerHeight, value))
    return;
  m_wipeTowerHeight = value;
  update();
}

void RhiViewport::setWipeTowerX(float value)
{
  if (qFuzzyCompare(m_wipeTowerX, value))
    return;
  m_wipeTowerX = value;
  update();
}

void RhiViewport::setWipeTowerZ(float value)
{
  if (qFuzzyCompare(m_wipeTowerZ, value))
    return;
  m_wipeTowerZ = value;
  update();
}

// Phase 109 (WTMESH-05): Option B real-mesh setters. The mesh vertices cross
// the QML boundary as a QVariantList of floats (mirrors the autoFilamentMaps
// pattern); the setter converts back to std::vector<float> for the renderer's
// synchronize() pull. Each setter calls update() so synchronize() + render()
// re-run on every change (the renderer's dirty-flag comparison handles the
// no-op-skip when the value did not actually change).
void RhiViewport::setWipeTowerHasRealMesh(bool value)
{
  if (m_wipeTowerHasRealMesh == value)
    return;
  m_wipeTowerHasRealMesh = value;
  update();
}

QVariantList RhiViewport::wipeTowerMeshVertices() const
{
  QVariantList out;
  out.reserve(int(m_wipeTowerMeshVertices.size()));
  for (float v : m_wipeTowerMeshVertices)
    out.append(v);
  return out;
}

void RhiViewport::setWipeTowerMeshVertices(const QVariantList &value)
{
  std::vector<float> converted;
  converted.reserve(size_t(value.size()));
  bool ok = false;
  for (const QVariant &entry : value)
  {
    const float f = entry.toFloat(&ok);
    if (!ok)
      return; // Malformed entry -- keep the prior mesh (defensive).
    converted.push_back(f);
  }
  if (m_wipeTowerMeshVertices == converted)
    return;
  m_wipeTowerMeshVertices = std::move(converted);
  update();
}

void RhiViewport::setMarkerX(float value)
{
  if (qFuzzyCompare(m_markerX, value))
    return;
  m_markerX = value;
  update();
}

void RhiViewport::setMarkerY(float value)
{
  if (qFuzzyCompare(m_markerY, value))
    return;
  m_markerY = value;
  update();
}

void RhiViewport::setMarkerZ(float value)
{
  if (qFuzzyCompare(m_markerZ, value))
    return;
  m_markerZ = value;
  update();
}

void RhiViewport::setShowMarker(bool value)
{
  if (m_showMarker == value)
    return;
  m_showMarker = value;
  update();
}

// Batch 3A: ghost-shell visibility toggle. Interaction-only: schedules a
// redraw and never touches the preview payload (same contract as the other
// preview setters the audit pins).
void RhiViewport::setShowShells(bool value)
{
  if (m_showShells == value)
    return;
  m_showShells = value;
  update();
}

void RhiViewport::setConflictActive(bool value)
{
  if (m_conflictActive == value)
    return;
  m_conflictActive = value;
  update();
}

void RhiViewport::setConflictHeightMm(float value)
{
  if (qFuzzyCompare(m_conflictHeightMm, value))
    return;
  m_conflictHeightMm = value;
  update();
}

void RhiViewport::setGizmoMode(int value)
{
  if (m_gizmoMode == value)
    return;
  m_gizmoMode = value;
  m_brushCursorHasHit = false;
  schedulePaintRefresh();
  emit gizmoModeChanged();
  update();
}

void RhiViewport::setSidebarField(const QString &value)
{
  if (m_sidebarField == value)
    return;
  m_sidebarField = value;
  emit sidebarFieldChanged();
  update();
}

void RhiViewport::setUniformScale(bool value)
{
  if (m_uniformScale == value)
    return;
  m_uniformScale = value;
  emit uniformScaleChanged();
  update();
}

// P15.11 (SIDEBAR-LOCAL-AXES): reverse-channel pipe for the sidebar hint
// orientation. Selection change -> stateChanged -> QML binding -> setter ->
// update() -> synchronize() -> gizmo buffer rebuild, mirroring the
// sidebarField/uniformScale loop.
void RhiViewport::setHintLocalRotation(const QVariantList &value)
{
  if (m_hintLocalRotation == value)
    return;
  m_hintLocalRotation = value;
  emit hintLocalRotationChanged();
  update();
}

void RhiViewport::setCoordinatesType(int value)
{
  if (m_coordinatesType == value)
    return;
  m_coordinatesType = value;
  emit coordinatesTypeChanged();
  update();
}

QQuaternion RhiViewport::currentGizmoOrientation() const
{
  if (m_coordinatesType == 0 || m_hintLocalRotation.size() < 3)
    return QQuaternion();
  const QVector3D deg(m_hintLocalRotation.at(0).toFloat(),
                      m_hintLocalRotation.at(1).toFloat(),
                      m_hintLocalRotation.at(2).toFloat());
  return GizmoMath::slic3rEulerToGlQuaternion(deg);
}

void RhiViewport::setWireframeMode(bool value)
{
  if (m_wireframeMode == value)
    return;
  m_wireframeMode = value;
  emit wireframeModeChanged();
  update();
}

void RhiViewport::setGcodeViewMode(int value)
{
  if (m_gcodeViewMode == value)
    return;
  m_gcodeViewMode = value;
  emit gcodeViewModeChanged();
  update();
}

void RhiViewport::setRoleVisibility(const QVariantList &value)
{
  // Render-side filter only: store + update(). Does NOT mutate m_previewData
  // (Phase 41 interaction-stability invariant; the renderer skips masked spans).
  if (m_roleVisibility == value)
    return;
  m_roleVisibility = value;
  emit roleVisibilityChanged();
  update();
}

void RhiViewport::setCutAxis(int value)
{
  if (m_cutAxis == value)
    return;
  m_cutAxis = value;
  update();
}

void RhiViewport::setCutPosition(float value)
{
  if (qFuzzyCompare(m_cutPosition, value))
    return;
  m_cutPosition = value;
  update();
}

void RhiViewport::setCutPlaneFlipped(bool value)
{
  if (m_cutPlaneFlipped == value)
    return;
  m_cutPlaneFlipped = value;
  update();
}

// Phase 240 (GIZ-05): measure overlay byte-pipe setter (same pattern as
// setPaintOverlayData).
void RhiViewport::setMeasureOverlayData(const QByteArray &data)
{
  m_measureOverlayData = data;
  update();
}

// Phase 240 (GIZ-03): flatten hover highlight byte-pipe setter.
void RhiViewport::setFlattenHoverData(const QByteArray &data)
{
  m_flattenHoverData = data;
  update();
}

// Phase 121 (PAINT-02/OV-02): reverse-channel setter. Stores the flattened
// paint-facet byte stream (from EditorViewModel::paintOverlayData) and triggers
// update() so synchronize() pulls it into the renderer. No equality short-circuit:
// the byte stream may differ each paint stroke even at the same size, and a
// redundant update() is cheap (one dirty check).
void RhiViewport::setPaintOverlayData(const QByteArray &data)
{
  m_paintOverlayData = data;
  ++m_paintOverlayGeneration;
  update();
}

void RhiViewport::setPaintClippingPosition(double position)
{
  const double ratio = qBound(0.0, position, 1.0);
  if (qFuzzyCompare(m_paintClippingPosition, ratio))
    return;
  m_paintClippingPosition = ratio;
  if (ratio > 0.0 && m_paintClipForward.isNull())
    m_paintClipForward = m_camera.forwardVector();
  schedulePaintRefresh();
  update();
}

void RhiViewport::setPaintClipAnchor(const QVector4D &anchor)
{
  if (m_paintClipAnchor == anchor)
    return;
  m_paintClipAnchor = anchor;
  schedulePaintRefresh();
  update();
}

void RhiViewport::alignPaintClippingToCamera()
{
  m_paintClipForward = m_camera.forwardVector();
  schedulePaintRefresh();
  update();
}

void RhiViewport::setActivePaintInstanceIndex(int instance)
{
  if (instance == m_activePaintInstanceIndex)
    return;
  m_activePaintInstanceIndex = instance;
  schedulePaintRefresh();
  update();
}

bool RhiViewport::paintTargetActive() const
{
  return m_canvasType == CanvasView3D && m_selectedSourceObjectIndex >= 0
      && m_activePaintInstanceIndex >= 0 && (m_gizmoMode == GizmoSupportPaint
          || m_gizmoMode == GizmoSeamPaint || m_gizmoMode == GizmoMmuSegmentation);
}

void RhiViewport::schedulePaintRefresh()
{
  m_brushHoverPending = m_brushButtonState >= 0;
  if (m_brushHoverPending || paintTargetActive() || m_paintSection.scene())
    polish();
}

void RhiViewport::updatePolish()
{
  QQuickRhiItem::updatePolish();
  m_paintSection.refresh(paintTargetActive() ? currentSceneSnapshot() : nullptr,
                         m_selectedSourceObjectIndex, m_activePaintInstanceIndex,
                         m_paintClippingPosition, m_paintClipAnchor, m_paintClipForward);
  // Wait for both QML properties (ratio and anchor) before raycasting.
  // A pointer event in the meantime already refreshed the hit.
  if (m_brushHoverPending)
    updateBrushCursorState({m_brushMouseScreenX, m_brushMouseScreenY}, m_brushButtonState);
}

void RhiViewport::setHollowMarkerData(const QByteArray &data)
{
  m_hollowMarkerData = data;
  update();
}

void RhiViewport::setBrimEarsMarkerData(const QByteArray &data)
{
  m_brimEarsMarkerData = data;
  update();
}

void RhiViewport::setVariableLayerHeightOverlayData(const QVariantList &data)
{
  if (m_variableLayerHeightOverlayData == data)
    return;
  m_variableLayerHeightOverlayData = data;
  update();
}

void RhiViewport::setAdvancedCutMarkerData(const QByteArray &data)
{
  m_advancedCutMarkerData = data;
  update();
}

// 5.2 batch B6: contour part overlay byte pipe (same pattern as the
// marker setters; synchronize() detects the change and re-uploads).
void RhiViewport::setCutContourOverlayData(const QByteArray &data)
{
  if (m_cutContourOverlayData == data)
    return;
  m_cutContourOverlayData = data;
  update();
}

// Phase 121 (PAINT-03/OV-02/OV-05): brush param setters. Each calls update()
// so renderBrushCursor + the overlay stay in sync with the UI controls.
void RhiViewport::setBrushRadius(float r)
{
  if (qFuzzyCompare(m_brushRadius, r))
    return;
  m_brushRadius = r;
  update();
}

void RhiViewport::setBrushCursorType(int t)
{
  if (m_brushCursorType == t)
    return;
  m_brushCursorType = t;
  update();
}

void RhiViewport::setPaintState(int s)
{
  if (m_paintState == s)
    return;
  m_paintState = s;
  update();
}

void RhiViewport::setBrushMouseScreenX(float x)
{
  if (qFuzzyCompare(m_brushMouseScreenX, x))
    return;
  m_brushMouseScreenX = x;
  update();
}

void RhiViewport::setBrushMouseScreenY(float y)
{
  if (qFuzzyCompare(m_brushMouseScreenY, y))
    return;
  m_brushMouseScreenY = y;
  update();
}

void RhiViewport::setBrushButtonState(int s)
{
  if (m_brushButtonState == s)
    return;
  m_brushButtonState = s;
  update();
}

void RhiViewport::setExtrudersColors(const QVariantList &c)
{
  m_extrudersColors = c;
  update();
}

void RhiViewport::requestFitView(float cx, float cy, float cz, float r)
{
  m_camera.fitView(cx, cy, cz, r);
  m_cameraDirty = true;
  ++m_fitRequestCount;
  update();
  emit navigatorLabelsChanged();
}

QVector3D RhiViewport::plateCenter(int plateIndex) const
{
  const int count = qMax(1, m_plateCount);
  float dx, dz;
  PrepareSceneData::plateGridOffset(qBound(0, plateIndex, count - 1), count,
                                   m_bedWidth, m_bedDepth, dx, dz);
  // Both shapes use the bounding rectangle origin. A circle's diameter
  // determines its radius, while the rectangle determines its grid spacing.
  return QVector3D(m_bedOriginX + m_bedWidth * 0.5f + dx, 0.f,
                   -(m_bedOriginY + m_bedDepth * 0.5f) + dz);
}

QRectF RhiViewport::plateGridBounds() const
{
  const int count = qMax(1, m_plateCount);
  const int columns = PrepareSceneData::computePlateColumns(count);
  const float width = qMax(1.f, m_bedShapeType == 1 ? m_bedDiameter : m_bedWidth);
  const float depth = qMax(1.f, m_bedShapeType == 1 ? m_bedDiameter : m_bedDepth);
  const auto first = plateCenter(0);
  return QRectF(QPointF(first.x() - width * 0.5f, first.z() - depth * 0.5f),
                QPointF(plateCenter(columns - 1).x() + width * 0.5f,
                        plateCenter(count - 1).z() + depth * 0.5f));
}

void RhiViewport::fitPlateGrid(CameraController &camera, const QRectF &grid) const
{
  const bool singleCircle = m_bedShapeType == 1 && m_plateCount <= 1;
  // Keep room for the icon column on the right of the grid.
  const float width = float(grid.width()) * (singleCircle ? 1.f : 1.045f);
  const float radius = singleCircle ? width * 0.5f
                                    : std::hypot(width, float(grid.height())) * 0.5f;
  camera.fitView(float(grid.left()) + width * 0.5f, 0.f, float(grid.center().y()), radius);
}

void RhiViewport::fitCameraToPlateGrid()
{
  fitPlateGrid(m_camera, plateGridBounds());
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

void RhiViewport::fitPlate(int plateIndex)
{
  const auto center = plateCenter(plateIndex);
  const float radius = m_bedShapeType == 1 ? m_bedDiameter * 0.5f
      : std::hypot(m_bedWidth, m_bedDepth) * 0.5f;
  m_camera.fitView(center.x(), center.y(), center.z(), radius);
  m_cameraDirty = true;
}

void RhiViewport::requestFitAllPlates()
{
  fitCameraToPlateGrid();
  ++m_fitRequestCount;
}

// MP5: upstream select_plate_view (PartPlate.cpp:6057-6065) -- look at one
// plate from the topfront angle. Slice-all advances fire this so each
// finished plate hands the view to the next (Plater.cpp:12761-12782).
void RhiViewport::requestZoomToPlate(int plateIndex)
{
  const int count = qMax(1, m_plateCount);
  if (plateIndex < 0 || plateIndex >= count)
    return;
  m_camera.viewPlate();
  fitPlate(plateIndex);
  ++m_fitRequestCount;
  update();
  emit navigatorLabelsChanged();
}

void RhiViewport::requestPreviewFit()
{
  if (m_canvasType != CanvasPreview) {
    update();
    return;
  }

  if (m_previewFitHint.w() > 0.f) {
    m_camera.fitView(m_previewFitHint.x(),
                     m_previewFitHint.y(),
                     m_previewFitHint.z(),
                     m_previewFitHint.w());
    m_cameraDirty = true;
    ++m_fitRequestCount;
  } else {
    fitPlate(m_currentPlateIndex);
  }
  update();
}

void RhiViewport::requestZoom(float delta)
{
  // GAP-4: centered keyboard zoom (upstream GLCanvas3D.cpp on_char
  // 'I'/'O' -> zoom delta +-1 through update_zoom, Camera.cpp:83), the same
  // math the plain wheel path uses (RhiViewport.cpp wheelEvent -> m_camera.zoom).
  m_camera.zoom(delta);
  m_cameraDirty = true;
  update();
}

void RhiViewport::requestViewPreset(int preset)
{
  m_viewPreset = preset;
  switch (preset)
  {
  case 0:
    m_camera.viewTop();
    break;
  case 1:
    m_camera.viewFront();
    break;
  case 2:
    m_camera.viewRight();
    break;
  default:
    m_camera.viewIso();
    break;
  }
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

// Phase 237 (VIEW-01): upstream-named view selection (upstream
// GLCanvas3D::select_view -> Camera::select_view, Camera.cpp:86-107). The
// direction strings match the upstream Ctrl+0..7 key map and the View-menu
// items (MainFrame.cpp:2213-2235 add_common_view_menu_items):
//   "default" -> Ctrl+0 ViewDefault (MainFrame.cpp:961-966): select_view(
//               "plate") + zoom_to_bed() -- the oblique plate orientation
//               fitted to the whole bed/grid (fitCameraToPlateGrid is the
//               zoom_to_bed equivalent; upstream zoom_to_bed expands the
//               PartPlateList box, GLCanvas3D.cpp:1741-1743).
//   "plate"   -> Ctrl+7 ViewPlate (MainFrame.cpp:973-976 ->
//               PartPlateList::select_plate_view, PartPlate.cpp:8058):
//               oblique plate orientation aimed at the CURRENT plate's
//               bounding-box center, keeping the camera distance.
//   "top" / "bottom" / "front" / "rear" / "left" / "right" -> orientation only
void RhiViewport::selectView(const QString &direction)
{
  const QString dir = direction.toLower();
  if (dir == QLatin1String("default") || dir == QLatin1String("plate"))
    m_camera.viewPlate();
  else if (dir == QLatin1String("top"))
    m_camera.viewTop();
  else if (dir == QLatin1String("bottom"))
    m_camera.viewBottom();
  else if (dir == QLatin1String("front"))
    m_camera.viewFront();
  else if (dir == QLatin1String("rear"))
    m_camera.viewRear();
  else if (dir == QLatin1String("left"))
    m_camera.viewLeft();
  else if (dir == QLatin1String("right"))
    m_camera.viewRight();
  else // "iso" / unknown: isometric default orientation
    m_camera.viewIso();

  if (dir == QLatin1String("default"))
  {
    // zoom_to_bed equivalent: fit the camera to the bed rectangle. The bed
    // lives in the GL XZ plane (Y up); bedOriginX/bedOriginY are raw slic3r
    // X/Y, and scene Z negates slic3r Y (AXES-ROT rotation mapping).
    // MP5 (dev plan 多盘 2026-10-20): with several plates the preset fits
    // the WHOLE grid (upstream zoom_to_bed expands the PartPlateList box,
    // GLCanvas3D.cpp:1741-1743); the shared math lives in
    // fitCameraToPlateGrid, which also keeps the icon column overhang
    // (~2.2% of the width, PartPlate.cpp:641-655) in frame.
    fitCameraToPlateGrid();
  }
  else if (dir == QLatin1String("plate"))
  {
    m_camera.viewPlateOver(plateCenter(m_currentPlateIndex));
  }
  m_viewPreset = 3; // isometric family; legacy int preset stays for GLToolbars
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

// Phase 237 (VIEW-01): orthographic projection toggle (upstream View-menu
// radio pair, MainFrame.cpp:2604-2620). Render MVP and picking both derive
// from CameraController::projMatrix, so flipping the flag re-renders
// consistently.
void RhiViewport::setOrthographicCamera(bool ortho)
{
  if (m_camera.useOrtho() == ortho)
    return;
  m_camera.setUseOrtho(ortho);
  for (CameraController &cam : m_cameraRig)
    cam.setUseOrtho(ortho);
  m_cameraDirty = true;
  emit cameraProjectionChanged();
  update();
}

void RhiViewport::setCinematicCameraPose(const QVector3D &eyeWorld,
                                         const QVector3D &targetWorld,
                                         float rollDeg, float fovDeg)
{
  if (m_navigatorSnapTimer && m_navigatorSnapTimer->isActive())
    m_navigatorSnapTimer->stop();
  m_navigatorSnapFramesLeft = 0;
  const bool wasOrtho = m_camera.useOrtho();
  m_camera.setCinematicPose(eyeWorld, targetWorld, rollDeg, fovDeg);
  m_cameraDirty = true;
  if (wasOrtho != m_camera.useOrtho())
    emit cameraProjectionChanged();
  update();
  emit navigatorLabelsChanged();
}

void RhiViewport::clearCinematicCamera()
{
  m_camera.clearCinematicFov();
  m_camera.recoverFromFreeCamera();
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

bool RhiViewport::thumbnailQueueContains(const QList<ThumbnailRequest> &queue,
                                         const ThumbnailRequest &request)
{
  // Full (plateIndex, variant, size) triple: the picking cascade re-requests
  // the SAME plate with variant=1, so variant must stay part of the key.
  for (const ThumbnailRequest &queued : queue) {
    if (queued.plateIndex == request.plateIndex
        && queued.variant == request.variant
        && queued.size == request.size) {
      return true;
    }
  }
  return false;
}

void RhiViewport::pruneThumbnailQueue(QList<ThumbnailRequest> &queue,
                                      int plateCount)
{
  // MP-THUMB: a plate delete shifts every higher index down; a queued
  // request for a now-out-of-range plate must be dropped at drain time (the
  // in-range survivors still capture the CURRENT live content of their
  // plate, which is exactly the mismatch-free contract the plate list
  // needs).
  const int valid = plateCount > 0 ? plateCount : 0;
  for (qsizetype i = queue.size() - 1; i >= 0; --i) {
    if (queue.at(i).plateIndex < 0 || queue.at(i).plateIndex >= valid)
      queue.removeAt(i);
  }
}

QMatrix4x4 RhiViewport::thumbnailCameraMvpForPlate(const CameraController &base,
                                                   int plateIndex,
                                                   int plateCount,
                                                   float bedWidth,
                                                   float bedDepth,
                                                   float bedOriginX,
                                                   float bedOriginY,
                                                   int bedShapeType,
                                                   float bedDiameter)
{
  // MP-THUMB layer 2: the capture camera must aim at the CAPTURED plate's
  // grid cell, not wherever the live viewport camera happens to look (the
  // old code mirrored the on-screen MVP, so every non-current plate's
  // thumbnail framed the current plate / came out blank or neighbor-shifted).
  // One layout source: PrepareSceneData::plateGridOffset (the same helper
  // BedGridPass and rebuildBedGeometry bake), one center formula: the
  // scene-frame plate center fitPlate() uses.
  CameraController camera = base;
  const int count = plateCount > 0 ? plateCount : 1;
  const int index = qBound(0, plateIndex, count - 1);
  // Full-grid scene extent (RhiViewport::updateSceneExtent contract, same
  // rect plateGridBounds() derives) so the far-plate targets validate in
  // clampTarget instead of clamping into the default 220mm box on a copied
  // camera. Computed from plateGridOffset itself -- never from a hand-rolled
  // stride.
  const int columns = PrepareSceneData::computePlateColumns(count);
  const float cellW = bedShapeType == 1 ? qMax(1.f, bedDiameter) : qMax(1.f, bedWidth);
  const float cellD = bedShapeType == 1 ? qMax(1.f, bedDiameter) : qMax(1.f, bedDepth);
  auto centerOf = [&, count](int plate) {
    float dx = 0.0f;
    float dz = 0.0f;
    PrepareSceneData::plateGridOffset(plate, count, bedWidth, bedDepth, dx, dz);
    return QVector3D(bedOriginX + bedWidth * 0.5f + dx, 0.f,
                     -(bedOriginY + bedDepth * 0.5f) + dz);
  };
  const QVector3D first = centerOf(0);
  const QRectF grid(QPointF(first.x() - cellW * 0.5f, first.z() - cellD * 0.5f),
                    QPointF(centerOf(columns - 1).x() + cellW * 0.5f,
                            centerOf(count - 1).z() + cellD * 0.5f));
  camera.setSceneExtent(float(grid.width()), float(grid.height()), 120.0f,
                        float(grid.top()), float(grid.left()));
  const QVector3D center = centerOf(index);
  camera.viewPlateOver(center);
  const float fitRadius = bedShapeType == 1
      ? bedDiameter * 0.5f
      : std::hypot(bedWidth, bedDepth) * 0.5f;
  camera.fitView(center.x(), center.y(), center.z(), fitRadius);
  return camera.fullProjection(1.0f) * camera.viewMatrix();
}

void RhiViewport::requestThumbnailCapture(int plateIndex, int size, int variant)
{
  // Phase 95 (THUMBCAP-01/03): real QRhi texture readback dispatch. The
  // previous solid-color stub (flat dark PNG fabricated on the GUI thread) is
  // removed. MP-THUMB: this ENQUEUES a deduplicated request and schedules a
  // render; synchronize() drains one request per frame into the renderer,
  // which performs the offscreen render + async readback inside render() and
  // delivers the QImage back via deliverThumbnail (queued). The former
  // single scalar slot overwrote itself when a multi-plate sweep queued
  // plates 0..N-1 in one tick, silently dropping every plate but the last.
  ThumbnailRequest request;
  request.plateIndex = plateIndex;
  request.size = qMax(32, size);
  request.variant = variant;
  if (thumbnailQueueContains(m_thumbnailQueue, request))
    return;  // already scheduled — one capture covers the whole pending batch
  m_thumbnailQueue.append(request);
  update();  // schedule synchronize()+render() on the render thread
}

void RhiViewport::deliverThumbnail(const QImage &image, int plateIndex, int variant)
{
  if (qEnvironmentVariableIsSet("OWZX_THUMB_DUMP")) {
    const QString dumpPath = QStringLiteral("/tmp/owzx_thumb.ppm");
    if (image.save(dumpPath))
      qInfo("[THUMB-DUMP] saved %dx%d to %s", image.width(), image.height(),
            qPrintable(dumpPath));
    else
      qWarning("[THUMB-DUMP] save FAILED");
  }
  // Phase 95 (THUMBCAP-03): GUI-thread delivery slot targeted by the
  // renderer's queued QMetaObject::invokeMethod. Encodes the captured QImage
  // to the base64 PNG m_lastThumbnailData format (preserving the exact format
  // the previous stub produced) so PreparePage.qml:3154 (lastThumbnailData)
  // and onThumbnailCaptured (PreparePage.qml:3081) keep working unchanged.
  // Phase 156 (CLOS-03): plateIndex is now forwarded through
  // thumbnailCapturedForPlate so the QML consumer can route captured bytes
  // back into PartPlate::setThumbnail for non-current plates (the gap that
  // forced Phase 151 to ship persisted-only). The legacy no-arg signal stays
  // for back-compat with existing lastThumbnailData bindings.
  if (image.isNull())
    return;
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  m_lastThumbnailData = QStringLiteral("data:image/png;base64,")
                        + QString::fromLatin1(bytes.toBase64());
  emit thumbnailCaptured();
  emit thumbnailCapturedForPlate(plateIndex, m_lastThumbnailData, variant);
}

// ── v5.16 (NAVIGATOR): bottom-left 3D navigator cube ──
// Upstream GLCanvas3D::_render_3d_navigator (GLCanvas3D.cpp:5669-5733) hosts
// ImGuizmo::ViewManipulate (ImGuizmo.cpp:2779-3140): a real 3D cube pinned to
// the canvas bottom-left corner whose orientation tracks the camera. Presses
// and drags on the cube are consumed before any scene interaction (upstream
// ImGui handles the ImGuizmo hit before GLCanvas3D::on_mouse), face/edge/
// corner clicks snap the view through a 40-frame interpolation, and cube
// drags rotate the camera with a horizon clamp.

// v5.16 (NAVIGATOR): label anchors are computed from navigatorRect(), which
// depends on the laid-out item height. QML binds them before layout completes
// (height is still the pre-layout value); the label model binding in
// NavigatorLabels.qml reads the viewport size first, so the QQuickItem
// width/height notify refreshes the anchors when layout settles. Camera
// rotation and hover re-emit navigatorLabelsChanged() directly below.

