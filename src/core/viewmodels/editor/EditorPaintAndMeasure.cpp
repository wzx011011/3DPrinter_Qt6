#include "core/viewmodels/editor/EditorViewModelInternal.h"

using namespace OWzx::EditorInternal;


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
  // Phase 120 (PAINT-01): drop the per-volume TriangleSelector cache too --
  // a stale selector would paint against the OLD mesh's triangle indices. Same
  // model-change signal (pitfall 6 rebuild contract).
  if (m_paintEngine)
    m_paintEngine->invalidate();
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

  // Lazy-construct the PaintEngine from the TriangleMesh source (TS-01). This
  // is a DIFFERENT accessor from the raycaster's ITS source: volumeMeshTriangleMesh
  // aliases onto &mesh (not &mesh.its) so TriangleSelector's `const TriangleMesh&`
  // ctor binds a stable reference. The shared_ptr is held by the cache entry so
  // the TriangleMesh outlives the selector.
  if (!m_paintEngine) {
    m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }

  // S4: shared stage-2 pick + shared chain. When the caller passes a
  // concrete (obj, vol) we narrow to exactly that volume; otherwise every
  // renderable volume of the picked object is a candidate.
  const bool narrowVolume = (obj >= 0 && vol >= 0);
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex,
      rayOrigin, rayDir,
      /*candidateObjectIndex=*/narrowVolume ? obj : -1,
      /*onlyVolumeIndex=*/narrowVolume ? vol : -1);
  if (!pick.hasHit)
    return false; // ray missed every candidate volume -- nothing to paint
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;

  // S4: the raycast already ran through the shared chain above (pick.hit).

  // PAINT-ALT-WHEEL-CLIP: cross-section plane (upstream threads
  // get_clipping_plane_in_volume_coordinates into every paint call and
  // rejects hits on the clipped side via is_mesh_point_clipped,
  // GLGizmoPainterBase.cpp:383-393). The bounding radius mirrors upstream
  // m_active_inst_bb_radius = instance_bounding_box().radius()
  // (GLGizmosCommon.cpp:272-273); m_fitHint.w() is the whole-scene fallback
  // when the selection box is not resolvable. This covers the GapFill tool
  // too -- it paints through the same brush path (PAINT-GAPFILL-PORT).
  double boundingRadius = double(m_fitHint.w());
  const QVariantMap worldBox =
      projectService_->selectionWorldBoundingBox({pickedSourceIndex});
  if (!worldBox.isEmpty()) {
    const double dx = worldBox[QStringLiteral("maxX")].toDouble() -
                      worldBox[QStringLiteral("minX")].toDouble();
    const double dy = worldBox[QStringLiteral("maxY")].toDouble() -
                      worldBox[QStringLiteral("minY")].toDouble();
    const double dz = worldBox[QStringLiteral("maxZ")].toDouble() -
                      worldBox[QStringLiteral("minZ")].toDouble();
    boundingRadius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  const Slic3r::Vec3d centerWorld = worldTransform.translation();
  const Slic3r::Vec3d forwardWorld(double(cameraForward.x()),
                                   double(cameraForward.y()),
                                   double(cameraForward.z()));
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      OWzx::buildPaintClippingPlane(m_paintClippingPosition, forwardWorld,
                                    centerWorld, boundingRadius,
                                    worldTransform);
  if (clippingPlane.is_active() &&
      clippingPlane.is_mesh_point_clipped(hit.meshLocalPosition))
    return false; // hit is on the clipped side -- nothing paintable there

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
  const bool painted = m_paintEngine->paintAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(brushRadius), cursor, ebt, trafoNoTranslate,
      cameraLocal,
      m_supportPaintOnOverhangsOnly ? m_supportPaintOverhangAngle : 0.f);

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
  const Slic3r::TriangleSelector *selector =
      m_paintEngine ? m_paintEngine->cachedSelectorForVolume(objectIndex,
                                                             volumeIndex)
                    : nullptr;
  if (selector)
  {
    const int kindInt =
        (m_activePaintKind < 0 || m_activePaintKind > 2) ? 0 : m_activePaintKind;
    const PaintKind kind = static_cast<PaintKind>(kindInt);
    // v5.16 (UNDO-04): capture the annotation before/after the write so the
    // stroke enters the undo stack (upstream Plater::_take_snapshot(
    // GizmoAction) per GLGizmoPainterBase stroke; consecutive strokes on
    // the same volume merge via PaintCommand::mergeWith).
    const QByteArray paintBefore = projectService_->capturePaintSnapshot(
        objectIndex, volumeIndex, kindInt);
    projectService_->writePaintToModelVolume(objectIndex, volumeIndex, kind,
                                             *selector);
    if (!paintBefore.isEmpty() && m_undoManager)
    {
      auto *cmd = new PaintCommand(objectIndex, volumeIndex, kindInt,
                                   paintBefore, projectService_, this);
      cmd->setNewResult(projectService_->capturePaintSnapshot(
          objectIndex, volumeIndex, kindInt));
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

  if (!m_paintEngine) {
    m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }

  // S4: shared stage-2 pick + shared chain (the raycaster lazy-constructs
  // inside the shared entry).
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;

  // PAINT-ALT-WHEEL-CLIP: the seed fill honours the cross-section plane the
  // same way the brush does -- a seed hit on the clipped side is rejected
  // (upstream threads get_clipping_plane_in_volume_coordinates into
  // seed_fill_select_triangles and gates the click via is_mesh_point_clipped,
  // GLGizmoPainterBase.cpp:383-393, 616).
  double boundingRadius = double(m_fitHint.w());
  const QVariantMap worldBox =
      projectService_->selectionWorldBoundingBox({pickedSourceIndex});
  if (!worldBox.isEmpty()) {
    const double dx = worldBox[QStringLiteral("maxX")].toDouble() -
                      worldBox[QStringLiteral("minX")].toDouble();
    const double dy = worldBox[QStringLiteral("maxY")].toDouble() -
                      worldBox[QStringLiteral("minY")].toDouble();
    const double dz = worldBox[QStringLiteral("maxZ")].toDouble() -
                      worldBox[QStringLiteral("minZ")].toDouble();
    boundingRadius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  const Slic3r::Vec3d centerWorld = worldTransform.translation();
  const Slic3r::Vec3d forwardWorld(double(cameraForward.x()),
                                   double(cameraForward.y()),
                                   double(cameraForward.z()));
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      OWzx::buildPaintClippingPlane(m_paintClippingPosition, forwardWorld,
                                    centerWorld, boundingRadius,
                                    worldTransform);
  if (clippingPlane.is_active() &&
      clippingPlane.is_mesh_point_clipped(hit.meshLocalPosition))
    return false; // seed hit is on the clipped side -- nothing fillable there

  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);
  const bool filled = m_paintEngine->smartFillAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(seedFillAngle),
      overhangsOnly ? float(overhangAngle) : 0.f, ebt, trafoNoTranslate);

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

  if (!m_paintEngine) {
    m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }

  // S4: shared stage-2 pick + shared chain.
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;

  // PAINT-ALT-WHEEL-CLIP: the bucket fill honours the cross-section plane the
  // same way the brush does -- a seed hit on the clipped side is rejected
  // (upstream threads the volume-coordinate clipping plane into
  // bucket_fill_select_triangles, GLGizmoPainterBase.cpp:781-787).
  double boundingRadius = double(m_fitHint.w());
  const QVariantMap worldBox =
      projectService_->selectionWorldBoundingBox({pickedSourceIndex});
  if (!worldBox.isEmpty()) {
    const double dx = worldBox[QStringLiteral("maxX")].toDouble() -
                      worldBox[QStringLiteral("minX")].toDouble();
    const double dy = worldBox[QStringLiteral("maxY")].toDouble() -
                      worldBox[QStringLiteral("minY")].toDouble();
    const double dz = worldBox[QStringLiteral("maxZ")].toDouble() -
                      worldBox[QStringLiteral("minZ")].toDouble();
    boundingRadius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  const Slic3r::Vec3d centerWorld = worldTransform.translation();
  const Slic3r::Vec3d forwardWorld(double(cameraForward.x()),
                                   double(cameraForward.y()),
                                   double(cameraForward.z()));
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      OWzx::buildPaintClippingPlane(m_paintClippingPosition, forwardWorld,
                                    centerWorld, boundingRadius,
                                    worldTransform);
  if (clippingPlane.is_active() &&
      clippingPlane.is_mesh_point_clipped(hit.meshLocalPosition))
    return false; // seed hit is on the clipped side -- nothing fillable there

  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  const Slic3r::EnforcerBlockerType ebt =
      static_cast<Slic3r::EnforcerBlockerType>(state);
  const bool filled = m_paintEngine->bucketFillAt(
      hit.objectIndex, hit.volumeIndex, int(hit.facetIdx),
      hit.meshLocalPosition, float(seedFillAngle), ebt, trafoNoTranslate,
      propagate);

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

  if (!m_paintEngine) {
    m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }

  // S4: shared stage-2 pick + shared chain (the raycaster lazy-constructs
  // inside the shared entry).
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;
  // S4: the chain's linear part (translation zeroed) feeds select_patch.
  Slic3r::Transform3d trafoNoTranslate = worldTransform;
  trafoNoTranslate.matrix().block<3, 1>(0, 3).setZero();

  // PAINT-ALT-WHEEL-CLIP: an anchor hit on the clipped side rejects the
  // stroke (the upstream HeightRange cursor would carry the plane too,
  // GLGizmoPainterBase.cpp:729).
  double boundingRadius = double(m_fitHint.w());
  const QVariantMap worldBox =
      projectService_->selectionWorldBoundingBox({pickedSourceIndex});
  if (!worldBox.isEmpty()) {
    const double dx = worldBox[QStringLiteral("maxX")].toDouble() -
                      worldBox[QStringLiteral("minX")].toDouble();
    const double dy = worldBox[QStringLiteral("maxY")].toDouble() -
                      worldBox[QStringLiteral("minY")].toDouble();
    const double dz = worldBox[QStringLiteral("maxZ")].toDouble() -
                      worldBox[QStringLiteral("minZ")].toDouble();
    boundingRadius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  const Slic3r::Vec3d centerWorld = worldTransform.translation();
  const Slic3r::Vec3d forwardWorld(double(cameraForward.x()),
                                   double(cameraForward.y()),
                                   double(cameraForward.z()));
  const Slic3r::TriangleSelector::ClippingPlane clippingPlane =
      OWzx::buildPaintClippingPlane(m_paintClippingPosition, forwardWorld,
                                    centerWorld, boundingRadius,
                                    worldTransform);
  if (clippingPlane.is_active() &&
      clippingPlane.is_mesh_point_clipped(hit.meshLocalPosition))
    return false; // anchor hit is on the clipped side -- nothing paintable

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
  bool anyPainted = m_paintEngine->paintHeightRangeAt(
      hit.objectIndex, hit.volumeIndex, zBotWorld, bandHeight, ebt,
      trafoWorldHeight, trafoNoTranslate, cameraLocal, int(hit.facetIdx));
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
      loadVolumeChainSource(projectService_);
  const int volumeCount = projectService_->objectVolumeCount(pickedSourceIndex);
  for (int v = 0; v < std::max(1, volumeCount); ++v) {
    if (v == hit.volumeIndex)
      continue;
    if (!volumeChainResolves(chainSource, pickedSourceIndex, v))
      continue; // not in the rendered frame -- nothing to band-paint
    const Slic3r::Transform3d volChain =
        volumeChainFor(chainSource, pickedSourceIndex, v);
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
    if (m_paintEngine->paintHeightRangeAt(pickedSourceIndex, v, zBotWorld,
                                          bandHeight, ebt, volTrafoWorldHeight,
                                          volTrafoNoTranslate, cameraLocal,
                                          firstInBandFacet)) {
      anyPainted = true;
      commitPaintedSelector(pickedSourceIndex, v, firstInBandFacet, state);
    }
  }
  return anyPainted;
}

void EditorViewModel::clearPaintOnObject(int objectIndex)
{
  if (m_paintEngine)
    m_paintEngine->clearObject(objectIndex);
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

// v5.16 (UNDO-04): PaintCommand undo/redo restored the ModelVolume
// FacetsAnnotation (supported/seam/mmu_segmentation facets). The PaintEngine's
// cached TriangleSelector does NOT observe that write, so it is re-synced here
// by deserializing the annotation into the cached selector (upstream
// equivalent: GLGizmoPainterBase::data_changed -> update_model_object keeps
// the gizmo selector and the model annotation in lockstep). Emits
// paintDataChanged + invalidates slice results so the overlay and the stale
// slice cache both drop the un-painted state.
void EditorViewModel::resyncPaintSelector(int objectIndex, int volumeIndex, int kind)
{
  if (!projectService_ || objectIndex < 0 || kind < 0 || kind > 2)
    return;
  if (!m_paintEngine) {
    m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
  }
  Slic3r::TriangleSelector *selector =
      m_paintEngine ? m_paintEngine->ensureSelector(objectIndex, volumeIndex)
                    : nullptr;
  if (!selector)
    return;
  if (projectService_->deserializePaintIntoSelector(
          objectIndex, volumeIndex, static_cast<PaintKind>(kind), *selector)) {
    emit paintDataChanged();
    invalidateSliceResultsForCurrentPlate();
  }
}

// Phase 121 (PAINT-02/OV-01): reverse data channel. Flattens the selected
// object's painted facets into a world-transformed byte stream the RHI overlay
// renderer + Software mirror consume. Wire format (little-endian, packed):
//   header: [int32 modeLabel, int32 triangleCount]
//   body:   triangleCount * [int32 state, float vx,vy,vz (3 verts)]   (40 B/ea)
// modeLabel is 1=Support, 2=Seam, 3=MMU (chosen from the gizmo the ViewModel
// last entered via setSupportPaintTool/seamPaintTool/mmuSelectedExtruder usage;
// here it is purely informational -- the renderer gates color mapping on its own
// m_gizmoMode). state is the TriangleSelector EnforcerBlockerType int value
// (1=Enforcer, 2=Blocker, 3..16=Extruder3..16) so the renderer can apply the
// correct per-state color (Support/Seam green/red, MMU per-extruder filament).
// PAINT-GAPFILL-PORT: state -3 is the reserved gap-fragment marker (facets
// below the gap-area threshold while the support gap-fill tool is active);
// renderers map it to a dedicated amber.
//
// World transform: PaintEngine::getFacets returns MESH-LOCAL vertices
// (TriangleSelector stores m_vertices in mesh space). The overlay must render in
// WORLD space (same as the model mesh), so each vertex is transformed by the
// S4 shared pick/render chain per volume -- the exact matrices the render
// submission walked, so the highlight sits on the rendered mesh under any
// instance rotation (the retired decomposed rebuild floated it off the mesh
// once the object was rotated). Here we emit libslic3r world coords (X,Y,Z up).
QByteArray EditorViewModel::paintOverlayData() const
{
  // const getter but getFacets may lazily build selectors. Reuse the same
  // m_paintEngine instance paintAtFacet builds; const_cast keeps the lazy build
  // confined to this getter (mirrors how the SceneRaycaster lazily builds from
  // projectService_ in the non-const pickMeasureFeatureAt). No mutation of
  // observable state beyond cache population.
  const int obj = selectedSourceObjectIndex();
  if (obj < 0 || !projectService_)
    return {};

  OWzx::PaintEngine *engine = m_paintEngine.get();
  if (!engine)
  {
    // Lazy-build the PaintEngine from the TriangleMesh source (same factory
    // lambda as paintAtFacet). const_cast because ensureSelector/getFacets are
    // non-const (lazy cache population); the cache is the only mutation.
    auto *self = const_cast<EditorViewModel *>(this);
    self->m_paintEngine = std::make_unique<OWzx::PaintEngine>(
        [svc = projectService_](int objIdx, int volIdx)
            -> std::shared_ptr<const Slic3r::TriangleMesh> {
          return svc ? svc->volumeMeshTriangleMesh(objIdx, volIdx) : nullptr;
        });
    engine = self->m_paintEngine.get();
  }
  if (!engine)
    return {};

  // S4: per-volume chains from the shared render channel.
  const VolumeChainSource chainSource =
      loadVolumeChainSource(projectService_);

  // Enumerate the relevant EnforcerBlockerType states. Support/Seam use only
  // Enforcer(1) + Blocker(2); MMU uses Extruder1..16 (values 1..16, where
  // Extruder1==ENFORCER and Extruder2==BLOCKER). To cover all three gizmos in
  // one stream (the renderer gates which to render by m_gizmoMode), enumerate
  // 1..16. hasFacets skips empty states so the stream stays minimal.
  struct TriRecord
  {
    qint32 state;
    float verts[9]; // 3 verts x (x,y,z)
  };
  std::vector<TriRecord> records;

  const int volumeCount = std::max(1, projectService_->objectVolumeCount(obj));
  for (int v = 0; v < volumeCount; ++v)
  {
    // S4: this volume's own chain; unrendered volumes have no highlight.
    if (!volumeChainResolves(chainSource, obj, v))
      continue;
    const Slic3r::Transform3d worldTransform =
        volumeChainFor(chainSource, obj, v);
    for (int stateInt = 1; stateInt <= 16; ++stateInt)
    {
      const Slic3r::EnforcerBlockerType state =
          static_cast<Slic3r::EnforcerBlockerType>(stateInt);
      if (!engine->hasFacets(obj, v, state))
        continue;
      auto its = engine->getFacets(obj, v, state);
      if (!its || its->indices.empty())
        continue;
      // Transform each vertex mesh-local -> world. The ITS is a compact
      // indexed set; indices reference into its->vertices.
      std::vector<Slic3r::Vec3f> worldVerts(its->vertices.size());
      for (size_t vi = 0; vi < its->vertices.size(); ++vi)
      {
        const Slic3r::Vec3f &ml = its->vertices[vi];
        const Slic3r::Vec3d w =
            worldTransform * Slic3r::Vec3d(double(ml.x()), double(ml.y()),
                                           double(ml.z()));
        worldVerts[vi] = Slic3r::Vec3f(float(w.x()), float(w.y()),
                                       float(w.z()));
      }
      for (const auto &idx : its->indices)
      {
        bool valid = true;
        for (int t = 0; t < 3; ++t)
        {
          if (idx[t] < 0 || size_t(idx[t]) >= worldVerts.size())
          {
            valid = false;
            break;
          }
        }
        if (!valid)
          continue;

        TriRecord rec;
        rec.state = stateInt;
        for (int t = 0; t < 3; ++t)
        {
          const Slic3r::Vec3f &wv = worldVerts[size_t(idx[t])];
          rec.verts[t * 3 + 0] = wv.x();
          rec.verts[t * 3 + 1] = wv.y();
          rec.verts[t * 3 + 2] = wv.z();
        }
        records.push_back(rec);
      }
    }

    // PAINT-GAPFILL-PORT: gap-fill tool view (upstream ToolType::GAP_FILL,
    // GLGizmoFdmSupports.cpp:378-386, + TrianglePatch::is_fragment,
    // GLGizmoPainterBase.cpp:1234-1236): with the gap-fill tool active on the
    // SUPPORT gizmo and a threshold set, surface the facets whose leaf area
    // is below it, marked with the dedicated -3 fragment marker (amber in the
    // renderers). getFacets cannot express this view (it merges leaves per
    // state and loses the sub-triangle identity), hence the dedicated reader.
    // PAINT-MMU-TOOLS: the MMU gizmo exposes the same tool (upstream MMU
    // GAP_FILL is isomorphic to the support one,
    // GLGizmoMmuSegmentation.cpp:703-704, 738-748) -- the -3 marker stays a
    // PREVIEW there (the fragment merge Perform belongs to a follow-up), so
    // the kind gate widens to Support(0) + Mmu(2), each with its own tool
    // chip channel.
    const bool gapFillToolActive =
        (m_activePaintKind == 0 && m_supportPaintToolType == 3) ||
        (m_activePaintKind == 2 && m_mmuPaintTool == 3);
    if (gapFillToolActive && m_supportPaintGapArea > 0.f)
    {
      auto fragments = engine->getGapFragments(obj, v, m_supportPaintGapArea);
      if (fragments && !fragments->indices.empty())
      {
        std::vector<Slic3r::Vec3f> worldVerts(fragments->vertices.size());
        for (size_t vi = 0; vi < fragments->vertices.size(); ++vi)
        {
          const Slic3r::Vec3f &ml = fragments->vertices[vi];
          const Slic3r::Vec3d w =
              worldTransform * Slic3r::Vec3d(double(ml.x()), double(ml.y()),
                                             double(ml.z()));
          worldVerts[vi] = Slic3r::Vec3f(float(w.x()), float(w.y()),
                                         float(w.z()));
        }
        for (const auto &idx : fragments->indices)
        {
          bool valid = true;
          for (int t = 0; t < 3; ++t)
          {
            if (idx[t] < 0 || size_t(idx[t]) >= worldVerts.size())
            {
              valid = false;
              break;
            }
          }
          if (!valid)
            continue;

          TriRecord rec;
          rec.state = -3;
          for (int t = 0; t < 3; ++t)
          {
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

  QByteArray bytes;
  bytes.reserve(int(sizeof(qint32) * 2 + records.size() * sizeof(TriRecord)));
  const qint32 modeLabel = 1; // informational; renderer gates by m_gizmoMode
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

// Phase 114 (MEASURE-03): out-of-line destructor so the unique_ptr<MeasureEngine>
// member (forward-declared in the header) destroys where MeasureEngine is
// complete. Empty body -- unique_ptr + the Qt parent-child ownership handle
