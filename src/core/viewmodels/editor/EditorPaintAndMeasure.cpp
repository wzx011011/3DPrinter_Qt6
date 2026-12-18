#include "core/viewmodels/editor/EditorViewModelInternal.h"

using namespace OWzx::EditorInternal;

namespace {
// Build the shared typed clipping state from the selection bounding sphere and
// the current camera forward. Both the CPU paint/fill paths and the renderer
// call through this same rule (makePaintClippingState); no parallel plane math.
OWzx::PaintClippingState makePaintClipState(const QVector4D &sphere,
                                            double ratio,
                                            const QVector3D &cameraForward)
{
  return OWzx::makePaintClippingState(
      ratio,
      Slic3r::Vec3d(double(cameraForward.x()), double(cameraForward.y()),
                    double(cameraForward.z())),
      Slic3r::Vec3d(double(sphere.x()), double(sphere.y()),
                    double(sphere.z())),
      double(sphere.w()));
}

// STALE-INDEX WIRING (crash log 2026-12-18T05:31:49Z follow-up): the measure
// "from" stash (m_measureFromObjectIndex / m_measureFromVolumeIndex /
// m_measureFromFacetIdx) and the MeasureEngine / SceneRaycaster / PaintEngine
// caches are keyed by (object, volume) indices that SHIFT when the scene
// topology changes (delete / import / cut-restore / reload / undo-restore).
// Without a reset, the next measure or paint entry feeds those stale indices
// into the engines. sceneTopologyChanged is the one signal every structural
// change already funnels through (refreshMeshCacheAndFitHint emits it on
// every add/delete/duplicate/import/cut-restore path; loadFinished /
// projectChanged fan it out via emitSceneTopologyClusterChanged), so this
// lazy one-time wiring (Qt::UniqueConnection dedupes the member-function
// connects) completes the invalidation contract the engine headers declare:
// "Call on model change (load / cut / boolean / simplify / drill / orient /
// arrange / delete-volume)". clearMeasureReadout resets the A/B stash and
// invalidateMeasureEngine drops the per-volume Measuring / MeshRaycaster /
// TriangleSelector caches together, keeping them consistent with each other.
//
// addPlate intentionally does NOT reset: it adds a plate without touching
// object identity, meshes, or indices, so a mid-measure stash stays exact.
void ensureMeasureTopologyWiring(EditorViewModel &vm)
{
  QObject::connect(&vm, &EditorViewModel::sceneTopologyChanged, &vm,
                   &EditorViewModel::invalidateMeasureEngine,
                   Qt::UniqueConnection);
  QObject::connect(&vm, &EditorViewModel::sceneTopologyChanged, &vm,
                   &EditorViewModel::clearMeasureReadout,
                   Qt::UniqueConnection);
}
} // namespace

QVector4D EditorViewModel::paintHoverPoint(int source, QVector3D rayOrigin,
                                         QVector3D rayDir, QVector3D cameraForward)
{
  const auto clip = makePaintClipState(paintClipAnchor(), m_paintClippingPosition,
                                      cameraForward);
  const auto pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, source, rayOrigin, rayDir, -1, -1,
      clip.active ? &clip : nullptr, paintInstanceIndex(source));
  if (!pick.hasHit)
    return {};
  const auto &point = pick.hit.worldPosition;
  return QVector4D(float(point.x()), float(point.y()), float(point.z()), 1.0f);
}

QString EditorViewModel::measureDirectDistanceText() const
{
  if (!m_measureReadout.valid || !m_measureReadout.hasDirectDistance)
    return {};
  // Upstream "Direct distance" row (distance_strict,
  // GLGizmoMeasure.cpp:2022): value + " mm".
  return QString::number(m_measureReadout.directDistance, 'f', 3) +
         QStringLiteral(" mm");
}

QString EditorViewModel::measureDistanceXyzText() const
{
  if (!m_measureReadout.valid || !m_measureReadout.hasDistanceXyz)
    return {};
  // Upstream "Distance XYZ" row (GLGizmoMeasure.cpp:2031 format_vec3):
  // "(x, y, z)". Skip when the vector is ~zero (mirrors the upstream
  // norm()>EPSILON gate at GLGizmoMeasure.cpp:2029).
  const QVector3D &v = m_measureReadout.distanceXyz;
  if (v.lengthSquared() < 1e-12f)
    return {};
  return QStringLiteral("(%1, %2, %3)")
      .arg(v.x(), 0, 'f', 3)
      .arg(v.y(), 0, 'f', 3)
      .arg(v.z(), 0, 'f', 3);
}

// Phase 240 (GIZ-05): in-scene measure overlay. Upstream renders the
// dimension line + anchors as 3D lines (GLGizmoMeasure render). The Qt6 RHI
// renderer draws the segment stream from this byte pipe; the numeric label
// is a 2D overlay projected from the 3D anchors (measureOverlayLabels +
// RhiViewport::projectWorldToScreen) because the RHI renderer has no text
// pipeline (documented upstream delta).
QByteArray EditorViewModel::measureOverlayData() const
{
  const QVector3D from = m_measureFromWorldPoint;
  const QVector3D to = m_measureHoverWorldPosition;
  // The dimension line exists when a "from" feature is stashed; a hover
  // anchor alone gets its cross marker.
  const bool hasFrom = m_measureFromFeatureValid;
  const bool hasTo = to.lengthSquared() > 1e-12f;
  if (!hasFrom && !hasTo)
    return {};

  // Segment soup: [int32 segmentCount] then N * 2 * [float x,y,z].
  QVector<float> pts;
  auto appendSegment = [&pts](const QVector3D &a, const QVector3D &b) {
    pts << a.x() << a.y() << a.z() << b.x() << b.y() << b.z();
  };
  auto appendCross = [&pts](const QVector3D &c) {
    // Small 3-axis cross marker around the anchor (screen-constant size is
    // not derivable here; 1mm world-size marker matches the assembly
    // overlay anchor scale).
    pts << c.x() - 1.f << c.y() << c.z() << c.x() + 1.f << c.y() << c.z();
    pts << c.x() << c.y() - 1.f << c.z() << c.x() << c.y() + 1.f << c.z();
    pts << c.x() << c.y() << c.z() - 1.f << c.x() << c.y() << c.z() + 1.f;
  };
  if (hasFrom)
    appendCross(from);
  if (hasTo)
    appendCross(to);
  if (hasFrom && hasTo)
    appendSegment(from, to);

  QByteArray bytes;
  const int segmentCount = pts.size() / 6;
  bytes.reserve(int(sizeof(int)) + pts.size() * int(sizeof(float)));
  bytes.append(reinterpret_cast<const char *>(&segmentCount), int(sizeof(int)));
  if (!pts.isEmpty())
    bytes.append(reinterpret_cast<const char *>(pts.constData()),
                 pts.size() * int(sizeof(float)));
  return bytes;
}

QVariantList EditorViewModel::measureOverlayLabels() const
{
  QVariantList labels;
  const QVector3D from = m_measureFromWorldPoint;
  const QVector3D to = m_measureHoverWorldPosition;
  const bool hasFrom = m_measureFromFeatureValid;
  const bool hasTo = to.lengthSquared() > 1e-12f;

  // Midpoint annotation for a valid distance readout (upstream draws the
  // value on the dimension line, GLGizmoMeasure.cpp dimension rendering).
  if (hasFrom && hasTo && m_measureReadout.valid && m_measureReadout.hasDirectDistance)
  {
    QVariantMap m;
    const QVector3D mid = (from + to) * 0.5f;
    m.insert(QStringLiteral("x"), double(mid.x()));
    m.insert(QStringLiteral("y"), double(mid.y()));
    m.insert(QStringLiteral("z"), double(mid.z()));
    m.insert(QStringLiteral("label"), measureDirectDistanceText());
    labels.append(m);
  }
  if (hasFrom && hasTo && m_measureReadout.valid && m_measureReadout.hasAngle)
  {
    QVariantMap m;
    const QVector3D mid = (from + to) * 0.5f + QVector3D(0.f, 4.f, 0.f);
    m.insert(QStringLiteral("x"), double(mid.x()));
    m.insert(QStringLiteral("y"), double(mid.y()));
    m.insert(QStringLiteral("z"), double(mid.z()));
    m.insert(QStringLiteral("label"), measureAngleText());
    labels.append(m);
  }
  return labels;
}

int EditorViewModel::measureEngineCachedCount() const
{
  return m_measureEngine ? int(m_measureEngine->cachedMeasuringCount()) : 0;
}

void EditorViewModel::clearMeasureReadout()
{
  // Phase 114 (MEASURE-03): reset the cached readout to the invalid defaults
  // + drop the "from" feature so the next hit starts a fresh two-click
  // measure. Always emits measureReadoutChanged so the QML bindings refresh
  // (mirrors the WTREAD-02 / FMAP-01 always-emit pattern).
  m_measureReadout = MeasureReadout{};
  m_measureFromFeatureValid = false;
  m_measureFromObjectIndex = -1;
  m_measureFromVolumeIndex = -1;
  m_measureFromFacetIdx = -1;
  m_measureFromWorldPoint = {};
  m_measureFromVolumeTranslation = {};
  m_measureFromVolumeRotationRad = {};
  m_measureFromVolumeScale = QVector3D(1.0f, 1.0f, 1.0f);
  m_measureFromForcePoint = false;
  // Phase 115 (MEASURE-04): clear the hovered-feature highlight so no stale
  // overlay marker lingers on cursor-leave / gizmo-deactivate.
  m_measureHoverFeatureKind = 0;
  m_measureHoverWorldPosition = {};
  emit measureReadoutChanged();
}

void EditorViewModel::invalidateMeasureEngine()
{
  // Phase 114 (MEASURE-03): drop the per-volume Measuring cache on mesh
  // change (load/cut/boolean/simplify/drill). Mirrors the upstream rebuild-
  // on-mesh-change signal (GLGizmoMeasure.cpp m_curr_measuring rebuild,
  // pitfall 6). Without this, a stale Measuring serves features from the
  // OLD mesh. No-op when HAS_LIBSLIC3R is off or the engine was never built.
  if (m_measureEngine)
    m_measureEngine->invalidate();
  // Phase 115 (MEASURE-04): drop the stage-2 raycaster cache too -- a stale
  // MeshRaycaster BVH would serve hits from the OLD mesh. Same model-change
  // signal as MeasureEngine (pitfall 6 rebuild contract).
  if (m_sceneRaycaster)
    m_sceneRaycaster->invalidate();
  // Phase 120 (PAINT-01): drop per-kind TriangleSelector caches on mesh change.
  for (auto &engine : m_paintEngines) {
    if (engine)
      engine->invalidate();
  }
}

OWzx::PaintEngine *EditorViewModel::ensurePaintEngineForKind(int kind) const
{
  const int slot = (kind >= 0 && kind <= 3) ? kind : 0;
  if (!m_paintEngines[size_t(slot)] && projectService_) {
    m_paintEngines[size_t(slot)] = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }
  return m_paintEngines[size_t(slot)].get();
}

OWzx::PaintEngine *EditorViewModel::cachedPaintEngineForKind(int kind) const
{
  const int slot = (kind >= 0 && kind <= 3) ? kind : 0;
  return m_paintEngines[size_t(slot)].get();
}

// B5-A: texture-displacement paint engines live at indices 4..11, one per
// layer slot, because each slot is its own annotation (the other kinds have
// exactly one annotation each, so their index == kind).
OWzx::PaintEngine *EditorViewModel::ensurePaintEngineForTextureSlot(int slot) const
{
  const int idx = 4 + clampedTextureSlot(slot);
  if (!m_paintEngines[size_t(idx)] && projectService_) {
    m_paintEngines[size_t(idx)] = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }
  return m_paintEngines[size_t(idx)].get();
}

OWzx::PaintEngine *EditorViewModel::cachedPaintEngineForTextureSlot(int slot) const
{
  return m_paintEngines[size_t(4 + clampedTextureSlot(slot))].get();
}

void EditorViewModel::hydratePaintSelectorIfNeeded(OWzx::PaintEngine *engine,
                                                   int objIdx, int volIdx,
                                                   int kind, int textureSlot) const
{
  if (!engine || !projectService_ || objIdx < 0 || volIdx < 0 || kind < 0 || kind > 4)
    return;
  if (engine->cachedSelectorForVolume(objIdx, volIdx) != nullptr)
    return;
  const PaintKind pk = static_cast<PaintKind>(kind);
  const int slot = pk == PaintKind::TextureDisplacement
                       ? clampedTextureSlot(textureSlot)
                       : 0;
  if (!projectService_->hasPaintOnModelVolume(objIdx, volIdx, pk, slot))
    return;
  if (Slic3r::TriangleSelector *selector = engine->ensureSelector(objIdx, volIdx))
    projectService_->deserializePaintIntoSelector(objIdx, volIdx, pk, *selector, slot);
}

namespace {
// Rebuild a Slic3r::Transform3d from the QML-facing translation/rotation/
// scale decomposition. Eigen types cannot be Q_PROPERTY members or cross
// QML, so the renderer decomposes the candidate worldTransform it already
// holds and the C++ side rebuilds it here. Uses the canonical
// Geometry::assemble_transform (the SAME helper ModelInstance::get_matrix
// uses, Geometry.hpp:354) so the composition matches the rest of the
// codebase byte-for-byte: T = translation * RotZ * RotY * RotX * Scale.
Slic3r::Transform3d rebuildWorldTransform(QVector3D translation,
                                          QVector3D rotationRad,
                                          QVector3D scale)
{
  return Slic3r::Geometry::assemble_transform(
      Slic3r::Vec3d(double(translation.x()), double(translation.y()),
                    double(translation.z())),
      Slic3r::Vec3d(double(rotationRad.x()), double(rotationRad.y()),
                    double(rotationRad.z())),
      Slic3r::Vec3d(double(scale.x()), double(scale.y()),
                    double(scale.z())));
}
} // namespace

bool EditorViewModel::computeMeasureReadoutFromHit(int objectIndex,
                                                   int volumeIndex,
                                                   int facetIdx,
                                                   QVector3D worldPoint,
                                                   QVector3D volumeTranslation,
                                                   QVector3D volumeRotationRad,
                                                   QVector3D volumeScale,
                                                   bool onlySelectPlane,
                                                   bool forcePointFeature)
{
  // Phase 114 (MEASURE-03): drive a measurement readout from a Phase 113
  // SceneRaycaster hit. This is the production wiring of MeasureEngine to
  // the QML layer: the renderer (RhiViewportRenderer) holds the
  // SceneRaycasterHit + the candidate worldTransform; it decomposes the
  // transform and calls this Q_INVOKABLE. The engine resolves the picked
  // feature (Measure::Measuring on the per-volume ITS, pitfall-6 scrubbed)
  // and, when a "from" feature is already cached, computes the readout
  // between them (Measure::get_measurement). Mirrors the upstream two-click
  // measure flow (GLGizmoMeasure.cpp m_selected_features first/second).
  //
  // ProjectService is required for the ITS source. Without it (or
  // without HAS_LIBSLIC3R), the readout stays invalid.
  if (!projectService_)
    return false;

  // Stale-index wiring: a topology change (delete / import / reload) must
  // never leave a stale A/B stash or engine cache behind (see the helper's
  // comment). Idempotent (Qt::UniqueConnection), so every entry re-arms it.
  ensureMeasureTopologyWiring(*this);

  // Lazy-construct the MeasureEngine on first use (ME-01). The ITS source
  // lambda captures projectService_ (non-owning -- EditorViewModel does not
  // own the service). The same accessor feeds the Phase 113 SceneRaycaster
  // in production, keeping per-volume ITS identity consistent.
  if (!m_measureEngine) {
    m_measureEngine = std::make_unique<OWzx::MeasureEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const indexed_triangle_set> {
          return svc ? svc->volumeMeshIts(objIdx, volIdx) : nullptr;
        });
  }

  // S4: the feature lift must use the same chain the pick hit through --
  // exact shared chain when the volume has a render batch (production path
  // via pickMeasureFeatureAt); the decomposed rebuild stays only as the
  // fallback for hits that arrive without a resident render channel (the
  // decomposed QML seam).
  const Slic3r::Vec3d worldPt(double(worldPoint.x()), double(worldPoint.y()),
                              double(worldPoint.z()));
  const VolumeChainSource chainSource = loadVolumeChainSource(projectService_);
  const Slic3r::Transform3d worldTran =
      volumeChainResolves(chainSource, objectIndex, volumeIndex)
          ? volumeChainFor(chainSource, objectIndex, volumeIndex)
          : rebuildWorldTransform(volumeTranslation, volumeRotationRad,
                                  volumeScale);

  // Resolve the feature at this hit (ME-02). The returned QtFeature is
  // pure POD (pitfall 6 scrubbed) -- safe to hold across calls.
  // 5.2 batch C: forcePointFeature implements the upstream Shift toggle
  // END TO END (GLGizmoMeasure.cpp:409-442): with Shift held the raw hit
  // point IS the feature (EMode::PointSelection, no edge/circle/plane
  // snapping) -- for the hover highlight AND for the A/B measurement, not
  // just the highlight. Measuring the snapped feature under Shift would
  // read Plane-Plane 0.0 between two hits on the same face where upstream
  // reads the true Point-Point distance.
  OWzx::QtFeature feature;
  if (forcePointFeature) {
    feature.valid = true;
    feature.kind = OWzx::FeatureKind::Point;
    feature.pt1 = worldPoint;
  } else {
    feature = m_measureEngine->getFeature(
        objectIndex, volumeIndex, static_cast<std::size_t>(facetIdx), worldPt,
        worldTran, onlySelectPlane);
  }
  if (!feature.valid)
    return false; // ray missed / facet out of range / no mesh

  // Phase 115 (MEASURE-04): update the hover highlight from the resolved
  // feature so the overlay reflects the picked feature type + position
  // (MS-03 visual feedback). This runs on every mouse-move hit (the
  // hover path calls this with the stage-2 hit).
  m_measureHoverFeatureKind = static_cast<int>(feature.kind);
  m_measureHoverWorldPosition = feature.pt1;

  if (!m_measureFromFeatureValid) {
    // First click: stash as the "from" feature, no readout yet.
    m_measureFromFeatureValid = true;
    m_measureFromObjectIndex = objectIndex;
    m_measureFromVolumeIndex = volumeIndex;
    m_measureFromFacetIdx = facetIdx;
    m_measureFromWorldPoint = worldPoint;
    m_measureFromVolumeTranslation = volumeTranslation;
    m_measureFromVolumeRotationRad = volumeRotationRad;
    m_measureFromVolumeScale = volumeScale;
    m_measureFromForcePoint = forcePointFeature;
    m_measureReadout = MeasureReadout{};
    emit measureReadoutChanged();
    return false;
  }

  // Second click: re-resolve the "from" feature from the stashed hit fields
  // (we stash the hit, not the feature, so the engine can rebuild the
  // SurfaceFeature on this side of the boundary without holding a libslic3r
  // object). Then measure feature-vs-fromFeature. S4: the from-side lift
  // resolves its chain live from the render channel (the same matrices the
  // from-feature was picked through); the decomposed rebuild only backs the
  // no-channel fallback.
  const Slic3r::Vec3d fromWorldPt(
      double(m_measureFromWorldPoint.x()), double(m_measureFromWorldPoint.y()),
      double(m_measureFromWorldPoint.z()));
  const Slic3r::Transform3d fromWorldTran =
      volumeChainResolves(chainSource, m_measureFromObjectIndex,
                          m_measureFromVolumeIndex)
          ? volumeChainFor(chainSource, m_measureFromObjectIndex,
                           m_measureFromVolumeIndex)
          : rebuildWorldTransform(m_measureFromVolumeTranslation,
                                  m_measureFromVolumeRotationRad,
                                  m_measureFromVolumeScale);
  // The from-side re-resolve honors the stash's Shift mode so both sides of
  // the A/B measurement use the same feature kind (Point-Point under Shift).
  OWzx::QtFeature fromFeature;
  if (m_measureFromForcePoint) {
    fromFeature.valid = true;
    fromFeature.kind = OWzx::FeatureKind::Point;
    fromFeature.pt1 = m_measureFromWorldPoint;
  } else {
    fromFeature = m_measureEngine->getFeature(
        m_measureFromObjectIndex, m_measureFromVolumeIndex,
        static_cast<std::size_t>(m_measureFromFacetIdx), fromWorldPt,
        fromWorldTran, onlySelectPlane);
  }
  if (!fromFeature.valid) {
    // The "from" feature is no longer resolvable (mesh changed without an
    // invalidate). Fall back: this hit becomes the new "from" feature.
    m_measureFromFeatureValid = true;
    m_measureFromObjectIndex = objectIndex;
    m_measureFromVolumeIndex = volumeIndex;
    m_measureFromFacetIdx = facetIdx;
    m_measureFromWorldPoint = worldPoint;
    m_measureFromVolumeTranslation = volumeTranslation;
    m_measureFromVolumeRotationRad = volumeRotationRad;
    m_measureFromVolumeScale = volumeScale;
    m_measureReadout = MeasureReadout{};
    emit measureReadoutChanged();
    return false;
  }

  // Compute the readout in WORLD space. Both features are resolved with
  // their own worldTransform; the measurement uses the SECOND hit's
  // worldTransform as the reference frame (mirrors upstream world_tran on
  // the active feature). The QtMeasurement is POD (pitfall 6 scrubbed).
  const OWzx::QtMeasurement m =
      m_measureEngine->measureFeatures(fromFeature, feature, worldTran);

  MeasureReadout out;
  out.valid = m.valid;
  out.hasAngle = m.hasAngle;
  out.angleDeg = m.hasAngle ? float(m.angleRad * kRadiansToDegrees) : 0.0f;
  out.hasPerpendicularDistance = m.hasPerpendicularDistance;
  out.perpendicularDistance = m.perpendicularDistance;
  out.hasDirectDistance = m.hasDirectDistance;
  out.directDistance = m.directDistance;
  out.hasDistanceXyz = m.hasDistanceXyz;
  out.distanceXyz = m.distanceXyz;
  m_measureReadout = out;
  emit measureReadoutChanged();
  return out.valid;
}

bool EditorViewModel::pickMeasureFeatureAt(QVector3D rayOrigin,
                                           QVector3D rayDirection,
                                           int pickedSourceIndex,
                                           bool shiftHeld)
{
  // Phase 115 (MEASURE-04): the snap UX entry point. Mirrors the upstream
  // GLGizmoMeasure mouse-move/click flow:
  //   1. Stage-1 (RhiViewport::pickSourceObjectAt) already narrowed the scene
  //      to pickedSourceIndex (cheap ray->AABB prefilter).
  //   2. Stage-2 (HERE -- SceneRaycaster::hitTest) runs the per-triangle ITS
  //      raycast over the candidate volume(s) only (pitfall 7 mitigation: NO
  //      whole-scene loop). Returns the closest world-space hit.
  //   3. The hit feeds computeMeasureReadoutFromHit (Phase 114 MeasureEngine::
  //      getFeature) which resolves the SurfaceFeature (Point/Edge/Circle/
  //      Plane) and drives the measure* readouts.
  //   4. shiftHeld implements the Shift toggle (GLGizmoMeasure.cpp:409-442):
  //      true forces EMode::PointSelection -- the raw world hit point is used
  //      as a Point feature (no feature snapping); false keeps the default
  //      FeatureSelection (snap to nearest edge/circle/plane).
  //
  // ProjectService is required for the ITS source. Without it (or without
  // HAS_LIBSLIC3R), no pick happens.
  if (!projectService_ || pickedSourceIndex < 0)
  {
    m_measureHoverFeatureKind = 0;
    m_measureHoverWorldPosition = {};
    emit measureReadoutChanged();
    return false;
  }

  // Stale-index wiring before the stage-2 raycast: a topology change must
  // never leave a stale A/B stash or MeshRaycaster cache behind (see
  // ensureMeasureTopologyWiring). Idempotent (Qt::UniqueConnection).
  ensureMeasureTopologyWiring(*this);

  // S4: the shared stage-2 pick -- one ITS-source lambda across all entries
  // (the SAME source MeasureEngine uses, Phase 112) + the shared pick/render
  // chain, so the resolved hit is the facet the render drew.
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex,
      rayOrigin, rayDirection);
  if (!pick.hasHit) {
    // Ray missed every candidate volume: clear the hover highlight so no
    // stale marker follows the cursor off the mesh.
    m_measureHoverFeatureKind = 0;
    m_measureHoverWorldPosition = {};
    emit measureReadoutChanged();
    return false;
  }
  const OWzx::SceneRaycasterHit &hit = pick.hit;

  // Drive the existing Phase 114 readout path with the resolved world-space
  // hit. computeMeasureReadoutFromHit stashes the first hit as the "from"
  // feature and measures the second against it (mirrors GLGizmoMeasure
  // two-click flow). It also updates m_measureHoverFeatureKind/Position from
  // the resolved feature (MS-03 visual feedback), so the default
  // FeatureSelection path needs no extra work here. The decomposed triplet is
  // only the readout core's no-channel fallback seam -- the core resolves the
  // exact shared chain from the render channel itself.
  // 5.2 batch C: shiftHeld threads the upstream PointSelection toggle through
  // the whole flow (raw point = the feature, GLGizmoMeasure.cpp:409-442).
  const QVector3D worldHit(float(hit.worldPosition.x()),
                           float(hit.worldPosition.y()),
                           float(hit.worldPosition.z()));
  const bool onlySelectPlane = false;  // full feature sniff (Point/Edge/Circle/Plane)
  computeMeasureReadoutFromHit(hit.objectIndex, hit.volumeIndex,
                               int(hit.facetIdx), worldHit,
                               QVector3D(), QVector3D(), QVector3D(),
                               onlySelectPlane, /*forcePointFeature=*/shiftHeld);
  return true;
}

// ===========================================================================
// Phase 120 (PAINT-01): paint-pick entry -- stage-2 raycast + PaintEngine.
// Mirrors pickMeasureFeatureAt's two-stage pattern but drives TriangleSelector
// instead of MeasureEngine. See EditorViewModel.h for the contract.
// ===========================================================================
bool EditorViewModel::paintAtFacet(int obj, int vol, int facetIdx,
                                   double hitX, double hitY, double hitZ,
                                   int state, double brushRadius, int cursorType,
                                   int pickedSourceIndex,
                                   QVector3D rayOrigin, QVector3D rayDir,
                                   QVector3D cameraPosition,
                                   QVector3D cameraForward)
{
  // TS-05: require the project service + a stage-1 survivor. Without
  // libslic3r's mesh there is nothing to paint; the early-out keeps QML safe.
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  // Stale-index wiring before the stage-2 raycast: a topology change must
  // never leave a stale TriangleSelector / MeshRaycaster cache behind (see
  // ensureMeasureTopologyWiring). Idempotent (Qt::UniqueConnection).
  ensureMeasureTopologyWiring(*this);

  // B5-A: kind 4 (TextureDisplacement) routes into the ACTIVE layer slot's
  // own engine (one selector cache per slot, one annotation per slot).
  const bool textureKind = (m_activePaintKind == 4);
  const int kindSlot = (m_activePaintKind >= 0 && m_activePaintKind <= 4) ? m_activePaintKind : 0;
  const int textureSlot = textureKind ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  OWzx::PaintEngine *paintEngine =
      textureKind ? ensurePaintEngineForTextureSlot(textureSlot)
                  : ensurePaintEngineForKind(kindSlot);
  if (!paintEngine)
    return false;

  // PAINT-ALT-WHEEL-CLIP: the one typed clipping state (selection bounding
  // sphere in the render frame + camera forward). The SAME state filters the
  // pick (upstream unproject_on_mesh drops clipped near hits) and feeds the
  // volume-local plane into the brush (get_clipping_plane_in_volume_
  // coordinates). No separate plane math.
  const OWzx::PaintClippingState clip = makePaintClipState(
      paintClipAnchor(), m_paintClippingPosition,
      cameraForward);

  // S4: shared stage-2 pick + shared chain. When the caller passes a
  // concrete (obj, vol) we narrow to exactly that volume; otherwise every
  // renderable volume of the picked object is a candidate.
  const bool narrowVolume = (obj >= 0 && vol >= 0);
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex,
      rayOrigin, rayDir,
      /*candidateObjectIndex=*/narrowVolume ? obj : -1,
      /*onlyVolumeIndex=*/narrowVolume ? vol : -1,
      clip.active ? &clip : nullptr, paintInstanceIndex(pickedSourceIndex));
  if (!pick.hasHit)
    return false; // ray missed every candidate volume -- nothing to paint
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      clip.toVolumeLocal(worldTransform);

  // trafo_no_translate for select_patch (TriangleSelector.hpp:309): the mesh->
  // world transform with the translation column zeroed. select_patch uses it to
  // transform cursor directions/normals (rotation + scale only). S4: derived
  // from the shared chain (its linear part), not a decomposed rebuild.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();
  const Slic3r::Vec3d cameraWorld(double(cameraPosition.x()),
                                  double(cameraPosition.y()),
                                  double(cameraPosition.z()));
  const Slic3r::Vec3d cameraLocalD = worldTransform.inverse() * cameraWorld;
  const Slic3r::Vec3f cameraLocal(float(cameraLocalD.x()),
                                  float(cameraLocalD.y()),
                                  float(cameraLocalD.z()));

  // Drive PaintEngine.paintAt on the hit volume. The mesh-local hit point
  // (TS-02 meshLocalPosition, preserved by SceneRaycaster) is the cursor
  // center; facetIdx from the ray is select_patch's facet_start.
  // Phase 240 (GIZ-02): the overhang filter angle threads through when
  // paint-on-overhangs-only is enabled (upstream threads
  // m_paint_on_overhangs_only ? m_highlight_by_angle_threshold_deg : 0.f
  // into every select_patch, GLGizmoPainterBase.cpp:805).
  const OWzx::PaintCursorType cursor =
      (cursorType == int(OWzx::PaintCursorType::Sphere))
          ? OWzx::PaintCursorType::Sphere
          : OWzx::PaintCursorType::Circle;
  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);
  hydratePaintSelectorIfNeeded(paintEngine, hit.objectIndex, hit.volumeIndex, kindSlot,
                               textureSlot);
  const bool painted = paintEngine->paintAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(brushRadius), cursor, ebt, trafoNoTranslate,
      cameraLocal,
      m_supportPaintOnOverhangsOnly ? m_supportPaintOverhangAngle : 0.f,
      clippingPlane);

  if (painted)
    commitPaintedSelector(hit.objectIndex, hit.volumeIndex,
                          int(hit.facetIdx), state);
  // hitX/hitY/hitZ are carried for future overlay anchoring (Phase 121) but
  // are not consumed here -- the authoritative hit is hit.meshLocalPosition.
  (void)hitX; (void)hitY; (void)hitZ;
  return painted;
}

void EditorViewModel::commitPaintedSelector(int objectIndex, int volumeIndex,
                                            int facetIdx, int state)
{
  // Mirror the (obj, vol, facetIdx) through the Qt data layer (back-compat
  // with m_paintData / setTriangleSupportState consumers). The authoritative
  // paint state lives in PaintEngine; this is a thin enum mirror so existing
  // QML that reads paintDataChanged still refreshes.
  setTriangleSupportState(objectIndex, facetIdx, state);

  // Phase 122/123 (PAINT-04/05): write the painted TriangleSelector back to
  // the ModelVolume FacetsAnnotation member so the slice consumes the paint.
  // Mirrors upstream update_model_object (GLGizmoFdmSupports.cpp:577 etc).
  // The selector is the authoritative source; FacetsAnnotation::set serializes
  // it + touch() (re-slice). cloneCurrentPlateModel deep-copies FacetsAnnotation
  // so the next slice flows the paint to PrintObject automatically.
  // B5-A: kind 4 writes the ACTIVE texture layer slot's mask and the
  // PaintCommand carries the slot (undo/redo target the same annotation).
  const bool textureKind = (m_activePaintKind == 4);
  const int kindInt =
      (m_activePaintKind < 0 || m_activePaintKind > 4) ? 0 : m_activePaintKind;
  const int textureSlot =
      textureKind ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  OWzx::PaintEngine *paintEngine =
      textureKind ? cachedPaintEngineForTextureSlot(textureSlot)
                  : cachedPaintEngineForKind(kindInt);
  const Slic3r::TriangleSelector *selector =
      paintEngine ? paintEngine->cachedSelectorForVolume(objectIndex, volumeIndex)
                  : nullptr;
  if (selector)
  {
    const PaintKind kind = static_cast<PaintKind>(kindInt);
    // v5.16 (UNDO-04): capture the annotation before/after the write so the
    // stroke enters the undo stack (upstream Plater::_take_snapshot(
    // GizmoAction) per GLGizmoPainterBase stroke; consecutive strokes on
    // the same (volume, kind, slot) merge via PaintCommand::mergeWith).
    const QByteArray paintBefore = projectService_->capturePaintSnapshot(
        objectIndex, volumeIndex, kindInt, textureSlot);
    projectService_->writePaintToModelVolume(objectIndex, volumeIndex, kind,
                                             *selector, textureSlot);
    if (!paintBefore.isEmpty() && m_undoManager)
    {
      auto *cmd = new PaintCommand(objectIndex, volumeIndex, kindInt,
                                   paintBefore, projectService_, this,
                                   textureKind ? textureSlot : -1);
      cmd->setNewResult(projectService_->capturePaintSnapshot(
          objectIndex, volumeIndex, kindInt, textureSlot));
      m_undoManager->push(cmd);
    }
  }
  emit paintDataChanged();
}

// ===========================================================================
// Phase 240 (GIZ-02): smart (seed) fill pick entry. Mirrors the upstream
// SMART_FILL tool click (GLGizmoPainterBase.cpp:773-781): the stage-2 hit
// seeds TriangleSelector::seed_fill_select_triangles (region growth bounded
// by the smart-fill angle + optional overhang filter), then
// seed_fill_apply_on_triangles commits the region. Same two-stage pick
// contract as paintAtFacet.
// ===========================================================================
bool EditorViewModel::smartFillAtFacet(int state,
                                       double seedFillAngle,
                                       bool overhangsOnly,
                                       double overhangAngle,
                                       int pickedSourceIndex,
                                       QVector3D rayOrigin, QVector3D rayDir,
                                       QVector3D cameraForward)
{
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const bool textureKind = (m_activePaintKind == 4);
  const int kindSlot = (m_activePaintKind >= 0 && m_activePaintKind <= 4) ? m_activePaintKind : 0;
  const int textureSlot = textureKind ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  OWzx::PaintEngine *paintEngine =
      textureKind ? ensurePaintEngineForTextureSlot(textureSlot)
                  : ensurePaintEngineForKind(kindSlot);
  if (!paintEngine)
    return false;

  // PAINT-ALT-WHEEL-CLIP: same typed clipping state as the brush; it filters
  // the pick (clipped near hits fall through) and feeds the seed fill.
  const OWzx::PaintClippingState clip = makePaintClipState(
      paintClipAnchor(), m_paintClippingPosition,
      cameraForward);

  // S4: shared stage-2 pick + shared chain (the raycaster lazy-constructs
  // inside the shared entry).
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir,
      /*candidateObjectIndex=*/ -1, /*onlyVolumeIndex=*/ -1,
      clip.active ? &clip : nullptr, paintInstanceIndex(pickedSourceIndex));
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      clip.toVolumeLocal(worldTransform);

  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);
  hydratePaintSelectorIfNeeded(paintEngine, hit.objectIndex, hit.volumeIndex, kindSlot,
                               textureSlot);
  const bool filled = paintEngine->smartFillAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(seedFillAngle),
      overhangsOnly ? float(overhangAngle) : 0.f, ebt, trafoNoTranslate,
      clippingPlane);

  if (filled)
    commitPaintedSelector(hit.objectIndex, hit.volumeIndex,
                          int(hit.facetIdx), state);
  return filled;
}

// ===========================================================================
// PAINT-MMU-TOOLS: bucket (connected-region) fill pick entry. Mirrors the
// upstream POINTER brush + BUCKET_FILL tool click
// (GLGizmoPainterBase.cpp:778-787): the stage-2 hit seeds
// TriangleSelector::bucket_fill_select_triangles (flood bounded by
// seedFillAngle / the hit facet only), after seed_fill_apply_on_triangles
// commits the region staged by the previous click. Same two-stage pick
// contract as smartFillAtFacet.
// ===========================================================================
bool EditorViewModel::bucketFillAtFacet(int state,
                                        double seedFillAngle,
                                        bool propagate,
                                        int pickedSourceIndex,
                                        QVector3D rayOrigin, QVector3D rayDir,
                                        QVector3D cameraForward)
{
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const bool textureKind = (m_activePaintKind == 4);
  const int kindSlot = (m_activePaintKind >= 0 && m_activePaintKind <= 4) ? m_activePaintKind : 0;
  const int textureSlot = textureKind ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  OWzx::PaintEngine *paintEngine =
      textureKind ? ensurePaintEngineForTextureSlot(textureSlot)
                  : ensurePaintEngineForKind(kindSlot);
  if (!paintEngine)
    return false;

  // PAINT-ALT-WHEEL-CLIP: same typed clipping state as the brush; it filters
  // the pick (clipped near hits fall through) and feeds the bucket fill.
  const OWzx::PaintClippingState clip = makePaintClipState(
      paintClipAnchor(), m_paintClippingPosition,
      cameraForward);

  // S4: shared stage-2 pick + shared chain.
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir,
      /*candidateObjectIndex=*/ -1, /*onlyVolumeIndex=*/ -1,
      clip.active ? &clip : nullptr, paintInstanceIndex(pickedSourceIndex));
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      clip.toVolumeLocal(worldTransform);

  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);
  hydratePaintSelectorIfNeeded(paintEngine, hit.objectIndex, hit.volumeIndex, kindSlot,
                               textureSlot);
  const bool filled = paintEngine->bucketFillAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(seedFillAngle), ebt, trafoNoTranslate,
      propagate, clippingPlane);

  if (filled)
    commitPaintedSelector(hit.objectIndex, hit.volumeIndex,
                          int(hit.facetIdx), state);
  return filled;
}

// ===========================================================================
// PAINT-MMU-TOOLS: height-range pick entry (upstream HEIGHT_RANGE brush,
// GLGizmoPainterBase.cpp:703-733). The world Z of the ray hit anchors the
// band [z_bot, z_bot + height]; the band is then applied to the hit volume
// AND every other part volume of the object whose facets intersect it
// (upstream get_projected_height_range loops the other meshes and picks the
// first in-band facet as that selector's select_patch entry,
// GLGizmoPainterBase.cpp:515-573).
// ===========================================================================
bool EditorViewModel::paintHeightRangeAt(int state, double height,
                                         int pickedSourceIndex,
                                         QVector3D rayOrigin, QVector3D rayDir,
                                         QVector3D cameraPosition,
                                         QVector3D cameraForward)
{
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const bool textureKind = (m_activePaintKind == 4);
  const int kindSlot = (m_activePaintKind >= 0 && m_activePaintKind <= 4) ? m_activePaintKind : 2;
  const int textureSlot = textureKind ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  OWzx::PaintEngine *paintEngine =
      textureKind ? ensurePaintEngineForTextureSlot(textureSlot)
                  : ensurePaintEngineForKind(kindSlot);
  if (!paintEngine)
    return false;

  // PAINT-ALT-WHEEL-CLIP: same typed clipping state as the brush; it filters
  // the pick (clipped near hits fall through) and feeds the band fill.
  const OWzx::PaintClippingState clip = makePaintClipState(
      paintClipAnchor(), m_paintClippingPosition,
      cameraForward);

  // S4: shared stage-2 pick + shared chain (the raycaster lazy-constructs
  // inside the shared entry).
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir,
      /*candidateObjectIndex=*/ -1, /*onlyVolumeIndex=*/ -1,
      clip.active ? &clip : nullptr, paintInstanceIndex(pickedSourceIndex));
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      clip.toVolumeLocal(worldTransform);
  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  // Upstream anchors the band at the WORLD Z of the ray hit (z_bot_world,
  // GLGizmoPainterBase.cpp:532) and clamps the span to
  // CursorHeightMin/Max (GLGizmoPainterBase.hpp:242-245). S4 re-review fix:
  // the vendored HeightRange cursor compares (trafo*point).z() against the
  // band in Z-UP world semantics (TriangleSelector.cpp:1154-1176, upstream
  // world == slic3r world). The GL chain's z column is the desktop depth
  // axis (GL Z = -slic3r Y), so the cursor consumes the height-frame
  // transform A^-1 * chain and the anchor is its z of the mesh-local hit
  // (== the GL world Y of the rendered hit).
  const Slic3r::Transform3d trafoWorldHeight =
      OWzx::glToSlic3rAxes() * worldTransform;
  const Slic3r::Vec3d hitWorldD =
      trafoWorldHeight * Slic3r::Vec3d(double(hit.meshLocalPosition.x()),
                                       double(hit.meshLocalPosition.y()),
                                       double(hit.meshLocalPosition.z()));
  const float zBotWorld = float(hitWorldD.z());
  const float bandHeight = qBound(0.1f, float(height), 8.0f);
  const float zTopWorld = zBotWorld + bandHeight;

  const Slic3r::Vec3d cameraWorld(double(cameraPosition.x()),
                                  double(cameraPosition.y()),
                                  double(cameraPosition.z()));
  const Slic3r::Vec3d cameraLocalD = worldTransform.inverse() * cameraWorld;
  const Slic3r::Vec3f cameraLocal(float(cameraLocalD.x()),
                                  float(cameraLocalD.y()),
                                  float(cameraLocalD.z()));

  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);

  // The hit volume paints through the full height-frame transform (the
  // HeightRange cursor transforms mesh points into Z-up world Z; upstream
  // passes trafo_matrix WITH translation here, GLGizmoPainterBase.cpp:729).
  hydratePaintSelectorIfNeeded(paintEngine, hit.objectIndex, hit.volumeIndex, kindSlot,
                               textureSlot);
  bool anyPainted = paintEngine->paintHeightRangeAt(
      hit.objectIndex, hit.volumeIndex, zBotWorld, bandHeight, ebt,
      trafoWorldHeight, trafoNoTranslate, cameraLocal, int(hit.facetIdx),
      clippingPlane);
  if (anyPainted)
    commitPaintedSelector(hit.objectIndex, hit.volumeIndex,
                          int(hit.facetIdx), state);

  // Cross-volume selection (upstream get_projected_height_range,
  // GLGizmoPainterBase.cpp:537-572): every OTHER part volume whose facets
  // intersect the band gets the same band cursor, seeded at its first
  // in-band facet (select_patch's hr branch scans all facets anyway -- the
  // seed only satisfies the facet_start contract). S4: each volume lifts
  // through ITS OWN chain (per-volume render batches differ once volume
  // matrices are non-identity).
  const VolumeChainSource chainSource =
      loadVolumeChainSource(projectService_, true);
  const int instance = paintInstanceIndex(pickedSourceIndex);
  const int volumeCount = projectService_->objectVolumeCount(pickedSourceIndex);
  for (int v = 0; v < std::max(1, volumeCount); ++v) {
    if (v == hit.volumeIndex)
      continue;
    if (!volumeChainResolves(chainSource, pickedSourceIndex, v, instance))
      continue; // not in the rendered frame -- nothing to band-paint
    const Slic3r::Transform3d volChain =
        rawVolumeChainFor(*projectService_, chainSource, pickedSourceIndex, v, instance);
    // Same height-frame conversion as the hit volume above: the band compares
    // Z-UP world Z, not GL depth.
    const Slic3r::Transform3d volTrafoWorldHeight =
        OWzx::glToSlic3rAxes() * volChain;
    Slic3r::Transform3d volTrafoNoTranslate = volChain;
    volTrafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();
    const std::shared_ptr<const indexed_triangle_set> its =
        projectService_->volumeMeshIts(pickedSourceIndex, v);
    if (!its)
      continue;
    int firstInBandFacet = -1;
    for (const auto &idx : its->indices) {
      if (idx[0] < 0 || idx[1] < 0 || idx[2] < 0 ||
          size_t(idx[0]) >= its->vertices.size() ||
          size_t(idx[1]) >= its->vertices.size() ||
          size_t(idx[2]) >= its->vertices.size())
        continue;
      float below = 0.f, above = 0.f;
      for (int k = 0; k < 3; ++k) {
        const Slic3r::Vec3f &p = its->vertices[size_t(idx[k])];
        const Slic3r::Vec3d w =
            volTrafoWorldHeight * Slic3r::Vec3d(double(p.x()), double(p.y()),
                                                double(p.z()));
        if (float(w.z()) < zBotWorld)
          ++below;
        else if (float(w.z()) > zTopWorld)
          ++above;
      }
      // Outside = all three verts below the band OR all three above it
      // (upstream outside_range, GLGizmoPainterBase.cpp:548-549).
      if (below < 3.f && above < 3.f) {
        firstInBandFacet = int(&idx - its->indices.data());
        break;
      }
    }
    if (firstInBandFacet < 0)
      continue;
    hydratePaintSelectorIfNeeded(paintEngine, pickedSourceIndex, v, kindSlot, textureSlot);
    if (paintEngine->paintHeightRangeAt(pickedSourceIndex, v, zBotWorld,
                                        bandHeight, ebt, volTrafoWorldHeight,
                                        volTrafoNoTranslate, cameraLocal,
                                        firstInBandFacet,
                                        clip.toVolumeLocal(volChain))) {
      anyPainted = true;
      commitPaintedSelector(pickedSourceIndex, v, firstInBandFacet, state);
    }
  }
  return anyPainted;
}

void EditorViewModel::clearPaintOnObject(int objectIndex)
{
  for (auto &engine : m_paintEngines) {
    if (engine)
      engine->clearObject(objectIndex);
  }
  // Also clear the back-compat m_paintData entries for this object so the Qt
  // data layer stays consistent with the PaintEngine state.
  for (auto it = m_paintData.begin(); it != m_paintData.end();) {
    if (it->objectIndex == objectIndex)
      it = m_paintData.erase(it);
    else
      ++it;
  }
  emit paintDataChanged();
}

void EditorViewModel::resyncPaintSelector(int objectIndex, int volumeIndex, int kind,
                                          int textureSlot)
{
  if (!projectService_ || objectIndex < 0 || kind < 0 || kind > 4)
    return;
  // B5-A: kind 4 with slot -1 re-syncs EVERY texture slot of the volume --
  // a stack reorder/remove moved masks between slots, so drop the cached
  // selectors (the next paint rebuilds from the model). A concrete slot
  // re-syncs just that slot's selector (PaintCommand undo/redo tail).
  if (kind == 4 && textureSlot < 0) {
    for (int slot = 0; slot < kTextureDisplacementMaxLayers; ++slot)
      if (OWzx::PaintEngine *slotEngine = cachedPaintEngineForTextureSlot(slot))
        slotEngine->invalidateVolume(objectIndex, volumeIndex);
    emit paintDataChanged();
    invalidateSliceResultsForCurrentPlate();
    return;
  }
  const int slot = kind == 4 ? clampedTextureSlot(textureSlot) : 0;
  OWzx::PaintEngine *paintEngine =
      kind == 4 ? ensurePaintEngineForTextureSlot(slot) : ensurePaintEngineForKind(kind);
  Slic3r::TriangleSelector *selector =
      paintEngine ? paintEngine->ensureSelector(objectIndex, volumeIndex)
                  : nullptr;
  if (!selector)
    return;
  if (projectService_->deserializePaintIntoSelector(
          objectIndex, volumeIndex, static_cast<PaintKind>(kind), *selector, slot)) {
    emit paintDataChanged();
    invalidateSliceResultsForCurrentPlate();
  }
}

QByteArray EditorViewModel::paintOverlayData() const
{
  if (!projectService_)
    return {};

  // Persistent MMU mode when MMU paint gizmo is active (kind == 2) OR no paint
  // gizmo is active (kind < 0); Support (0), Seam (1) and FuzzySkin (3,
  // Batch 4B) stay scoped to the selected object.
  const bool mmuPersistentMode = (m_activePaintKind == 2 || m_activePaintKind < 0);
  // B5-A: kind 4 overlays the ACTIVE texture slot's mask (the slot the
  // strokes go into -- switching activeTextureLayerIndex emits
  // paintDataChanged so this re-evaluates).
  const bool textureMode = (m_activePaintKind == 4);
  const int textureSlot = textureMode ? clampedTextureSlot(m_activeTextureLayerIndex) : 0;
  const int kindSlot = mmuPersistentMode ? 2 : m_activePaintKind;
  OWzx::PaintEngine *engine =
      textureMode ? ensurePaintEngineForTextureSlot(textureSlot)
                  : ensurePaintEngineForKind(kindSlot);
  if (!engine)
    return {};

  const VolumeChainSource chainSource =
      loadVolumeChainSource(projectService_, true);

  struct TriRecord
  {
    qint32 state;
    float verts[9]; // 3 verts x (x,y,z)
  };
  std::vector<TriRecord> records;

  const int selectedObj = selectedSourceObjectIndex();
  QList<int> targetObjects;
  // InstancesHider isolates the active target in all three painters.
  if (m_activePaintKind < 0) {
    const int objCount = projectService_->modelCount();
    targetObjects.reserve(objCount);
    for (int i = 0; i < objCount; ++i)
      targetObjects.append(i);
  } else if (selectedObj >= 0) {
    targetObjects.append(selectedObj);
  } else {
    return {};
  }

  const bool gapFillToolActive =
      (m_activePaintKind == 0 && m_supportPaintToolType == 3) ||
      (m_activePaintKind == 2 && m_mmuPaintTool == 3);

  for (const int obj : targetObjects) {
    const int instance = obj == selectedObj ? paintInstanceIndex(obj) : -1;
    const int volumeCount = std::max(1, projectService_->objectVolumeCount(obj));
    for (int v = 0; v < volumeCount; ++v) {
      if (!volumeChainResolves(chainSource, obj, v, instance))
        continue;
      hydratePaintSelectorIfNeeded(engine, obj, v, kindSlot, textureSlot);
      if (engine->cachedSelectorForVolume(obj, v) == nullptr)
        continue;

      const Slic3r::Transform3d worldTransform =
          rawVolumeChainFor(*projectService_, chainSource, obj, v, instance);
      for (int stateInt = 1; stateInt <= 16; ++stateInt) {
        const Slic3r::EnforcerBlockerType state =
            static_cast<Slic3r::EnforcerBlockerType>(stateInt);
        if (!engine->hasFacets(obj, v, state))
          continue;
        auto its = engine->getFacets(obj, v, state);
        if (!its || its->indices.empty())
          continue;
        std::vector<Slic3r::Vec3f> worldVerts(its->vertices.size());
        for (size_t vi = 0; vi < its->vertices.size(); ++vi) {
          const Slic3r::Vec3f &ml = its->vertices[vi];
          const Slic3r::Vec3d w =
              worldTransform * Slic3r::Vec3d(double(ml.x()), double(ml.y()),
                                             double(ml.z()));
          worldVerts[vi] = Slic3r::Vec3f(float(w.x()), float(w.y()),
                                         float(w.z()));
        }
        for (const auto &idx : its->indices) {
          bool valid = true;
          for (int t = 0; t < 3; ++t) {
            if (idx[t] < 0 || size_t(idx[t]) >= worldVerts.size()) {
              valid = false;
              break;
            }
          }
          if (!valid)
            continue;

          TriRecord rec;
          rec.state = stateInt;
          for (int t = 0; t < 3; ++t) {
            const Slic3r::Vec3f &wv = worldVerts[size_t(idx[t])];
            rec.verts[t * 3 + 0] = wv.x();
            rec.verts[t * 3 + 1] = wv.y();
            rec.verts[t * 3 + 2] = wv.z();
          }
          records.push_back(rec);
        }
      }

      if (gapFillToolActive && obj == selectedObj && m_supportPaintGapArea > 0.f) {
        auto fragments = engine->getGapFragments(obj, v, m_supportPaintGapArea);
        if (fragments && !fragments->indices.empty()) {
          std::vector<Slic3r::Vec3f> worldVerts(fragments->vertices.size());
          for (size_t vi = 0; vi < fragments->vertices.size(); ++vi) {
            const Slic3r::Vec3f &ml = fragments->vertices[vi];
            const Slic3r::Vec3d w =
                worldTransform * Slic3r::Vec3d(double(ml.x()), double(ml.y()),
                                               double(ml.z()));
            worldVerts[vi] = Slic3r::Vec3f(float(w.x()), float(w.y()),
                                           float(w.z()));
          }
          for (const auto &idx : fragments->indices) {
            bool valid = true;
            for (int t = 0; t < 3; ++t) {
              if (idx[t] < 0 || size_t(idx[t]) >= worldVerts.size()) {
                valid = false;
                break;
              }
            }
            if (!valid)
              continue;

            TriRecord rec;
            rec.state = -3;
            for (int t = 0; t < 3; ++t) {
              const Slic3r::Vec3f &wv = worldVerts[size_t(idx[t])];
              rec.verts[t * 3 + 0] = wv.x();
              rec.verts[t * 3 + 1] = wv.y();
              rec.verts[t * 3 + 2] = wv.z();
            }
            records.push_back(rec);
          }
        }
      }
    }
  }

  QByteArray bytes;
  bytes.reserve(int(sizeof(qint32) * 2 + records.size() * sizeof(TriRecord)));
  // modeLabel: 1=support, 2=seam, 3=MMU(persistent), 4=FuzzySkin (Batch 4B),
  // 5=texture displacement, active slot (B5-A; Batch B's renderer keys the
  // layer-slot styling off this).
  const qint32 modeLabel = mmuPersistentMode ? 3
      : (m_activePaintKind == 1 ? 2 : (m_activePaintKind == 3 ? 4
                              : (m_activePaintKind == 4 ? 5 : 1)));
  const qint32 triCount = qint32(records.size());
  bytes.append(reinterpret_cast<const char *>(&modeLabel), sizeof(qint32));
  bytes.append(reinterpret_cast<const char *>(&triCount), sizeof(qint32));
  if (!records.empty())
    bytes.append(reinterpret_cast<const char *>(records.data()),
                 int(records.size() * sizeof(TriRecord)));
  return bytes;
}

// Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors as hex strings.
// Mirrors PreviewViewModel::extruderColor (upstream 8-color cycle). The overlay
// renderer maps ExtruderN -> colors[N-1] (QColor(hex)); missing entries fall
// back to the cycle so an out-of-range index never yields an empty color.
QVariantList EditorViewModel::extrudersColors() const
{
  // Phase 223 (FIL-COLOUR-UNIFY): read the configured filament colours (same
  // source as mmuExtruderColors / plateFilamentColours) so the painted MMU
  // faces match the swatch UI. Falls back to the 8-colour cycle only to pad
  // out-of-range extruder indices or a missing config source.
  static const char *kCycle[] = {
      "#009688", "#f44336", "#2196f3", "#ff9800",
      "#9c27b0", "#4caf50", "#ff5722", "#607d8b",
  };
  const QStringList cfg = projectService_ ? projectService_->plateFilamentColours() : QStringList{};
  // C6: slot i's swatch is the project colour of slot i (falling back to
  // its preset's colour) -- the same value the slice config carries.
  QVariantList out;
  const int n = std::max(1, m_mmuExtruderCount);
  out.reserve(n);
  for (int i = 0; i < n; ++i) {
    QString c;
    if (configViewModel_ && i < configViewModel_->filamentSlotCount())
      c = configViewModel_->filamentColourForSlot(i);
    if (c.isEmpty())
      c = i < cfg.size() ? cfg[i] : QString::fromUtf8(kCycle[size_t(i) % 8]);
    out.append(QVariant(c));
  }
  return out;
}

namespace {

int countSupportFacetsFromEngine(const ProjectService *projectService,
                                 OWzx::PaintEngine *engine,
                                 Slic3r::EnforcerBlockerType targetState)
{
  if (!projectService || !engine)
    return 0;
  int total = 0;
  for (int oi = 0; oi < projectService->modelCount(); ++oi) {
    const int volumes = projectService->objectVolumeCount(oi);
    for (int vi = 0; vi < volumes; ++vi) {
      const auto *selector = engine->cachedSelectorForVolume(oi, vi);
      if (!selector && projectService->hasPaintOnModelVolume(oi, vi, PaintKind::Support)) {
        if (auto *loaded = engine->ensureSelector(oi, vi)) {
          projectService->deserializePaintIntoSelector(oi, vi, PaintKind::Support, *loaded);
          selector = loaded;
        }
      }
      // Counting the leaves does not require materializing a second triangle mesh.
      if (selector)
        total += selector->num_facets(targetState);
    }
  }
  return total;
}

}  // namespace

void EditorViewModel::clearSupportPaintOnSelection()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0 && projectService_ && projectService_->rawModel()
      && size_t(obj) < projectService_->rawModel()->objects.size()) {
    const auto *mo = projectService_->rawModel()->objects[size_t(obj)];
    QList<std::pair<int, QByteArray>> beforeSnaps;
    if (mo) {
      beforeSnaps.reserve(int(mo->volumes.size()));
      for (int vi = 0; vi < int(mo->volumes.size()); ++vi) {
        if (mo->volumes[size_t(vi)])
          beforeSnaps.append({vi, projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Support))});
      }
    }
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Support)))
      engine->clearObject(obj);
    for (auto &entry : m_paintData) {
      if (entry.objectIndex == obj)
        entry.clearAll();
    }
    for (const auto &[vi, _] : beforeSnaps)
      projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Support);

    QList<PaintCommand *> cmds;
    for (const auto &[vi, before] : beforeSnaps) {
      const QByteArray after = projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Support));
      if (!before.isEmpty() && after != before) {
        auto *cmd = new PaintCommand(obj, vi, int(PaintKind::Support), before, projectService_, this);
        cmd->setNewResult(after);
        cmds.append(cmd);
      }
    }
    if (!cmds.isEmpty()) {
      if (m_undoManager) {
        // Macro prevents mergeWith from collapsing Clear into the previous stroke.
        m_undoManager->beginMacro(tr("Clear Support Paint"));
        for (PaintCommand *cmd : cmds)
          m_undoManager->push(cmd);
        m_undoManager->endMacro();
      } else {
        qDeleteAll(cmds);
      }
      invalidateSliceResultsForPlate(projectService_->plateIndexForObject(obj));
    }
  }
  emitPaintClusterChanged();
  emit paintDataChanged();
}

void EditorViewModel::clearSeamPaintOnSelection()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0 && projectService_ && projectService_->rawModel()
      && size_t(obj) < projectService_->rawModel()->objects.size()) {
    const auto *mo = projectService_->rawModel()->objects[size_t(obj)];
    QList<std::pair<int, QByteArray>> beforeSnaps;
    if (mo) {
      beforeSnaps.reserve(int(mo->volumes.size()));
      for (int vi = 0; vi < int(mo->volumes.size()); ++vi) {
        if (mo->volumes[size_t(vi)])
          beforeSnaps.append({vi, projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Seam))});
      }
    }
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Seam)))
      engine->clearObject(obj);
    for (const auto &[vi, _] : beforeSnaps)
      projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Seam);

    QList<PaintCommand *> cmds;
    for (const auto &[vi, before] : beforeSnaps) {
      const QByteArray after = projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Seam));
      if (!before.isEmpty() && after != before) {
        auto *cmd = new PaintCommand(obj, vi, int(PaintKind::Seam), before, projectService_, this);
        cmd->setNewResult(after);
        cmds.append(cmd);
      }
    }
    if (!cmds.isEmpty()) {
      if (m_undoManager) {
        m_undoManager->beginMacro(tr("Clear Seam Paint"));
        for (PaintCommand *cmd : cmds)
          m_undoManager->push(cmd);
        m_undoManager->endMacro();
      } else {
        qDeleteAll(cmds);
      }
      invalidateSliceResultsForPlate(projectService_->plateIndexForObject(obj));
    }
  }
  emitPaintClusterChanged();
  emit paintDataChanged();
}

bool EditorViewModel::clearMmuSegmentation()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0 && projectService_ && projectService_->rawModel()
      && size_t(obj) < projectService_->rawModel()->objects.size()) {
    const auto *mo = projectService_->rawModel()->objects[size_t(obj)];
    QList<std::pair<int, QByteArray>> beforeSnaps;
    if (mo) {
      beforeSnaps.reserve(int(mo->volumes.size()));
      for (int vi = 0; vi < int(mo->volumes.size()); ++vi) {
        if (mo->volumes[size_t(vi)])
          beforeSnaps.append({vi, projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Mmu))});
      }
    }
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Mmu)))
      engine->clearObject(obj);
    for (const auto &[vi, _] : beforeSnaps)
      projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Mmu);

    QList<PaintCommand *> cmds;
    for (const auto &[vi, before] : beforeSnaps) {
      const QByteArray after = projectService_->capturePaintSnapshot(obj, vi, int(PaintKind::Mmu));
      if (!before.isEmpty() && after != before) {
        auto *cmd = new PaintCommand(obj, vi, int(PaintKind::Mmu), before, projectService_, this);
        cmd->setNewResult(after);
        cmds.append(cmd);
      }
    }
    if (!cmds.isEmpty()) {
      if (m_undoManager) {
        m_undoManager->beginMacro(tr("Clear Color Paint"));
        for (PaintCommand *cmd : cmds)
          m_undoManager->push(cmd);
        m_undoManager->endMacro();
      } else {
        qDeleteAll(cmds);
      }
      invalidateSliceResultsForPlate(projectService_->plateIndexForObject(obj));
    }
  }
  emit stateChanged();
  emit paintDataChanged();
  return true;
}

int EditorViewModel::enforcedSupportCount() const
{
  if (projectService_ && projectService_->modelCount() > 0) {
    if (OWzx::PaintEngine *engine = ensurePaintEngineForKind(int(PaintKind::Support)))
      return countSupportFacetsFromEngine(projectService_, engine, Slic3r::EnforcerBlockerType::ENFORCER);
  }
  int total = 0;
  for (const auto &obj : m_paintData)
    total += obj.enforcedCount();
  return total;
}

int EditorViewModel::blockedSupportCount() const
{
  if (projectService_ && projectService_->modelCount() > 0) {
    if (OWzx::PaintEngine *engine = ensurePaintEngineForKind(int(PaintKind::Support)))
      return countSupportFacetsFromEngine(projectService_, engine, Slic3r::EnforcerBlockerType::BLOCKER);
  }
  int total = 0;
  for (const auto &obj : m_paintData)
    total += obj.blockedCount();
  return total;
}

int EditorViewModel::totalPaintedTriangleCount() const
{
  if (projectService_ && projectService_->modelCount() > 0)
    return enforcedSupportCount() + blockedSupportCount();
  int total = 0;
  for (const auto &obj : m_paintData)
    for (const auto &tri : obj.triangles)
      if (tri.state != OWzx::SupportPaintState::None) ++total;
  return total;
}

void EditorViewModel::setTriangleSupportState(int objectIndex, int triangleIndex, int paintState)
{
  for (auto &obj : m_paintData) {
    if (obj.objectIndex == objectIndex) {
      obj.setTriangleState(triangleIndex,
                           static_cast<OWzx::SupportPaintState>(paintState));
      emit paintDataChanged();
      return;
    }
  }
  OWzx::ObjectPaintData newObj;
  newObj.objectIndex = objectIndex;
  newObj.setTriangleState(triangleIndex,
                           static_cast<OWzx::SupportPaintState>(paintState));
  m_paintData.push_back(newObj);
  emit paintDataChanged();
}

void EditorViewModel::clearAllPaintData()
{
  clearSupportPaintOnSelection();
}

// Phase 114 (MEASURE-03): out-of-line destructor so the unique_ptr<MeasureEngine>
// member (forward-declared in the header) destroys where MeasureEngine is
// complete. Empty body -- unique_ptr + the Qt parent-child ownership handle
