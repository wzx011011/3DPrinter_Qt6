#include "core/model/PlateDock.h"
#include "PrepareSceneData.h"

// Single source of the plate-grid layout formula shared with PartPlateList.
#include "core/model/PartPlateGridLayout.h"

#include "core/rendering/PickingRaycaster.h"
#include "core/rendering/SceneRenderStore.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#include <QHash>
#include <QPair>

// O3: vendored meshoptimizer (third_party/meshoptimizer, MIT) -- per-batch
// vertex-cache index reordering in the v3 parse.
#include <meshoptimizer.h>

namespace
{
  // P15.1 volume tint (upstream color_from_model_volume, 3DScene.cpp:400-437,
  // then adjust_color_for_rendering :93-103). Single truth shared by all
  // three batch builders (v1 walk, v2 walk, snapshot rebuild). The v2.5.3
  // Precise Seam subtypes ride the GLVolume *_COL translucent colors
  // (3DScene.cpp:204-209: strong Center/Left/Right warm oranges, weak
  // Enforced green / Neutral gray / Blocked red).
  void applyUpstreamVolumeTint(int volumeType, int extruderId, bool printable,
                               const QList<QVector4D> &extruderColors,
                               float *rOut, float *gOut, float *bOut, float *aOut)
  {
    float r = 0.8f;
    float g = 0.8f;
    float b = 0.8f;
    float a = 1.0f;
    switch (volumeType) {
    case 1: r = 0.3f; g = 0.3f; b = 0.3f; a = 0.4f; break; // MODEL_NEGTIVE_COL
    case 2: r = 1.0f; g = 1.0f; b = 0.0f; a = 0.6f; break; // MODEL_MIDIFIER_COL
    case 3: r = 1.0f; g = 0.3f; b = 0.3f; a = 0.4f; break; // SUPPORT_BLOCKER_COL
    case 4: r = 0.3f; g = 0.3f; b = 1.0f; a = 0.4f; break; // SUPPORT_ENFORCER_COL
    case 5: r = 1.0f;   g = 0.627f; b = 0.082f; a = 0.6f; break; // PRECISE_SEAM_CENTER_COL (FFA015 orange)
    case 6: r = 1.0f;   g = 0.753f; b = 0.0f;   a = 0.6f; break; // PRECISE_SEAM_LEFT_COL (FFC000 golden)
    case 7: r = 1.0f;   g = 0.514f; b = 0.0f;   a = 0.6f; break; // PRECISE_SEAM_RIGHT_COL (FF8300 dark orange)
    case 8: r = 0.412f; g = 0.820f; b = 0.412f; a = 0.6f; break; // PRECISE_SEAM_ENFORCED_COL (69D169 green)
    case 9: r = 0.820f; g = 0.412f; b = 0.412f; a = 0.6f; break; // PRECISE_SEAM_BLOCKED_COL (D16969 red)
    case 10: r = 0.655f; g = 0.655f; b = 0.655f; a = 0.6f; break; // PRECISE_SEAM_NEUTRAL_COL (A7A7A7 gray)
    default: {
      if (!extruderColors.isEmpty()) {
        int colorIndex = extruderId - 1;
        if (colorIndex < 0 || colorIndex >= extruderColors.size())
          colorIndex = 0;
        const QVector4D color = extruderColors.at(colorIndex);
        r = color.x();
        g = color.y();
        b = color.z();
        a = color.w() > 0.0f ? color.w() : 1.0f;
      }
      if (!printable) { // UNPRINTABLE_COLOR (3DScene.cpp:170)
        r = 0.0f; g = 0.0f; b = 0.0f; a = 0.5f;
      }
      break;
    }
    }
    // adjust_color_for_rendering (3DScene.cpp:93-103): fully transparent
    // materials render white @0.3 alpha, near-black lifts to 0.2 so black
    // filament stays visible on the dark theme.
    if (a < 0.1f) {
      r = 1.0f; g = 1.0f; b = 1.0f; a = 0.3f;
    } else if (r < 0.2f && g < 0.2f && b < 0.2f) {
      r = 0.2f; g = 0.2f; b = 0.2f;
    }
    *rOut = r;
    *gOut = g;
    *bOut = b;
    *aOut = a;
  }

  constexpr float kDefaultBedSizeMm = 220.0f;
  constexpr float kMinBedSizeMm = 1.0f;
  constexpr float kMaxBedSizeMm = 2000.0f;
  // vp-7 (GRIDSTEP): base grid spacings of the upstream adaptive ladder
  // (2DBed.cpp:27-36). kFineGridMm is the <600mm rung; kCoarseGridMm is the
  // >=1200mm rung (previously a dead constant, now live in the ladder).
  constexpr float kFineGridMm = 10.0f;
  constexpr float kCoarseGridMm = 50.0f;

  // vp-7 (GRIDSTEP): upstream Bed_2D::calculate_grid_step ladder
  // (2DBed.cpp:27-36) -- the spacing adapts to the bed's short edge so
  // large beds no longer draw a dense 10mm mesh.
  float adaptiveGridStepMm(float shortEdgeMm)
  {
    if (shortEdgeMm >= 6000.0f)
      return 100.0f;             // short edge >= 6000mm: main grid 5 x 100 = 500mm
    if (shortEdgeMm >= 1200.0f)
      return kCoarseGridMm;      // short edge >= 1200mm: main grid 5 x 50  = 250mm
    if (shortEdgeMm >= 600.0f)
      return 20.0f;              // short edge >= 600mm:  main grid 5 x 20  = 100mm
    return kFineGridMm;          // short edge <  600mm:  main grid 5 x 10  = 50mm
  }

  // Upstream SELECT_COLOR (PartPlate.cpp:86; the load_render_colors /
  // update_render_colors round-trip at PartPlate.cpp:145-152 preserves it).
  // The vp-5 screenshot-adjudicated #515154 variant is withdrawn: it broke
  // the upstream-truth gate (PrepareSceneDataTests selection-color pins).
  constexpr float kFillSelR = 0.2666f;
  constexpr float kFillSelG = 0.2784f;
  constexpr float kFillSelB = 0.2784f;
  constexpr float kFillSelA = 1.0f;
  constexpr float kFillUnselR = 0.384f;
  constexpr float kFillUnselG = 0.384f;
  constexpr float kFillUnselB = 0.412f;
  constexpr float kFillUnselA = 1.0f;
  constexpr float kLineSelR = 0.5294f;
  constexpr float kLineSelG = 0.5451f;
  constexpr float kLineSelB = 0.5333f;
  constexpr float kLineUnselR = 0.431f;
  constexpr float kLineUnselG = 0.431f;
  constexpr float kLineUnselB = 0.463f;
  // Upstream LINE_BOTTOM_COLOR (PartPlate.cpp:85): every plate grid drawn in
  // this color when the camera looks from below (render_grid(true)).
  constexpr float kLineBottomR = 0.8f;
  constexpr float kLineBottomG = 0.8f;
  constexpr float kLineBottomB = 0.8f;
  constexpr float kLineBottomA = 0.4f;
  // P15.8 (BOLDGRID): upstream calc_gridlines bolds every 5th grid line
  // (PartPlate.cpp:483/496 count % 5) and render_grid draws the bold set a
  // second time as a constant ~2px screen-space strip (glLineWidth(2) on
  // compatibility profile, dashed_thick_lines on core). The renderer's
  // bold_line pipeline owns that expansion; this half width only offsets the
  // bottom-view twin lines.
  constexpr int kBoldEveryNth = 5;
  constexpr float kBoldHalfWidthMm = 0.25f;
  // P15.5 (SINK): upstream GLVolume::SinkingContours (3DScene.cpp:108-161).
  constexpr float kSinkingHalfWidth = 0.25f;     // SinkingContours::HalfWidth (3DScene.cpp:108)
  constexpr float kSinkingZLift = 0.015f;        // anti z-fight lift (3DScene.cpp:150)
  constexpr float kSinkingThreshold = -0.001f;   // SINKING_Z_THRESHOLD (Model.hpp:1709)
  // P15.3 (OUTOFBED): BuildVolume::SceneEpsilon (BuildVolume.hpp:79,
  // libslic3r.h:52) used by the print volume inflation / state tests.
  constexpr float kSceneEpsilon = 1e-4f;
  // P15.7 (AXES): Bed3D::Axes constants (3DBed.cpp:183-186, :30).
  constexpr float kAxesGroundZ = -0.04f;         // GROUND_Z (3DBed.cpp:30)
  constexpr float kArrowStemRadius = 0.5f;       // Axes::DefaultStemRadius (3DBed.cpp:183)
  constexpr float kArrowTipRadius = 1.25f;       // 2.5 * DefaultStemRadius (3DBed.cpp:185)
  constexpr float kArrowTipLength = 5.0f;        // Axes::DefaultTipLength (3DBed.cpp:186)
  // AXIS_X/Y/Z_COLOR = ColorRGBA::X()/Y()/Z() (3DBed.cpp:188-190,
  // Color.hpp:143-145).
  constexpr float kAxisXR = 0.75f;
  constexpr float kAxisYG = 0.75f;
  constexpr float kAxisZB = 0.75f;
  // P15.6 (CIRCLEBED): boundary polygon segment count for circular plates
  // (upstream fills/clips the circle bed-shape polygon, PartPlate
  // calc_triangles/calc_gridlines).
  constexpr int kCircleSegments = 48;
  constexpr float kPi = 3.14159265358979f;
  // Upstream render_exclude_area palette (PartPlate.cpp:2019-2020):
  // selected vs unselected translucent exclude-region overlay.
  constexpr float kExclSelR = 0.90f;
  constexpr float kExclSelG = 0.86f;
  constexpr float kExclSelB = 0.82f;
  constexpr float kExclSelA = 0.70f;
  constexpr float kExclUnsel = 0.60f;
  constexpr float kExclUnselA = 0.30f;
  // Upstream height-limit palette (PartPlate.cpp:86-87).
  constexpr float kLimitBottomR = 0.4f;
  constexpr float kLimitBottomG = 0.4f;
  constexpr float kLimitBottomB = 1.0f;
  constexpr float kLimitTopR = 0.6f;
  constexpr float kLimitTopG = 0.6f;
  constexpr float kLimitTopB = 1.0f;
  constexpr float kLimitGroundZ = 0.02f;

  constexpr qsizetype kPackedBatchHeaderBytes = qsizetype(sizeof(qint32) * 2);
  constexpr qsizetype kPackedTrailerBytes = qsizetype(sizeof(float) * 6);
  constexpr qsizetype kPackedVertexBytes = qsizetype(sizeof(float) * 3);
  constexpr qint32 kMaxPackedObjects = 100000;
  constexpr qint32 kMaxPackedTrianglesPerBatch = 20000000;

  template <typename T>
  bool readValue(const QByteArray &bytes, qsizetype &offset, T &value)
  {
    if (offset < 0 || bytes.size() - offset < qsizetype(sizeof(T)))
      return false;
    std::memcpy(&value, bytes.constData() + offset, sizeof(T));
    offset += sizeof(T);
    return true;
  }

  // S3: exact translate-only detection for a batch world matrix. The check is
  // deliberately EXACT float equality: untransformed instances produce their
  // conjugated AXES-ROT matrix through integer-valued Eigen arithmetic (a
  // permutation conjugated by its exact inverse), so the linear part is
  // float-exactly the identity and the matrix is exactly T(shift) -- the
  // dominant scene shape (fresh imports, translate gizmo drags) composes as
  // three float adds per vertex, float-identical to the general 4x4 map
  // (0*x==0, 1*x==x exactly). Anything rotated/scaled/mirrored fails the
  // exact compare and takes the general path.
  bool isTranslateOnlyMatrix(const QMatrix4x4 &world)
  {
    const float *d = world.constData(); // column-major
    return d[0] == 1.0f && d[1] == 0.0f && d[2] == 0.0f && d[3] == 0.0f
        && d[4] == 0.0f && d[5] == 1.0f && d[6] == 0.0f && d[7] == 0.0f
        && d[8] == 0.0f && d[9] == 0.0f && d[10] == 1.0f && d[11] == 0.0f
        && d[15] == 1.0f;
  }
}

bool PrepareSceneData::Vertex::operator==(const Vertex &other) const
{
  return qFuzzyCompare(x, other.x)
      && qFuzzyCompare(y, other.y)
      && qFuzzyCompare(r, other.r)
      && qFuzzyCompare(g, other.g)
      && qFuzzyCompare(b, other.b)
      && qFuzzyCompare(a, other.a);
}

bool PrepareSceneData::BoldLine::operator==(const BoldLine &other) const
{
  return qFuzzyCompare(x0, other.x0)
      && qFuzzyCompare(y0, other.y0)
      && qFuzzyCompare(x1, other.x1)
      && qFuzzyCompare(y1, other.y1)
      && qFuzzyCompare(r, other.r)
      && qFuzzyCompare(g, other.g)
      && qFuzzyCompare(b, other.b)
      && qFuzzyCompare(a, other.a);
}

PrepareSceneData::PrepareSceneData()
{
  rebuildBedGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

PickingRaycaster *PrepareSceneData::pickingRaycaster()
{
  if (!m_pickingRaycaster) {
    m_pickingRaycaster = std::make_shared<PickingRaycaster>();
    m_pickingRaycaster->build(m_modelVertices, m_modelIndices, m_modelBatches);
  }
  return m_pickingRaycaster.get();
}

void PrepareSceneData::setBed(float widthMm,
                              float depthMm,
                              float originX,
                              float originY,
                              int shapeType,
                              float diameterMm)
{
  const float width = sanitizeExtent(widthMm, kDefaultBedSizeMm);
  const float depth = sanitizeExtent(depthMm, kDefaultBedSizeMm);
  const float diameter = sanitizeExtent(diameterMm, std::min(width, depth));

  // AXES-ROT 2026-10-10: the scene keeps treating Z as the bed-depth axis
  // ([origin', origin'+depth]), but the slic3r→scene mapping is now the
  // ROTATION (scene z = -slic3r y, det=+1) instead of the old mirror (+y).
  // Normalizing here means every downstream consumer of the stored rect
  // (grid/border/fill/axes/texture quad/print volume/bed model centering)
  // stays scene-correct with no per-site sign flips: slic3r minY (the
  // origin/front edge) lands at scene max Z (screen-near), matching the
  // upstream topfront view.
  const float normalizedOriginY = -(originY + depth);

  if (nearlyEqual(m_bedWidth, width)
      && nearlyEqual(m_bedDepth, depth)
      && nearlyEqual(m_bedOriginX, originX)
      && nearlyEqual(m_bedOriginY, normalizedOriginY)
      && m_bedShapeType == shapeType
      && nearlyEqual(m_bedDiameter, diameter)) {
    return;
  }

  m_bedWidth = width;
  m_bedDepth = depth;
  m_bedOriginX = originX;
  m_bedOriginY = normalizedOriginY;
  m_bedShapeType = shapeType;
  m_bedDiameter = diameter;
  rebuildBedGeometry();
  recomputeOutsideState();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setShowBed(bool showBed)
{
  if (m_showBed == showBed)
    return;

  m_showBed = showBed;
  markDirty(DirtyVisibility | DirtyGpu);
}

void PrepareSceneData::setBedExcludeAreas(const QVariantList &areas)
{
  if (m_bedExcludeAreas == areas)
    return;

  m_bedExcludeAreas = areas;
  rebuildBedGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setExtruderPrintableAreas(const QVariantList &areas)
{
  if (m_extruderPrintableAreas == areas)
    return;
  m_extruderPrintableAreas = areas;
  rebuildBedGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

// IDEX/IQEX parallel zone rects (multi-nozzle batch B): diff-guarded like the
// exclude areas — a mode switch rebuilds the bed buffers, a repeat call costs
// nothing (EditorViewModel refreshes on every config state change).
void PrepareSceneData::setImexParallelZones(const QVariantList &zones, const QString &vizTheme)
{
  if (m_imexParallelZones == zones && m_imexVizTheme == vizTheme)
    return;
  m_imexParallelZones = zones;
  m_imexVizTheme = vizTheme;
  rebuildBedGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

// v2.5.3 collision volumes (B2): diff-guarded like the parallel zones — a
// volumes/mode/extruder-offset edit rebuilds the bed buffers, a repeat call
// costs nothing (EditorViewModel::refreshCollisionVolumes re-resolves on
// every preset state change).
void PrepareSceneData::setCollisionVolumes(const QVariantList &volumes)
{
  if (m_collisionVolumes == volumes)
    return;
  m_collisionVolumes = volumes;
  rebuildBedGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setExtruderPrintableHeights(const QVector<float> &heights)
{
  bool same = heights.size() == m_extruderPrintableHeights.size();
  for (qsizetype i = 0; same && i < heights.size(); ++i)
    same = nearlyEqual(m_extruderPrintableHeights.at(i), heights.at(i));
  if (same)
    return;
  m_extruderPrintableHeights = heights;
  updatePrintVolume();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setHeightLimit(bool active, float heightToRod, float heightToLid)
{
  if (m_heightLimitActive == active
      && nearlyEqual(m_heightToRod, heightToRod)
      && nearlyEqual(m_heightToLid, heightToLid))
    return;

  m_heightLimitActive = active;
  m_heightToRod = heightToRod;
  m_heightToLid = heightToLid;
  rebuildHeightLimitGeometry();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setPrintableHeight(float height)
{
  // P15.3 (OUTOFBED): upstream print_volume z_data.y = printable_height
  // (GLCanvas3D.cpp:7183/7189). 0 or negative = unbounded (feature not yet
  // plumbed from the viewmodel).
  const float normalized = height > 0.0f && std::isfinite(height) ? height : 0.0f;
  if (nearlyEqual(m_printableHeight, normalized))
    return;
  m_printableHeight = normalized;
  updatePrintVolume();
  recomputeOutsideState();
  markDirty(DirtyBed | DirtyGpu);
}

void PrepareSceneData::setPlateContext(int currentPlateIndex,
                                       int plateCount,
                                       const QList<int> &activeObjectIndices)
{
  const int normalizedPlateCount = std::max(0, plateCount);
  const bool validPlate = currentPlateIndex >= 0 && currentPlateIndex < normalizedPlateCount;
  const int normalizedCurrentPlate = validPlate ? currentPlateIndex : -1;
  const QList<int> normalizedObjects = validPlate ? activeObjectIndices : QList<int>{};

  if (m_currentPlateIndex == normalizedCurrentPlate
      && m_plateCount == normalizedPlateCount
      && sameObjectIndices(m_activeObjectIndices, normalizedObjects)) {
    return;
  }

  m_currentPlateIndex = normalizedCurrentPlate;
  // MP-FIX (dev plan 多盘 2026-10-20): the plate count changes the
  // union-of-plates the outside check classifies against (a model uploaded
  // while the context still said 1 plate keeps its stale outside verdict
  // forever -- red background with the model parked inside plate 2). Bed
  // geometry already rebuilds here; the outside state must follow.
  const bool plateCountChanged = m_plateCount != normalizedPlateCount;
  m_plateCount = normalizedPlateCount;
  m_activeObjectIndices = normalizedObjects;
  // v5.16: the plate grid layout/selection colors follow the plate context,
  // so the bed geometry rebuilds with it (upstream repositions PartPlates on
  // every plate-count change).
  rebuildBedGeometry();
  if (plateCountChanged)
    recomputeOutsideState();
  markDirty(DirtyPlate | DirtyBed | DirtyGpu);
  if (plateCountChanged) {
    // The bed texture quads (6 verts per plate) and the baked bed model are
    // both plate-count dependent: without these channels new plates get no
    // fill/grid texture, and uploadBedModelMesh bakes only the old count.
    markDirty(DirtyBedTexture | DirtyBedModel);
  }
}

void PrepareSceneData::setMeshGeneration(qint64 generation)
{
  if (m_meshGeneration == generation)
    return;

  m_meshGeneration = generation;
  markDirty(DirtyMesh | DirtyGpu);
}

template <bool ComposeTranslate, bool ComposeFull>
void PrepareSceneData::expandBatchWalk(const char *batchBase,
                                       qsizetype vertexCount,
                                       float tx, float ty, float tz,
                                       const QMatrix4x4 &batchWorld,
                                       bool active,
                                       float r, float g, float b, float a,
                                       PrepareSceneData *self,
                                       ModelBatch *batch,
                                       bool *batchHasBounds,
                                       bool *valid)
{
  const char *vertexCursor = batchBase;
  for (qsizetype vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::memcpy(&x, vertexCursor, sizeof(float));
    std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
    std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
    vertexCursor += kPackedVertexBytes;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
      *valid = false;
      return;
    }

    if (!active)
      continue;

    if constexpr (ComposeTranslate) {
      x += tx;
      y += ty;
      z += tz;
    } else if constexpr (ComposeFull) {
      const QVector3D worldPoint = batchWorld.map(QVector3D(x, y, z));
      x = worldPoint.x();
      y = worldPoint.y();
      z = worldPoint.z();
    }

    const ModelVertex vertex{x, y, z, r, g, b, a};
    self->m_modelVertices.append(vertex);
    if (!*batchHasBounds) {
      batch->bounds = ModelBounds{x, y, z, x, y, z};
      *batchHasBounds = true;
    } else {
      batch->bounds.minX = std::min(batch->bounds.minX, x);
      batch->bounds.minY = std::min(batch->bounds.minY, y);
      batch->bounds.minZ = std::min(batch->bounds.minZ, z);
      batch->bounds.maxX = std::max(batch->bounds.maxX, x);
      batch->bounds.maxY = std::max(batch->bounds.maxY, y);
      batch->bounds.maxZ = std::max(batch->bounds.maxZ, z);
    }
    self->updateModelBounds(vertex);
  }
}

void PrepareSceneData::setModelMeshData(const QByteArray &meshData,
                                        const QList<int> &batchSourceObjectIndices,
                                        const QList<int> &batchVolumeIndices,
                                        const QList<int> &batchInstanceIndices,
                                        const QList<int> &activeSourceObjectIndices,
                                        const QList<int> &batchVolumeTypes,
                                        const QList<int> &batchExtruderIds,
                                        const QList<int> &batchPrintableFlags,
                                        const QList<QVector4D> &extruderColors,
                                        const QList<QMatrix4x4> &batchWorldTransforms,
                                        bool expandIndexedToSoup,
                                        bool composeWorld)
{
  // O1 (TINT): the ghost tint channel resolves extruder ids against the
  // palette the parse itself colors batches with, so stash it for the
  // rebuild pass (parse receives it as a parameter only).
  m_extruderColorsForTints = extruderColors;
  // Blob v2 magic ('MDS2'): decomposed volume-local geometry. A v1 blob's
  // first int32 is the batch count (>= 0), so a leading 0x3244534D can only
  // be the S3 magic (that count would exceed kMaxPackedObjects anyway).
  constexpr qint32 kMeshBlobMagicV3 = 0x3353444D; // 'MDS3' — FIX-5M indexed
  constexpr qint32 kMeshBlobMagicV2 = 0x3244534D;

  clearModelGeometry();

  qint32 objectCount = 0;
  qsizetype offset = 0;
  qint32 leading = 0;
  bool valid = readValue(meshData, offset, leading)
      && leading >= 0;
  bool indexedV3 = (leading == kMeshBlobMagicV3);
  bool decomposed = (leading == kMeshBlobMagicV2);
  objectCount = leading;
  if (indexedV3) {
    // FIX-5M: indexed payload. batchCount follows the magic; the whole
    // channel-validation + parse contract lives in parseIndexedMeshV3 (same
    // fail-loud semantics: a malformed stream returns false and the caller
    // has already cleared the scene). The tail below treats v3 exactly like
    // v2 (transform-channel semantics).
    valid = readValue(meshData, offset, objectCount)
        && objectCount >= 0;
    if (valid)
      valid = parseIndexedMeshV3(meshData, offset, objectCount, composeWorld,
                                 batchSourceObjectIndices,
                                 batchVolumeIndices,
                                 batchInstanceIndices,
                                 activeSourceObjectIndices,
                                 batchVolumeTypes,
                                 batchExtruderIds,
                                 batchPrintableFlags,
                                 extruderColors,
                                 batchWorldTransforms);
    decomposed = true;
  } else {
    if (decomposed)
      valid = readValue(meshData, offset, objectCount)
          && objectCount >= 0;
    // P15.1 (COLOR): the render-channel arrays are optional (the picking scene
    // passes none); when present they must cover every batch.
    valid = valid
        && objectCount <= kMaxPackedObjects
        && batchSourceObjectIndices.size() == objectCount
        && batchVolumeIndices.size() == objectCount
        && batchInstanceIndices.size() == objectCount
        // Review P2-5: each optional channel must be empty or cover every
        // batch -- a partially supplied array would send .at(objectIndex) out
        // of bounds below (QList::at is unchecked in release).
        && (batchVolumeTypes.isEmpty()
            || batchVolumeTypes.size() == objectCount)
        && (batchExtruderIds.isEmpty()
            || batchExtruderIds.size() == objectCount)
        && (batchPrintableFlags.isEmpty()
            || batchPrintableFlags.size() == objectCount)
        // S3: a decomposed blob without a covering transform list would parse
        // into an identity-composed scene at the wrong place -- fail loud
        // instead (clearModelGeometry above already dropped the old scene).
        && (!decomposed || batchWorldTransforms.size() == objectCount);
  }

  if (valid && !indexedV3) {
    // PERF (scene_expand): exact-capacity pre-pass. Walk only the per-batch
    // headers to total the vertices the loop below can actually append
    // (well-indexed batches of active source objects), so multi-million-vertex
    // scenes grow the vertex list once instead of through repeated QList
    // regrowth copies. Pure hint: a malformed header still fails identically
    // in the main loop (the failed expansion clears the geometry either way),
    // and batches dropped mid-loop only ever shrink the appended count.
    qsizetype headerCursor = offset;
    qsizetype reservableVertices = 0;
    bool headersReadable = true;
    for (qint32 headerIndex = 0; headerIndex < objectCount; ++headerIndex) {
      qint32 headerObjectId = 0;
      qint32 headerTriangles = 0;
      if (!readValue(meshData, headerCursor, headerObjectId)
          || !readValue(meshData, headerCursor, headerTriangles)
          || headerTriangles < 0
          || headerTriangles > kMaxPackedTrianglesPerBatch) {
        headersReadable = false;
        break;
      }
      const int headerSource = batchSourceObjectIndices.at(headerIndex);
      if (headerSource < 0 || batchVolumeIndices.at(headerIndex) < 0
          || batchInstanceIndices.at(headerIndex) < 0
          || !activeSourceContains(activeSourceObjectIndices, headerSource))
        continue;
      reservableVertices += qsizetype(headerTriangles) * 3;
    }
    if (headersReadable)
      m_modelVertices.reserve(reservableVertices);
  }

  for (qint32 objectIndex = 0; valid && !indexedV3 && objectIndex < objectCount; ++objectIndex) {
    qint32 renderObjectId = 0;
    qint32 triangleCount = 0;
    valid = readValue(meshData, offset, renderObjectId)
        && readValue(meshData, offset, triangleCount)
        && triangleCount >= 0
        && triangleCount <= kMaxPackedTrianglesPerBatch;
    if (!valid)
      break;

    const qsizetype vertexCount = qsizetype(triangleCount) * 3;
    const qsizetype payloadBytes = vertexCount * kPackedVertexBytes;
    if (payloadBytes < 0 || meshData.size() - offset < payloadBytes) {
      valid = false;
      break;
    }

    const int sourceObjectIndex = batchSourceObjectIndices.at(objectIndex);
    const int volumeIndex = batchVolumeIndices.at(objectIndex);
    const int instanceIndex = batchInstanceIndices.at(objectIndex);
    if (sourceObjectIndex < 0 || volumeIndex < 0 || instanceIndex < 0) {
      valid = false;
      break;
    }
    const bool active = activeSourceContains(activeSourceObjectIndices, sourceObjectIndex);
    ModelBatch batch;
    batch.renderObjectId = renderObjectId;
    batch.sourceObjectIndex = sourceObjectIndex;
    batch.volumeIndex = volumeIndex;
    batch.instanceIndex = instanceIndex;
    batch.firstVertex = m_modelVertices.size();
    batch.vertexCount = int(vertexCount);
    bool batchHasBounds = false;
    // P15.1/15.2 (COLOR): upstream model coloring — color_from_model_volume
    // (3DScene.cpp:306-334) for the special volume types, then
    // update_colors_by_extruder (:1184-1235, filament_colour[extruder-1]
    // with the index clamped to 0) for model parts; NEUTRAL_COLOR fallback
    // when no filament colors are available. Shared helper above (single
    // truth for the v2.5.3 Precise Seam subtypes too).
    float r = 0.8f;
    float g = 0.8f;
    float b = 0.8f;
    float a = 1.0f;
    if (!batchVolumeTypes.isEmpty()) {
      const int volumeType = batchVolumeTypes.at(objectIndex);
      // Review P2-5: each channel is independently optional -- only index
      // into an array that actually covers this batch.
      const int extruderId = batchExtruderIds.size() == objectCount
                                 ? batchExtruderIds.at(objectIndex) : 0;
      const bool printable = batchPrintableFlags.size() == objectCount
                                 ? batchPrintableFlags.at(objectIndex) != 0 : true;
      applyUpstreamVolumeTint(volumeType, extruderId, printable, extruderColors,
                              &r, &g, &b, &a);
    }
    batch.translucent = a < 0.999f;
    // P15.3 (OUTOFBED): ProjectVolumeType for the outside-state gate.
    batch.volumeType = batchVolumeTypes.isEmpty() ? 0
                                                  : batchVolumeTypes.at(objectIndex);
    // PREVIEW-GHOST-SHELL: per-volume extruder identity for the ghost pass.
    batch.extruderId =
        batchExtruderIds.size() == objectCount ? batchExtruderIds.at(objectIndex) : 0;

    // PERF (scene_expand): the per-batch payload bounds are already proven
    // above, so the hot loop reads the 3 floats through a raw cursor instead
    // of three bounds-checked readValue calls per vertex. The cursor tracks
    // the same byte positions readValue would leave behind, including the
    // mid-batch break on a non-finite vertex (offset is synced right after
    // the loop; the failed expansion clears the geometry either way).
    const char *const meshDataBase = meshData.constData();
    const char *const batchBase = meshDataBase + offset;
    // S3: decomposed payloads compose through the batch's world transform as
    // they append, so the resident scene keeps its world-space contract
    // (bounds, contours, picking, outside state all read world coordinates
    // unchanged). A mirrored instance (det<0) flips triangle winding at
    // compose time -- the production-side swap only covered the volume's own
    // left-handed transform.
    const QMatrix4x4 batchWorld = decomposed
        ? batchWorldTransforms.at(objectIndex) : QMatrix4x4();
    const bool swapWinding = decomposed && batchWorld.determinant() < 0.0f;
    const bool translateOnly = decomposed && isTranslateOnlyMatrix(batchWorld);
    const float tx = batchWorld.constData()[12];
    const float ty = batchWorld.constData()[13];
    const float tz = batchWorld.constData()[14];
    // PERF (scene_expand): dispatch the compose mode once per batch so the
    // hot walk carries no per-vertex compose branching. The mirrored-instance
    // (permuted) walk keeps the modular winding index math -- rare by
    // contract, and its vertex ORDER (not the per-vertex cost) is its job.
    if (swapWinding) {
      for (qsizetype vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
        // S3 winding: triangles append in source order (0,1,2); a left-handed
        // world matrix appends (0,2,1) instead.
        const int triLocal = int(vertexIndex % 3);
        const int srcLocal = (triLocal == 0) ? 0 : 3 - triLocal;
        const char *vertexCursor = batchBase
            + qsizetype(vertexIndex - triLocal + srcLocal) * kPackedVertexBytes;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        std::memcpy(&x, vertexCursor, sizeof(float));
        std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
        std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
          valid = false;
          break;
        }

        if (!active)
          continue;

        if (translateOnly) {
          x += tx;
          y += ty;
          z += tz;
        } else {
          const QVector3D worldPoint = batchWorld.map(QVector3D(x, y, z));
          x = worldPoint.x();
          y = worldPoint.y();
          z = worldPoint.z();
        }

        const ModelVertex vertex{x, y, z, r, g, b, a};
        m_modelVertices.append(vertex);
        if (!batchHasBounds) {
          batch.bounds = ModelBounds{x, y, z, x, y, z};
          batchHasBounds = true;
        } else {
          batch.bounds.minX = std::min(batch.bounds.minX, x);
          batch.bounds.minY = std::min(batch.bounds.minY, y);
          batch.bounds.minZ = std::min(batch.bounds.minZ, z);
          batch.bounds.maxX = std::max(batch.bounds.maxX, x);
          batch.bounds.maxY = std::max(batch.bounds.maxY, y);
          batch.bounds.maxZ = std::max(batch.bounds.maxZ, z);
        }
        updateModelBounds(vertex);
      }
    } else if (translateOnly) {
      expandBatchWalk<true, false>(batchBase, vertexCount, tx, ty, tz,
                                   batchWorld, active, r, g, b, a,
                                   this, &batch, &batchHasBounds, &valid);
    } else if (decomposed) {
      expandBatchWalk<false, true>(batchBase, vertexCount, tx, ty, tz,
                                   batchWorld, active, r, g, b, a,
                                   this, &batch, &batchHasBounds, &valid);
    } else {
      expandBatchWalk<false, false>(batchBase, vertexCount, tx, ty, tz,
                                    batchWorld, active, r, g, b, a,
                                    this, &batch, &batchHasBounds, &valid);
    }
    if (valid)
      offset = qsizetype(batchBase - meshDataBase) + vertexCount * kPackedVertexBytes;

    if (valid && active) {
      batch.vertexCount = m_modelVertices.size() - batch.firstVertex;
      if (batch.vertexCount > 0) {
        // O2: the legacy v1/v2 walk bakes world transforms into the
        // vertices (no wire-stable bytes) -- always a fresh revision.
        m_batchVertexRevisions.append(++m_batchDataRevisionCounter);
        ++m_batchDataGeneration;
        m_modelBatches.append(batch);
      }
    }
  }

  if (valid) {
    if (meshData.size() - offset < kPackedTrailerBytes)
      valid = false;
    else
      offset += kPackedTrailerBytes;
  }

  // P15.3 (OUTOFBED)/P15.5 (SINK): derived per-batch state. Only computed
  // from a fully valid payload so a malformed stream cannot leave stale
  // outside flags behind.
  if (valid) {
    // S3: the resident format + the transform channel the world-space
    // vertices were composed with (index-aligned with m_modelBatches).
    m_meshDecomposedFormat = decomposed;
    m_batchWorldTransforms = decomposed ? batchWorldTransforms
                                        : QList<QMatrix4x4>();
    // FIX5M-B3: volume-local mode -- vertices stay in the volume frame and
    // the per-batch channel matrices go to the GPU as a uniform array
    // (upstream "matrix is the transform" GLVolume semantics). The pick
    // scene and software viewport keep composeWorld=true (world-baked CPU
    // copies for raycasting and software rasterization).
    m_meshVolumeLocal = decomposed && indexedV3 && !composeWorld;
    // FIX-5M GPU transport bridge: the render-side scene opts into the
    // corner-soup expansion so every soup consumer downstream stays
    // unchanged; the derived world-space state below then runs on soup as
    // it always has. The picking scene skips this and stays indexed.
    if (expandIndexedToSoup && !m_modelIndices.isEmpty())
      expandIndexedToSoupImpl();
    // O1 (TINT): per-batch pick/ghost tint channels follow the batches
    // (after the soup expansion, so the channels address the remapped
    // batches the renderer will draw).
    rebuildBatchTintColors();
    // P15.5 (SINK): contour bands for sinking batches (bbox dips under the
    // bed plane without being fully below it — upstream is_sinking,
    // 3DScene.cpp:614-620 with SINKING_Z_THRESHOLD = -0.001,
    // Model.hpp:1709).
    rebuildSinkingContours();
    updatePrintVolume();
    recomputeOutsideState();
  } else {
    m_sinkingContourVertices.clear();
    m_sinkingContourRanges.clear();
    m_anyVolumeOutside = false;
    m_batchPickColors.clear();
    m_batchGhostColors.clear();
  }

  if (!valid) {
    clearModelGeometry();
  }

  m_meshGeneration = meshData.size();
  // Functional source-truth mapping: upstream renders every plate's volumes
  // side by side on the 3D canvas (PartPlateList::render walks all plates;
  // the preview canvas is the only_current exception, GLCanvas3D.cpp:2090).
  // Which subset reaches the GPU is the caller's decision -- the prepare
  // renderer passes every source, the pick/preview scenes stay scoped to
  // the active plate. QRhi keeps transport-specific buffers separate from
  // this source-object-aware scene contract.
  markDirty(DirtyMesh | DirtyGpu);
}

const QList<quint32> &PrepareSceneData::modelIndices() const
{
  return m_modelIndices;
}

// FIX-5M: indexed blob v3 parse. Per batch
//   [int32 renderObjectId][int32 vertexCount][int32 indexCount]
//   [float xyz * vertexCount][uint32 * indexCount]
// Vertices compose through the batch world transform once per SOURCE vertex
// (not per soup corner) and indices rebase to the batch's global vertex base.
// A mirrored (det<0) batch world flips triangle winding at compose time by
// swapping each emitted triple — the same compose-time contract the v2 soup
// walk implements with its permuted vertex order.
bool PrepareSceneData::parseIndexedMeshV3(const QByteArray &meshData,
                                          qsizetype offset,
                                          qint32 batchCount,
                                          bool composeWorld,
                                          const QList<int> &batchSourceObjectIndices,
                                          const QList<int> &batchVolumeIndices,
                                          const QList<int> &batchInstanceIndices,
                                          const QList<int> &activeSourceObjectIndices,
                                          const QList<int> &batchVolumeTypes,
                                          const QList<int> &batchExtruderIds,
                                          const QList<int> &batchPrintableFlags,
                                          const QList<QVector4D> &extruderColors,
                                          const QList<QMatrix4x4> &batchWorldTransforms)
{
  // Channel contract mirrors the v2 path: required channels exact, optional
  // (P15.1 COLOR) channels empty or exact (Review P2-5 — QList::at is
  // unchecked in release, a short channel would read out of bounds).
  if (batchCount < 0 || batchCount > kMaxPackedObjects
      || batchSourceObjectIndices.size() != batchCount
      || batchVolumeIndices.size() != batchCount
      || batchInstanceIndices.size() != batchCount
      || batchWorldTransforms.size() != batchCount
      || (!batchVolumeTypes.isEmpty() && batchVolumeTypes.size() != batchCount)
      || (!batchExtruderIds.isEmpty() && batchExtruderIds.size() != batchCount)
      || (!batchPrintableFlags.isEmpty() && batchPrintableFlags.size() != batchCount))
    return false;

  // Exact-capacity pre-pass over the batch headers so the vertex/index lists
  // grow once (same PERF scene_expand posture as the v2 walk).
  qsizetype headerCursor = offset;
  qsizetype reservableVertices = 0;
  qsizetype reservableIndices = 0;
  bool headersReadable = true;
  for (qint32 headerIndex = 0; headerIndex < batchCount; ++headerIndex) {
    qint32 headerObjectId = 0;
    qint32 headerVertices = 0;
    qint32 headerIndices = 0;
    if (!readValue(meshData, headerCursor, headerObjectId)
        || !readValue(meshData, headerCursor, headerVertices)
        || !readValue(meshData, headerCursor, headerIndices)
        || headerVertices < 0
        || headerVertices > kMaxPackedTrianglesPerBatch
        || headerIndices < 0
        || headerIndices > kMaxPackedTrianglesPerBatch * 3
        || (headerIndices % 3) != 0) {
      headersReadable = false;
      break;
    }
    const int headerSource = batchSourceObjectIndices.at(headerIndex);
    if (headerSource < 0 || batchVolumeIndices.at(headerIndex) < 0
        || batchInstanceIndices.at(headerIndex) < 0
        || !activeSourceContains(activeSourceObjectIndices, headerSource))
      continue;
    reservableVertices += qsizetype(headerVertices);
    reservableIndices += qsizetype(headerIndices);
  }
  if (headersReadable) {
    m_modelVertices.reserve(reservableVertices);
    m_modelIndices.reserve(reservableIndices);
  }

  const char *const meshDataBase = meshData.constData();
  for (qint32 objectIndex = 0; objectIndex < batchCount; ++objectIndex) {
    qint32 renderObjectId = 0;
    qint32 vertexCount = 0;
    qint32 indexCount = 0;
    if (!readValue(meshData, offset, renderObjectId)
        || !readValue(meshData, offset, vertexCount)
        || !readValue(meshData, offset, indexCount)
        || vertexCount < 0
        || vertexCount > kMaxPackedTrianglesPerBatch
        || indexCount < 0
        || indexCount > kMaxPackedTrianglesPerBatch * 3
        || (indexCount % 3) != 0)
      return false;

    const qsizetype vertexBytes = qsizetype(vertexCount) * kPackedVertexBytes;
    const qsizetype indexBytes = qsizetype(indexCount) * qsizetype(sizeof(quint32));
    if (meshData.size() - offset < vertexBytes + indexBytes)
      return false;

    const int sourceObjectIndex = batchSourceObjectIndices.at(objectIndex);
    const int volumeIndex = batchVolumeIndices.at(objectIndex);
    const int instanceIndex = batchInstanceIndices.at(objectIndex);
    if (sourceObjectIndex < 0 || volumeIndex < 0 || instanceIndex < 0)
      return false;
    const bool active = activeSourceContains(activeSourceObjectIndices, sourceObjectIndex);

    // P15.1 (COLOR): identical per-batch color resolution to the v2 walk.
    float r = 0.8f;
    float g = 0.8f;
    float b = 0.8f;
    float a = 1.0f;
    if (!batchVolumeTypes.isEmpty()) {
      const int volumeType = batchVolumeTypes.at(objectIndex);
      const int extruderId = batchExtruderIds.size() == batchCount
                                 ? batchExtruderIds.at(objectIndex) : 0;
      const bool printable = batchPrintableFlags.size() == batchCount
                                 ? batchPrintableFlags.at(objectIndex) != 0 : true;
      // Shared upstream tint (v2.5.3 Precise Seam colors included).
      applyUpstreamVolumeTint(volumeType, extruderId, printable, extruderColors,
                              &r, &g, &b, &a);
    }

    ModelBatch batch;
    batch.renderObjectId = renderObjectId;
    batch.sourceObjectIndex = sourceObjectIndex;
    batch.volumeIndex = volumeIndex;
    batch.instanceIndex = instanceIndex;
    batch.translucent = a < 0.999f;
    batch.volumeType = batchVolumeTypes.isEmpty() ? 0
                                                  : batchVolumeTypes.at(objectIndex);
    batch.extruderId =
        batchExtruderIds.size() == batchCount ? batchExtruderIds.at(objectIndex) : 0;

    // Compose mode dispatch — same three modes as the v2 walk, but per SOURCE
    // vertex instead of per soup corner (a 6x walk reduction on a sphere).
    const QMatrix4x4 batchWorld = batchWorldTransforms.at(objectIndex);
    const bool swapWinding = batchWorld.determinant() < 0.0f;
    const bool translateOnly = isTranslateOnlyMatrix(batchWorld);
    const float tx = batchWorld.constData()[12];
    const float ty = batchWorld.constData()[13];
    const float tz = batchWorld.constData()[14];

    batch.firstVertex = m_modelVertices.size();
    const char *vertexCursor = meshDataBase + offset;
    bool boundsStarted = false;
    if (!active) {
      for (qint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex) {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        std::memcpy(&x, vertexCursor, sizeof(float));
        std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
        std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
        vertexCursor += kPackedVertexBytes;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
          return false;
      }
      batch.vertexCount = 0;
    } else if (vertexCount > 0) {
      const qsizetype baseVertex = m_modelVertices.size();
      m_modelVertices.resize(baseVertex + vertexCount);
      ModelVertex *const dst = m_modelVertices.data() + baseVertex;
      float bMinX = std::numeric_limits<float>::max();
      float bMinY = std::numeric_limits<float>::max();
      float bMinZ = std::numeric_limits<float>::max();
      float bMaxX = -std::numeric_limits<float>::max();
      float bMaxY = -std::numeric_limits<float>::max();
      float bMaxZ = -std::numeric_limits<float>::max();

      if (!composeWorld) {
        for (qint32 v = 0; v < vertexCount; ++v) {
          float x = 0.0f, y = 0.0f, z = 0.0f;
          std::memcpy(&x, vertexCursor, sizeof(float));
          std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
          std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
          vertexCursor += kPackedVertexBytes;
          if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
          dst[v] = ModelVertex{x, y, z, r, g, b, a};
          bMinX = std::min(bMinX, x);
          bMinY = std::min(bMinY, y);
          bMinZ = std::min(bMinZ, z);
          bMaxX = std::max(bMaxX, x);
          bMaxY = std::max(bMaxY, y);
          bMaxZ = std::max(bMaxZ, z);
        }
      } else if (translateOnly) {
        for (qint32 v = 0; v < vertexCount; ++v) {
          float x = 0.0f, y = 0.0f, z = 0.0f;
          std::memcpy(&x, vertexCursor, sizeof(float));
          std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
          std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
          vertexCursor += kPackedVertexBytes;
          if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
          x += tx;
          y += ty;
          z += tz;
          dst[v] = ModelVertex{x, y, z, r, g, b, a};
          bMinX = std::min(bMinX, x);
          bMinY = std::min(bMinY, y);
          bMinZ = std::min(bMinZ, z);
          bMaxX = std::max(bMaxX, x);
          bMaxY = std::max(bMaxY, y);
          bMaxZ = std::max(bMaxZ, z);
        }
      } else {
        const float *const m = batchWorld.constData();
        const bool affine = (m[3] == 0.0f && m[7] == 0.0f && m[11] == 0.0f && m[15] == 1.0f);
        if (affine) {
          for (qint32 v = 0; v < vertexCount; ++v) {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            std::memcpy(&x, vertexCursor, sizeof(float));
            std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
            std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
            vertexCursor += kPackedVertexBytes;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
              return false;
            const float wx = m[0] * x + m[4] * y + m[8] * z + m[12];
            const float wy = m[1] * x + m[5] * y + m[9] * z + m[13];
            const float wz = m[2] * x + m[6] * y + m[10] * z + m[14];
            dst[v] = ModelVertex{wx, wy, wz, r, g, b, a};
            bMinX = std::min(bMinX, wx);
            bMinY = std::min(bMinY, wy);
            bMinZ = std::min(bMinZ, wz);
            bMaxX = std::max(bMaxX, wx);
            bMaxY = std::max(bMaxY, wy);
            bMaxZ = std::max(bMaxZ, wz);
          }
        } else {
          for (qint32 v = 0; v < vertexCount; ++v) {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            std::memcpy(&x, vertexCursor, sizeof(float));
            std::memcpy(&y, vertexCursor + sizeof(float), sizeof(float));
            std::memcpy(&z, vertexCursor + 2 * sizeof(float), sizeof(float));
            vertexCursor += kPackedVertexBytes;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
              return false;
            const QVector3D wp = batchWorld.map(QVector3D(x, y, z));
            dst[v] = ModelVertex{wp.x(), wp.y(), wp.z(), r, g, b, a};
            bMinX = std::min(bMinX, wp.x());
            bMinY = std::min(bMinY, wp.y());
            bMinZ = std::min(bMinZ, wp.z());
            bMaxX = std::max(bMaxX, wp.x());
            bMaxY = std::max(bMaxY, wp.y());
            bMaxZ = std::max(bMaxZ, wp.z());
          }
        }
      }

      batch.bounds = ModelBounds{bMinX, bMinY, bMinZ, bMaxX, bMaxY, bMaxZ};
      boundsStarted = true;
      batch.vertexCount = vertexCount;
    } else {
      batch.vertexCount = 0;
    }
    batch.blobIndex = objectIndex;

    // FIX5M-B3: world bounds for the volume-local mode -- the 8 corners of
    // the LOCAL box through the batch matrix (conservative transformed
    // bounding box, the same semantics upstream uses). World-composed
    // modes already accumulated world bounds in the walk above.
    if (!composeWorld && boundsStarted) {
      const ModelBounds local = batch.bounds;
      batch.localBounds = local;
      batch.hasLocalBounds = true;
      bool worldStarted = false;
      for (int corner = 0; corner < 8; ++corner) {
        const QVector3D worldPoint = batchWorld.map(QVector3D(
            (corner & 1) ? local.maxX : local.minX,
            (corner & 2) ? local.maxY : local.minY,
            (corner & 4) ? local.maxZ : local.minZ));
        if (!worldStarted) {
          batch.bounds = ModelBounds{worldPoint.x(), worldPoint.y(), worldPoint.z(),
                                     worldPoint.x(), worldPoint.y(), worldPoint.z()};
          worldStarted = true;
        } else {
          batch.bounds.minX = std::min(batch.bounds.minX, worldPoint.x());
          batch.bounds.minY = std::min(batch.bounds.minY, worldPoint.y());
          batch.bounds.minZ = std::min(batch.bounds.minZ, worldPoint.z());
          batch.bounds.maxX = std::max(batch.bounds.maxX, worldPoint.x());
          batch.bounds.maxY = std::max(batch.bounds.maxY, worldPoint.y());
          batch.bounds.maxZ = std::max(batch.bounds.maxZ, worldPoint.z());
        }
      }
    }

    if (boundsStarted) {
      if (!m_hasModelBounds) {
        m_modelBounds = batch.bounds;
        m_hasModelBounds = true;
      } else {
        m_modelBounds.minX = std::min(m_modelBounds.minX, batch.bounds.minX);
        m_modelBounds.minY = std::min(m_modelBounds.minY, batch.bounds.minY);
        m_modelBounds.minZ = std::min(m_modelBounds.minZ, batch.bounds.minZ);
        m_modelBounds.maxX = std::max(m_modelBounds.maxX, batch.bounds.maxX);
        m_modelBounds.maxY = std::max(m_modelBounds.maxY, batch.bounds.maxY);
        m_modelBounds.maxZ = std::max(m_modelBounds.maxZ, batch.bounds.maxZ);
      }
    }

    offset += vertexBytes;

    // Indices: rebase to the batch's global vertex base; a mirrored batch
    // world flips each triple. Index validity against the batch's vertex
    // range is checked per corner (fail-loud — the encoder filters invalid
    // faces, so any out-of-range corner means a corrupt stream).
    if (active && indexCount > 0) {
      batch.firstIndex = m_modelIndices.size();
      const quint32 base = quint32(batch.firstVertex);
      const char *const indexSrc = meshDataBase + offset;

      const qsizetype baseIndex = m_modelIndices.size();
      m_modelIndices.resize(baseIndex + indexCount);
      quint32 *const dstIdx = m_modelIndices.data() + baseIndex;
      std::memcpy(dstIdx, indexSrc, size_t(indexBytes));

      if (swapWinding) {
        for (qint32 t = 0; t < indexCount; t += 3) {
          const quint32 i0 = dstIdx[t];
          const quint32 i1 = dstIdx[t + 1];
          const quint32 i2 = dstIdx[t + 2];
          if (i0 >= quint32(vertexCount) || i1 >= quint32(vertexCount)
              || i2 >= quint32(vertexCount))
            return false;
          dstIdx[t]     = base + i0;
          dstIdx[t + 1] = base + i2;
          dstIdx[t + 2] = base + i1;
        }
      } else {
        for (qint32 t = 0; t < indexCount; ++t) {
          const quint32 i = dstIdx[t];
          if (i >= quint32(vertexCount))
            return false;
          dstIdx[t] = base + i;
        }
      }
      batch.indexCount = indexCount;
    }
    offset += indexBytes;

    if (active && (batch.vertexCount > 0 || batch.indexCount > 0)) {
      // O2 (REGION UPLOAD): geometry revision keyed by (sourceObject,
      // volume) identity. The hash covers the batch's raw wire bytes
      // (volume-local geometry) plus the resolved batch color -- a recolor
      // rewrites the baked vertex colors, so it must bump the revision
      // even though the geometry bytes are identical. An unchanged
      // identity+hash inherits the previous revision so the renderer can
      // skip that batch's byte range on re-upload.
      const quint64 identity = (quint64(quint32(sourceObjectIndex)) << 32)
          | quint32(volumeIndex);
      quint64 geom = fnv1aHash(meshDataBase + offset - vertexBytes - indexBytes,
                               vertexBytes + indexBytes);
      const float colorBytes[4] = {r, g, b, a};
      geom = fnv1aHash(reinterpret_cast<const char *>(colorBytes),
                       qsizetype(sizeof(colorBytes)), geom);
      quint64 revision;
      const auto it = m_batchGeometryHashes.constFind(identity);
      if (it != m_batchGeometryHashes.constEnd() && it.value().first == geom) {
        revision = it.value().second; // inherit
      } else {
        revision = ++m_batchDataRevisionCounter;
        ++m_batchDataGeneration;
        m_batchGeometryHashes.insert(identity, {geom, revision});
      }
      m_batchVertexRevisions.append(revision);
      m_modelBatches.append(batch);
    }
  }
  return true;
}

void PrepareSceneData::setSceneSnapshot(
    const std::shared_ptr<const OWzx::SceneSnapshot> &snapshot,
    const QList<int> &activeSourceObjectIndices,
    bool filterByActiveSources,
    const QList<QVector4D> &extruderColors,
    bool expandIndexedToSoup,
    bool composeWorld,
    bool metadataOnly)
{
  clearModelGeometry();
  m_extruderColorsForTints = extruderColors;

  if (!snapshot || snapshot->batches.isEmpty()) {
    m_meshGeneration = 0;
    m_meshVolumeLocal = false;
    markDirty(DirtyMesh | DirtyGpu);
    return;
  }

  m_instancePlates = snapshot->instancePlates;
  if (metadataOnly)
    m_metadataOnlySnapshot = snapshot;

  const int batchCount = int(snapshot->batches.size());
  if (!metadataOnly) {
    qsizetype reservableVertices = 0;
    qsizetype reservableIndices = 0;
    for (const OWzx::SceneBatchSnapshot &snapBatch : snapshot->batches) {
      if (!snapBatch.chunk || snapBatch.chunk->isEmpty())
        continue;
      if (filterByActiveSources
          && !activeSourceContains(activeSourceObjectIndices, snapBatch.sourceObjectIndex))
        continue;
      reservableVertices += qsizetype(snapBatch.chunk->vertexCount());
      reservableIndices += qsizetype(snapBatch.chunk->indexCount());
    }
    m_modelVertices.reserve(reservableVertices);
    m_modelIndices.reserve(reservableIndices);
  }

  QList<QMatrix4x4> allTransforms;
  allTransforms.reserve(batchCount);

  for (int batchIdx = 0; batchIdx < batchCount; ++batchIdx) {
    const OWzx::SceneBatchSnapshot &snapBatch = snapshot->batches.at(batchIdx);
    allTransforms.append(snapBatch.worldTransform);

    if (!snapBatch.chunk || snapBatch.chunk->isEmpty())
      continue;
    if (snapBatch.sourceObjectIndex < 0 || snapBatch.volumeIndex < 0
        || snapBatch.instanceIndex < 0)
      continue;
    if (filterByActiveSources
        && !activeSourceContains(activeSourceObjectIndices, snapBatch.sourceObjectIndex))
      continue;

    float r = 0.8f;
    float g = 0.8f;
    float b = 0.8f;
    float a = 1.0f;
    // Shared upstream tint (v2.5.3 Precise Seam colors included).
    applyUpstreamVolumeTint(snapBatch.volumeType, snapBatch.extruderId,
                            snapBatch.printable, extruderColors, &r, &g, &b, &a);

    const OWzx::MeshChunk &chunk = *snapBatch.chunk;
    const int vertexCount = chunk.vertexCount();
    const int indexCount = chunk.indexCount();
    const float *pos = chunk.positions.data();
    const QMatrix4x4 &batchWorld = snapBatch.worldTransform;
    const bool swapWinding = batchWorld.determinant() < 0.0f;
    const bool translateOnly = isTranslateOnlyMatrix(batchWorld);
    const float tx = batchWorld.constData()[12];
    const float ty = batchWorld.constData()[13];
    const float tz = batchWorld.constData()[14];

    ModelBatch batch;
    batch.renderObjectId = snapBatch.renderObjectId;
    batch.sourceObjectIndex = snapBatch.sourceObjectIndex;
    batch.volumeIndex = snapBatch.volumeIndex;
    batch.instanceIndex = snapBatch.instanceIndex;
    batch.translucent = a < 0.999f;
    batch.volumeType = snapBatch.volumeType;
    batch.extruderId = snapBatch.extruderId;
    batch.blobIndex = (snapBatch.blobIndex >= 0) ? snapBatch.blobIndex : batchIdx;
    batch.firstVertex = metadataOnly ? 0 : int(m_modelVertices.size());

    bool boundsStarted = false;
    if (metadataOnly) {
      batch.localBounds = chunk.localBounds;
      batch.hasLocalBounds = (vertexCount > 0);
      batch.bounds = snapBatch.worldBounds;
      boundsStarted = vertexCount > 0;
      batch.vertexCount = vertexCount;
    } else {
      if (!composeWorld) {
        for (int vi = 0; vi < vertexCount; ++vi) {
          const float x = pos[size_t(vi) * 3 + 0];
          const float y = pos[size_t(vi) * 3 + 1];
          const float z = pos[size_t(vi) * 3 + 2];
          m_modelVertices.append(ModelVertex{x, y, z, r, g, b, a});
        }
        batch.localBounds = chunk.localBounds;
        batch.hasLocalBounds = (vertexCount > 0);
        batch.bounds = snapBatch.worldBounds;
        boundsStarted = vertexCount > 0;
      } else if (translateOnly) {
        for (int vi = 0; vi < vertexCount; ++vi) {
          const float x = pos[size_t(vi) * 3 + 0] + tx;
          const float y = pos[size_t(vi) * 3 + 1] + ty;
          const float z = pos[size_t(vi) * 3 + 2] + tz;
          const ModelVertex vertex{x, y, z, r, g, b, a};
          m_modelVertices.append(vertex);
          if (!boundsStarted) {
            batch.bounds = ModelBounds{x, y, z, x, y, z};
            boundsStarted = true;
          } else {
            batch.bounds.minX = std::min(batch.bounds.minX, x);
            batch.bounds.minY = std::min(batch.bounds.minY, y);
            batch.bounds.minZ = std::min(batch.bounds.minZ, z);
            batch.bounds.maxX = std::max(batch.bounds.maxX, x);
            batch.bounds.maxY = std::max(batch.bounds.maxY, y);
            batch.bounds.maxZ = std::max(batch.bounds.maxZ, z);
          }
        }
      } else {
        for (int vi = 0; vi < vertexCount; ++vi) {
          const QVector3D worldPt = batchWorld.map(QVector3D(
              pos[size_t(vi) * 3 + 0],
              pos[size_t(vi) * 3 + 1],
              pos[size_t(vi) * 3 + 2]));
          const float x = worldPt.x();
          const float y = worldPt.y();
          const float z = worldPt.z();
          const ModelVertex vertex{x, y, z, r, g, b, a};
          m_modelVertices.append(vertex);
          if (!boundsStarted) {
            batch.bounds = ModelBounds{x, y, z, x, y, z};
            boundsStarted = true;
          } else {
            batch.bounds.minX = std::min(batch.bounds.minX, x);
            batch.bounds.minY = std::min(batch.bounds.minY, y);
            batch.bounds.minZ = std::min(batch.bounds.minZ, z);
            batch.bounds.maxX = std::max(batch.bounds.maxX, x);
            batch.bounds.maxY = std::max(batch.bounds.maxY, y);
            batch.bounds.maxZ = std::max(batch.bounds.maxZ, z);
          }
        }
      }
      batch.vertexCount = int(m_modelVertices.size()) - batch.firstVertex;
    }

    if (boundsStarted) {
      if (!m_hasModelBounds) {
        m_modelBounds = batch.bounds;
        m_hasModelBounds = true;
      } else {
        m_modelBounds.minX = std::min(m_modelBounds.minX, batch.bounds.minX);
        m_modelBounds.minY = std::min(m_modelBounds.minY, batch.bounds.minY);
        m_modelBounds.minZ = std::min(m_modelBounds.minZ, batch.bounds.minZ);
        m_modelBounds.maxX = std::max(m_modelBounds.maxX, batch.bounds.maxX);
        m_modelBounds.maxY = std::max(m_modelBounds.maxY, batch.bounds.maxY);
        m_modelBounds.maxZ = std::max(m_modelBounds.maxZ, batch.bounds.maxZ);
      }
    }

    // Indices are already meshopt_optimizeVertexCache-optimized in MeshChunk.
    if (metadataOnly) {
      batch.firstIndex = 0;
      batch.indexCount = indexCount;
    } else if (indexCount > 0) {
      batch.firstIndex = int(m_modelIndices.size());
      const quint32 base = quint32(batch.firstVertex);
      const quint32 *srcIndices = chunk.indices.data();
      for (int t = 0; t + 2 < indexCount; t += 3) {
        const quint32 i0 = srcIndices[t];
        const quint32 i1 = srcIndices[t + 1];
        const quint32 i2 = srcIndices[t + 2];
        if (swapWinding)
          m_modelIndices.append({base + i0, base + i2, base + i1});
        else
          m_modelIndices.append({base + i0, base + i1, base + i2});
      }
      batch.indexCount = int(m_modelIndices.size()) - batch.firstIndex;
    }

    if (batch.vertexCount > 0 || batch.indexCount > 0) {
      // O(1) revision key from immutable chunkId + resolved color + winding
      // (replaces full-blob FNV-1a hashing).
      const quint64 identity =
          (quint64(quint32(batch.sourceObjectIndex)) << 32)
          ^ (quint64(quint32(batch.volumeIndex)) << 16)
          ^ quint64(quint32(batch.instanceIndex));
      struct DigestKey
      {
        quint64 chunkId;
        float r, g, b, a;
        quint32 flags;
      } key{chunk.chunkId, r, g, b, a,
            (swapWinding ? 1u : 0u) | (composeWorld ? 2u : 0u)};
      quint64 digest = fnv1aHash(reinterpret_cast<const char *>(&key),
                                 qsizetype(sizeof(key)));
      if (composeWorld) {
        digest = fnv1aHash(reinterpret_cast<const char *>(batchWorld.constData()),
                           qsizetype(16 * sizeof(float)), digest);
      }
      quint64 revision;
      const auto it = m_batchGeometryHashes.constFind(identity);
      if (it != m_batchGeometryHashes.constEnd() && it.value().first == digest) {
        revision = it.value().second;
      } else {
        revision = ++m_batchDataRevisionCounter;
        ++m_batchDataGeneration;
        m_batchGeometryHashes.insert(identity, {digest, revision});
      }
      m_batchVertexRevisions.append(revision);
      m_modelBatches.append(batch);
    }
  }

  m_meshDecomposedFormat = true;
  m_meshVolumeLocal = !composeWorld && (!expandIndexedToSoup || metadataOnly);
  m_batchWorldTransforms = std::move(allTransforms);
  if (expandIndexedToSoup && !metadataOnly)
    expandIndexedToSoupImpl();

  rebuildBatchTintColors();
  rebuildSinkingContours();
  recomputeOutsideState();
  m_meshGeneration = qint64(snapshot->revision);
  markDirty(DirtyMesh | DirtyGpu);
}

// FIX-5M GPU transport bridge. One transient corner-array build per topology
// revision: the expanded stream costs cornerCount * 28B transiently but the
// retained layout is the legacy soup every pipeline already consumes, so no
// shader/pipeline/pick-path changes ride on this phase. The GUI-side picking
// scene never calls this — it keeps unique vertices + shared indices and the
// BVH dereferences corners through the index stream.
void PrepareSceneData::expandIndexedToSoupImpl()
{
  QList<ModelVertex> expanded;
  expanded.reserve(m_modelIndices.size());
  const quint32 *idx = m_modelIndices.constData();
  const int indexTotal = int(m_modelIndices.size());
  const ModelVertex *verts = m_modelVertices.constData();
  const int vertexTotal = int(m_modelVertices.size());
  for (int i = 0; i < indexTotal; ++i) {
    const quint32 corner = idx[i];
    if (size_t(corner) >= size_t(vertexTotal)) {
      // parseIndexedMeshV3 already validates corners; this guard keeps the
      // expansion total against any future producer regression.
      clearModelGeometry();
      return;
    }
    expanded.append(verts[int(corner)]);
  }
  m_modelVertices = std::move(expanded);

  // Remap batches to corner ranges: batch k's corners occupy
  // [indexPrefix[k], indexPrefix[k] + indexCount[k]) in the expanded stream.
  // sorted m_modelBatches are in append order == batch order, so a running
  // corner base works.
  int cornerBase = 0;
  for (ModelBatch &batch : m_modelBatches) {
    batch.firstVertex = cornerBase;
    batch.vertexCount = batch.indexCount;
    batch.firstIndex = 0;
    batch.indexCount = 0; // pure soup semantics from here on
    cornerBase += batch.vertexCount;
  }
  // O2: the soup expansion rewrote every batch's corner ranges -- the old
  // revisions no longer describe the resident bytes.
  for (quint64 &rev : m_batchVertexRevisions)
    rev = ++m_batchDataRevisionCounter;
  ++m_batchDataGeneration;
  m_modelIndices.clear();
}

void PrepareSceneData::setSelectedSourceObjectIndex(int sourceObjectIndex)
{
  if (m_selectedSourceObjectIndex == sourceObjectIndex)
    return;

  m_selectedSourceObjectIndex = sourceObjectIndex;
  // Selection is an upstream Selection/GLCanvas3D state change. It affects a
  // small highlight path, not the resident model vertex buffer.
  markDirty(DirtySelection);
}

// P15.11 (MULTICENTER): mirror the full multi-selection (upstream
// Selection::get_bounding_box unions every selected volume). A change marks
// DirtySelection so the highlight + gizmo paths rebuild on the next frame.
void PrepareSceneData::setSelectedSourceObjectIndices(const QList<int> &sourceObjectIndices)
{
  if (sameObjectIndices(m_selectedSourceObjectIndices, sourceObjectIndices))
    return;

  m_selectedSourceObjectIndices = sourceObjectIndices;
  markDirty(DirtySelection);
}

// PER-INSTANCE-SEL: scope the selection highlight + gizmo pivot to one
// instance row of the selected object. Like the object-level selection
// setters this only touches the small selection path, never the resident
// model vertex buffer.
void PrepareSceneData::setSelectedInstanceIndex(int instanceIndex)
{
  if (m_selectedInstanceIndex == instanceIndex)
    return;

  m_selectedInstanceIndex = instanceIndex;
  markDirty(DirtySelection);
}

void PrepareSceneData::setHoveredSourceObjectIndex(int sourceObjectIndex)
{
  if (m_hoveredSourceObjectIndex == sourceObjectIndex)
    return;

  m_hoveredSourceObjectIndex = sourceObjectIndex;
  markDirty(DirtySelection);
}

void PrepareSceneData::markCameraDirty()
{
  markDirty(DirtyCamera);
}

quint32 PrepareSceneData::peekDirtyFlags() const
{
  return m_dirtyFlags;
}

quint32 PrepareSceneData::takeDirtyFlags()
{
  const quint32 flags = m_dirtyFlags;
  m_dirtyFlags = DirtyNone;
  return flags;
}

void PrepareSceneData::clearDirtyFlags()
{
  m_dirtyFlags = DirtyNone;
}

// OWzx (2026-11-10, memory lever 2): see the declaration in the header.
// Follows the existing m_pickingRaycaster.reset() pattern in the parse
// paths; pickingRaycaster() lazily rebuilds the BVH from the current
// vertices/indices/batches on the next access.
void PrepareSceneData::releaseModelPayload()
{
  m_modelVertices.clear();
  m_modelIndices.clear();
  m_modelBatches.clear();
  m_batchVertexRevisions.clear();
  m_pickingRaycaster.reset();
}

// S2: masked settle — clear exactly the bits whose channel uploads succeeded
// this frame; failed channels (and untouched payload bits) stay pending and
// re-route on the next frame.
void PrepareSceneData::clearDirtyFlags(quint32 mask)
{
  m_dirtyFlags &= ~mask;
}

// ── S2 pure routing/seaming: the render() single rule reads the registry
// only through these two functions, so the canvas routing and the
// swapchain-rebuild seeding stay unit-locked without a GPU.
quint32 PrepareSceneData::uploadChannelsForCanvas(int canvasType, quint32 dirtyFlags)
{
  const quint32 payload = dirtyFlags & kScenePayloadMask;
  // The camera feed (view/MVP/eye changes) is consumed by MORE channels than
  // the camera UBO: the navigator cube re-projects its overlay pixels
  // through the fresh inverse MVP (uploadNavigatorBuffer reads m_cameraView
  // + m_cameraMvp), so the feed projects onto DirtyNavigator on BOTH
  // canvases — otherwise an orbit would redraw the cube's stale world-space
  // vertices through the new MVP (drift/deformation).
  const bool cameraFeed = (payload & kCameraFeedMask) != 0;
  quint32 channels = dirtyFlags & kRendererChannelMask;
  if (canvasType == kCanvasPreview) {
    // Preview canvas: only its own channels route. Scene-canvas bits seeded
    // before the first synchronize (or set by shared mirror code) stay
    // stored but never route, so they cannot cause a per-frame batch.
    channels &= kPreviewCanvasChannelMask;
    // PREVIEW-BED: project the bed payload onto the preview's bed-vertex
    // channel (the prepare canvas routes these through DirtySceneBuffers,
    // which the preview canvas never runs). First-frame seeding arms the
    // payload, so the buffers upload once even when the bed equals the
    // PrepareSceneData defaults.
    if ((payload & (DirtyBed | DirtyPlate)) != 0)
      channels |= DirtyBedBuffers;
    if (cameraFeed) {
      channels |= DirtyCameraUniform;
      channels |= DirtyNavigator;
    }
  } else {
    channels &= kSceneCanvasChannelMask;
    // Any payload change opens the scene composite (the historical (a) gate:
    // bed/model/highlight/assembly re-check their own granularity inside).
    if (payload != DirtyNone)
      channels |= DirtySceneBuffers;
    if (cameraFeed) {
      channels |= DirtyCameraUniform;
      channels |= DirtyNavigator;
    }
    if ((payload & kCutPlaneFeedMask) != 0)
      channels |= DirtyCutPlane;
    if ((payload & kBedTextureFeedMask) != 0)
      channels |= DirtyBedTexture;
  }
  return channels;
}

quint32 PrepareSceneData::seedMaskForCanvas(int canvasType)
{
  // Full payload: the sub-buffer granularity inside the scene/camera channels
  // re-runs once (the retired *Uploaded-flag reset + m_frameCount window did
  // exactly this). Channel bits: everything the canvas can route, so the
  // first frame after initialize() re-uploads every channel — per-channel
  // first-frame visibility by construction.
  if (canvasType == kCanvasPreview)
    return kScenePayloadMask | kPreviewCanvasChannelMask;
  return kScenePayloadMask | kSceneCanvasChannelMask;
}

float PrepareSceneData::bedWidth() const
{
  return m_bedWidth;
}

float PrepareSceneData::bedDepth() const
{
  return m_bedDepth;
}

float PrepareSceneData::bedOriginX() const
{
  return m_bedOriginX;
}

float PrepareSceneData::bedOriginY() const
{
  return m_bedOriginY;
}

int PrepareSceneData::bedShapeType() const
{
  return m_bedShapeType;
}

float PrepareSceneData::bedDiameter() const
{
  return m_bedDiameter;
}

bool PrepareSceneData::showBed() const
{
  return m_showBed;
}

float PrepareSceneData::fineGridSpacingMm() const
{
  // vp-7 (GRIDSTEP): report the live adaptive step (2DBed.cpp:27-36 ladder)
  // so external readers match what rebuildPlateGeometry actually draws.
  return adaptiveGridStepMm(m_bedShapeType == 1
                                ? m_bedDiameter
                                : std::min(m_bedWidth, m_bedDepth));
}

float PrepareSceneData::coarseGridSpacingMm() const
{
  return kCoarseGridMm;
}

int PrepareSceneData::currentPlateIndex() const
{
  return m_currentPlateIndex;
}

int PrepareSceneData::plateCount() const
{
  return m_plateCount;
}

const QList<int> &PrepareSceneData::activeObjectIndices() const
{
  return m_activeObjectIndices;
}

qint64 PrepareSceneData::meshGeneration() const
{
  return m_meshGeneration;
}

const QList<PrepareSceneData::Vertex> &PrepareSceneData::bedFillVertices() const
{
  return m_bedFillVertices;
}

const QList<PrepareSceneData::Vertex> &PrepareSceneData::bedExcludeFillVertices() const
{
  return m_bedExcludeFillVertices;
}

const QList<PrepareSceneData::Vertex> &PrepareSceneData::imexZoneFillVertices() const
{
  return m_imexZoneFillVertices;
}

const QList<PrepareSceneData::Vertex> &PrepareSceneData::bedLineVertices() const
{
  return m_bedLineVertices;
}

const QList<PrepareSceneData::Vertex> &PrepareSceneData::bedBottomLineVertices() const
{
  return m_bedBottomLineVertices;
}

const QList<PrepareSceneData::BoldLine> &PrepareSceneData::bedBoldLines() const
{
  // P15.8 (BOLDGRID): every-5th grid line; the renderer expands each record
  // to a constant ~2px screen-space strip (upstream render_grid second
  // bolder draw, PartPlate.cpp:909-911).
  return m_bedBoldLines;
}

const QList<PrepareSceneData::BoldLine> &PrepareSceneData::bedFineLines() const
{
  // P15.8 (BOLDGRID) v3: fine grid lines share the bolder set's screen-space
  // strip transport (60% alpha keeps the line hierarchy).
  return m_bedFineLines;
}

const QList<PrepareSceneData::BoldLine> &PrepareSceneData::bedEdgeLines() const
{
  // BEDAUDIT v4: border/contour records — never-fade spacing so the outline
  // keeps full alpha at any angle (upstream m_gridlines carries the border
  // in the same 1px draw, unfaded).
  return m_bedEdgeLines;
}

const QList<PrepareSceneData::ModelVertex> &PrepareSceneData::sinkingContourVertices() const
{
  // P15.5 (SINK): white bed-plane contour bands
  // (upstream GLVolume::SinkingContours, 3DScene.cpp:108-161).
  return m_sinkingContourVertices;
}

const QList<PrepareSceneData::SinkingContourRange> &PrepareSceneData::sinkingContourRanges() const
{
  return m_sinkingContourRanges;
}

const QList<PrepareSceneData::ModelVertex> &PrepareSceneData::bedAxesVertices() const
{
  // P15.7 (AXES): X/Y/Z origin arrows
  // (upstream Bed3D::Axes::render, 3DBed.cpp:183-245).
  return m_bedAxesVertices;
}

const QList<PrepareSceneData::ModelVertex> &PrepareSceneData::bedLimitVertices() const
{
  return m_bedLimitVertices;
}

const QList<PrepareSceneData::ModelVertex> &PrepareSceneData::modelVertices() const
{
  return m_modelVertices;
}

const QList<PrepareSceneData::ModelBatch> &PrepareSceneData::modelBatches() const
{
  return m_modelBatches;
}

const PrepareSceneData::ModelBounds &PrepareSceneData::modelBounds() const
{
  return m_modelBounds;
}

bool PrepareSceneData::hasModelBounds() const
{
  return m_hasModelBounds;
}

int PrepareSceneData::selectedSourceObjectIndex() const
{
  return m_selectedSourceObjectIndex;
}

const QList<int> &PrepareSceneData::selectedSourceObjectIndices() const
{
  return m_selectedSourceObjectIndices;
}

int PrepareSceneData::hoveredSourceObjectIndex() const
{
  return m_hoveredSourceObjectIndex;
}

const PrepareSceneData::PrintVolume &PrepareSceneData::printVolume() const
{
  return m_printVolume;
}

void PrepareSceneData::setInstancePlates(const std::optional<InstancePlates> &plates)
{
  if (m_instancePlates == plates) return;
  m_instancePlates = plates;
  recomputeOutsideState();
}

bool PrepareSceneData::anyVolumeOutside() const
{
  return m_anyVolumeOutside;
}

bool PrepareSceneData::containsCurrentPlatePoint(float x, float z) const
{
  if (m_currentPlateIndex < 0 || m_currentPlateIndex >= m_plateCount
      || !std::isfinite(x) || !std::isfinite(z)) {
    return false;
  }

  float dx, dz;
  plateGridOffset(m_currentPlateIndex, m_plateCount, m_bedWidth, m_bedDepth, dx, dz);
  const float left = m_bedOriginX + dx;
  const float top = m_bedOriginY + dz;
  if (m_bedShapeType == 1) {
    const float radius = m_bedDiameter * 0.5f;
    const float cx = left + m_bedWidth * 0.5f;
    const float cz = top + m_bedDepth * 0.5f;
    const float dx = x - cx;
    const float dz = z - cz;
    return dx * dx + dz * dz <= radius * radius;
  }

  return x >= left && x <= left + m_bedWidth
      && z >= top && z <= top + m_bedDepth;
}

float PrepareSceneData::sanitizeExtent(float value, float fallback)
{
  if (!std::isfinite(value))
    value = fallback;
  return std::clamp(value, kMinBedSizeMm, kMaxBedSizeMm);
}

bool PrepareSceneData::nearlyEqual(float left, float right)
{
  return std::abs(left - right) <= 0.0001f;
}

bool PrepareSceneData::sameObjectIndices(const QList<int> &left, const QList<int> &right)
{
  if (left.size() != right.size())
    return false;
  for (int i = 0; i < left.size(); ++i) {
    if (left.at(i) != right.at(i))
      return false;
  }
  return true;
}

void PrepareSceneData::markDirty(quint32 flags)
{
  m_dirtyFlags |= flags;
}

int PrepareSceneData::computePlateColumns(int plateCount)
{
  // Q8(5): delegate to the shared helper (upstream PartPlate.hpp:38
  // compute_colum_count) instead of keeping a renderer-local copy -- the
  // model grid (PartPlateList) and the rendered grid can no longer drift.
  return OWzx::compute_colum_count(plateCount);
}

void PrepareSceneData::plateGridOffset(int plateIndex, int plateCount,
                                       float bedWidth, float bedDepth,
                                       float &outOffsetX, float &outOffsetZ)
{
  // PartPlateList::computeOrigin and GCodeProcessor move vertices use
  // slic3r XY. Rotate the grid translation exactly like model vertices and
  // toolpaths: scene (x, z, -y). Row 1 has negative Y and positive scene Z.
  double offX = 0.0;
  double offY = 0.0;
  OWzx::PartPlateGridLayout::gridOffset(plateIndex, plateCount,
                                        double(bedWidth), double(bedDepth),
                                        &offX, &offY);
  outOffsetX = float(offX);
  outOffsetZ = -float(offY);
}

// ── PLATEICONS-GL: bed icon ground rects (upstream PartPlate.cpp:633-700) ──
namespace {
// PartPlate.cpp:61-70 constants (mm at the 200mm reference bed).
constexpr float kIconSize = 16.0f;
constexpr float kNameEditIconSize = 9.0f;
constexpr float kIconGapTop = 3.0f;
constexpr float kIconGapLeft = 3.0f;
constexpr float kIconGapY = 5.0f;
constexpr float kTextOffsetX1 = 3.0f;
constexpr float kTextOffsetX2 = 1.0f;
constexpr float kTextOffsetY = 1.0f;
}  // namespace

float PrepareSceneData::plateIconScale(float bedDepth)
{
  return bedDepth / 200.0f;
}

PrepareSceneData::PlateIconRect PrepareSceneData::plateIconRect(
    int plateIndex, int plateCount, int iconId, float bedWidth, float bedDepth,
    float originX, float originY)
{
  PlateIconRect rect;
  rect.plateIndex = plateIndex;
  rect.iconId = iconId;
  const float f = plateIconScale(bedDepth);
  const float size = kIconSize * f;
  // Column slot = the upstream index order (Delete 0 ... MoveFront 5);
  // NameEdit does not live in the column (pencil sits by the plate name).
  const int slot = iconId >= int(PlateIconId::NameEdit) ? 0 : iconId;
  float offsetX = 0.0f;
  float offsetY = 0.0f;
  plateGridOffset(plateIndex, plateCount, bedWidth, bedDepth, offsetX, offsetY);
  const float farZ = originY + offsetY;
  const float maxX = originX + offsetX + bedWidth;
  // p = bed max corner + (gap_left, -(slot*(size+gap_y)+gap_top)), then the
  // quad spans (p.x, p.y-size)..(p.x+size, p.y) in slic3r bed coords
  // (PartPlate.cpp:641-655). slic3r +Y = far; Qt +Z = near, so the slic3r
  // descent toward the viewer is an INCREASING z here, and the quad's
  // slic3r y-range [p.y - size, p.y] maps to z [top, top + size] with
  // top = farZ + gap_top + slot*(size+gap_y).
  const float top = farZ + (kIconGapTop + float(slot) * (size + kIconGapY)) * f;
  // Upstream hangs the column just OUTSIDE the bed extents (gap_left beyond
  // bed_ext max, PartPlate.cpp:684-688), so the printable area stays clear
  // (the 2026-10-25 user ruling). The old "quads past the bed fill do not
  // rasterize" finding was a coplanar-depth misdiagnosis — the icon quads
  // now ride at +0.2mm and render fine outside the fill.
  rect.x0 = maxX + kIconGapLeft * f;
  rect.x1 = rect.x0 + size;
  rect.z0 = top;
  rect.z1 = top + size;
  return rect;
}

PrepareSceneData::PlateIconRect PrepareSceneData::plateNameEditRect(
    int plateIndex, int plateCount, float nameWidthWorldUnits,
    float bedWidth, float bedDepth, float originX, float originY)
{
  PlateIconRect rect;
  rect.plateIndex = plateIndex;
  rect.iconId = int(PlateIconId::NameEdit);
  const float f = plateIconScale(bedDepth);
  const float size = kNameEditIconSize * f;
  float offsetX = 0.0f;
  float offsetY = 0.0f;
  plateGridOffset(plateIndex, plateCount, bedWidth, bedDepth, offsetX, offsetY);
  // Pencil = name width + text offset Y right of the far-left corner
  // (PartPlate.cpp:660-663: p = bed min corner + (name_width, offset_y)).
  // Both name text and pencil sit OUTSIDE the plate, beyond the far edge
  // (PartPlate renders them at bed_ext[3] growing outward from the sheet).
  rect.x0 = originX + offsetX + nameWidthWorldUnits + kTextOffsetY * f;
  rect.x1 = rect.x0 + size;
  const float farZ = originY + offsetY;
  rect.z1 = farZ - kTextOffsetY * f;
  rect.z0 = rect.z1 - size;
  return rect;
}

PrepareSceneData::PlateIconRect PrepareSceneData::plateIndexBadgeRect(
    int plateIndex, int plateCount, float bedWidth, float bedDepth,
    float originX, float originY)
{
  PlateIconRect rect;
  rect.plateIndex = plateIndex;
  rect.iconId = -1;
  const float f = plateIconScale(bedDepth);
  const float size = kIconSize * f;
  float offsetX = 0.0f;
  float offsetY = 0.0f;
  plateGridOffset(plateIndex, plateCount, bedWidth, bedDepth, offsetX, offsetY);
  // calc_vertex_for_number #else branch (PartPlate.cpp:685-695): the badge
  // hangs OUTSIDE the plate's near-right corner, in the gutter (the 01 in
  // the upstream reference sits right of the plate edge). x grows past the
  // right edge; slic3r measures the badge upward from the near edge
  // (+Y = far = -z here), so the z band stays inset at the near edge.
  const float nearZ = originY + offsetY + bedDepth;
  rect.x0 = originX + offsetX + bedWidth + kIconGapLeft * f + kTextOffsetX1 * f;
  rect.x1 = originX + offsetX + bedWidth + kIconGapLeft * f + size - kTextOffsetX2 * f;
  rect.z0 = nearZ - (size - kTextOffsetY * f);
  rect.z1 = nearZ - kTextOffsetY * f;
  return rect;
}

// ── Q2 (PLATEICONS): pure decision seams (see PrepareSceneData.h) ────────
PrepareSceneData::PlateIconAtlasUpload PrepareSceneData::plateIconAtlasUploadDecision(
    quint64 pendingCacheKey, quint64 uploadedCacheKey,
    bool textureValid, const QSize &textureSize, const QSize &atlasSize)
{
  PlateIconAtlasUpload out;
  out.recreateTexture = !textureValid || textureSize != atlasSize;
  // A freshly (re)created texture holds garbage until the first upload, so
  // recreation always forces the pixel transfer; afterwards the cacheKey of
  // the pixels actually resident in the texture gates every re-upload (an
  // unchanged key means the 2048x2048x4 transfer is redundant).
  out.uploadPixels = out.recreateTexture || pendingCacheKey != uploadedCacheKey;
  return out;
}

bool PrepareSceneData::plateIconHoverTargetChanged(int oldPlate, int oldIcon,
                                                   bool hit, int newPlate,
                                                   int newIcon)
{
  // A miss normalizes to the (-1, -1) target so empty->empty moves compare
  // equal and stay no-ops; any plate/icon transition (enter, leave, swap)
  // reports a change.
  const int targetPlate = hit ? newPlate : -1;
  const int targetIcon = hit ? newIcon : -1;
  return targetPlate != oldPlate || targetIcon != oldIcon;
}

// ── Q3 (CAP-GATE): pure decision seam (see PrepareSceneData.h) ───────────────
bool PrepareSceneData::previewCapUploadArmed(int newMoveEnd,
                                             int mirroredMoveEnd,
                                             int lastCapMoveEnd)
{
  // A real move-position change always re-caps. Otherwise the cap only
  // comes back when the GPU-side state is known stale while a partial view
  // is active (moveEnd > 0); moveEnd 0 is the full view -- no cap is drawn,
  // so there is nothing to arm.
  if (newMoveEnd != mirroredMoveEnd)
    return true;
  return newMoveEnd > 0 && lastCapMoveEnd != newMoveEnd;
}

void PrepareSceneData::rebuildBedGeometry()
{
  m_bedFillVertices.clear();
  m_bedExcludeFillVertices.clear();
  m_imexZoneFillVertices.clear();
  m_collisionVolumeFaces.clear();
  m_collisionVolumeEdges.clear();
  m_bedLineVertices.clear();
  m_bedBottomLineVertices.clear();
  m_bedBoldLines.clear();
  m_bedFineLines.clear();
  m_bedEdgeLines.clear();
  m_extruderAreaLines.clear();
  m_bedLimitVertices.clear();
  m_bedAxesVertices.clear();

  if (!m_showBed) {
    updatePrintVolume();
    return;
  }

  // Source-truth mapping: upstream PartPlateList renders EVERY plate in a
  // grid — cols = ceil(sqrt(count)) (PartPlate.hpp:38 compute_colum_count),
  // stride = bed size * (1 + 1/5) (PartPlate.cpp:53 LOGICAL_PART_PLATE_GAP,
  // compute_shape_position PartPlate.cpp:3206). The selected plate uses
  // SELECT_COLOR + LINE_TOP_SEL_COLOR; the others UNSELECT_DARK_COLOR +
  // LINE_TOP_DARK_COLOR (PartPlate::render_background/render_grid).
  const int plateCount = m_plateCount > 0 ? m_plateCount : 1;
  const int cols = computePlateColumns(plateCount);

  for (int i = 0; i < plateCount; ++i) {
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    plateGridOffset(i, plateCount, m_bedWidth, m_bedDepth, offsetX, offsetY);
    const float left = m_bedOriginX + offsetX;
    const float top = m_bedOriginY + offsetY;
    const bool selected = (m_plateCount <= 0) || (i == m_currentPlateIndex);
    rebuildPlateGeometry(i / cols, i % cols, left, top, selected);
  }

  rebuildAxesGeometry();
  updatePrintVolume();
  rebuildHeightLimitGeometry();
}

void PrepareSceneData::rebuildPlateGeometry(int plateRow, int plateCol,
                                            float left, float top, bool selected)
{
  Q_UNUSED(plateRow);
  Q_UNUSED(plateCol);
  const float right = left + m_bedWidth;
  const float bottom = top + m_bedDepth;

  const float fillR = selected ? kFillSelR : kFillUnselR;
  const float fillG = selected ? kFillSelG : kFillUnselG;
  const float fillB = selected ? kFillSelB : kFillUnselB;
  const float fillA = selected ? kFillSelA : kFillUnselA;
  const float lineR = selected ? kLineSelR : kLineUnselR;
  const float lineG = selected ? kLineSelG : kLineUnselG;
  const float lineB = selected ? kLineSelB : kLineUnselB;
  // vp-7 (GRIDSTEP): upstream sizes the grid off the bed's short edge
  // (PartPlate::calc_gridlines -> Bed_2D::calculate_grid_step,
  // PartPlate.cpp:545-566, 2DBed.cpp:27-36); the circle bed's short edge is
  // its diameter.
  const float gridStep = adaptiveGridStepMm(m_bedShapeType == 1
                                                ? m_bedDiameter
                                                : std::min(m_bedWidth, m_bedDepth));

  // Upstream render order (PartPlate::render 2728-2765): background fill,
  // then exclude area, then grid. Same fill buffer keeps the layering.
  if (m_bedShapeType == 1) {
    // P15.6 (CIRCLEBED): circular plate — fan-triangulated boundary polygon
    // fill (upstream init_model_from_poly convex fan over the circle bed
    // shape) + boundary chords clipped to the circle (upstream
    // calc_gridlines intersection_pl with the plate polygon).
    const float cx = left + m_bedWidth * 0.5f;
    const float cz = top + m_bedDepth * 0.5f;
    const float radius = m_bedDiameter * 0.5f;
    for (int s = 0; s < kCircleSegments; ++s) {
      const float a0 = 2.0f * kPi * float(s) / float(kCircleSegments);
      const float a1 = 2.0f * kPi * float(s + 1) / float(kCircleSegments);
      const float x0 = cx + radius * std::cos(a0);
      const float z0 = cz + radius * std::sin(a0);
      const float x1 = cx + radius * std::cos(a1);
      const float z1 = cz + radius * std::sin(a1);
      // fan triangle center -> s -> s+1
      m_bedFillVertices.append(Vertex{cx, cz, fillR, fillG, fillB, fillA});
      m_bedFillVertices.append(Vertex{x0, z0, fillR, fillG, fillB, fillA});
      m_bedFillVertices.append(Vertex{x1, z1, fillR, fillG, fillB, fillA});
      // boundary chord (upstream appends the bed contour lines to the
      // gridline set, PartPlate.cpp:507-509)
      appendLine(x0, z0, x1, z1, lineR, lineG, lineB, 0.95f);
      appendBottomLine(x0, z0, x1, z1);
    }

    // Fine grid clipped to the circle: straight lines every gridStep mm
    // (vp-7 GRIDSTEP) with the chord endpoints computed from the circle
    // (upstream clips the same straight lines against the circle polygon,
    // PartPlate.cpp:504-505). Bolder every 5th line measured from the plate
    // edge (upstream generate_grid counts from the plate origin with
    // count % 5, 2DBed.cpp:41-67; the origin line itself is the border, so
    // inner bold lines sit at k = 5/10/15/20 spacings).
    for (int k = 1; ; ++k) {
      const float x = left + float(k) * gridStep;
      if (x >= right)
        break;
      const float dx = x - cx;
      if (std::abs(dx) >= radius)
        continue;
      const float half = std::sqrt(radius * radius - dx * dx);
      const bool bold = (k % kBoldEveryNth) == 0;
      if (bold) {
        appendBoldLine(x, cz - half, x, cz + half, lineR, lineG, lineB);
      } else {
        // v3: fine chords take the screen-space strip set (60% alpha).
        m_bedFineLines.append(BoldLine{x, cz - half, x, cz + half, lineR, lineG, lineB, 0.6f});
        appendBottomLine(x, cz - half, x, cz + half);
      }
    }
    for (int k = 1; ; ++k) {
      const float y = top + float(k) * gridStep;
      if (y >= bottom)
        break;
      const float dy = y - cz;
      if (std::abs(dy) >= radius)
        continue;
      const float half = std::sqrt(radius * radius - dy * dy);
      const bool bold = (k % kBoldEveryNth) == 0;
      m_bedFineLines.append(BoldLine{cx - half, y, cx + half, y, lineR, lineG, lineB, 0.6f});
      appendBottomLine(cx - half, y, cx + half, y);
      if (bold)
        appendBoldLine(cx - half, y, cx + half, y, lineR, lineG, lineB);
    }
    appendExcludeFills(left, top, selected);
    appendImexZoneFills(left, top);
    appendCollisionVolumePrisms(left, top);
    appendExtruderAreaOutlines(left, top);
    return;
  }

  appendRectFill(left, top, right, bottom, fillR, fillG, fillB, fillA);
  appendExcludeFills(left, top, selected);
  appendImexZoneFills(left, top);
  appendRectBorder(left, top, right, bottom, lineR, lineG, lineB);
  appendCollisionVolumePrisms(left, top);
  appendExtruderAreaOutlines(left, top);

  // The grid lines are ALSO emitted into the bottom-view buffer in
  // LINE_BOTTOM_COLOR: upstream render_grid(bottom=true) keeps every grid
  // line visible from below while border/origin axes stay top-only
  // (render_background runs under `if (!bottom)`).
  // P15.8/vp-7 (BOLDGRID): every 5th line moves to the ~2px bolder set.
  // Upstream generate_grid counts from the plate origin with
  // `(count % 5 ? lines_thin : lines_bold)` (2DBed.cpp:41-67): count 0 is
  // the origin/border line itself, so inner bold lines sit at k = 5/10/15/20
  // spacings from the edge and the first inner line is thin.
  // PartPlate.cpp:909-911 draws the bold set a second time. X bold lines are
  // exclusive to the bolder set; Y bold lines stay in the fine set too
  // (PartPlate.cpp:478-500).
  int gridIndex = 1; // first inner line sits one spacing from the edge
  for (float x = left + gridStep; x < right; x += gridStep, ++gridIndex) {
    if (gridIndex % kBoldEveryNth == 0) {
      appendBoldLine(x, top, x, bottom, lineR, lineG, lineB);
    } else {
      // v3 (BOLDGRID): fine grid lines take the screen-space strip set
      // (60% alpha keeps the bolder hierarchy; the 1px line set keeps only
      // the border).
      m_bedFineLines.append(BoldLine{x, top, x, bottom, lineR, lineG, lineB, 0.6f});
      appendBottomLine(x, top, x, bottom);
    }
  }
  gridIndex = 1;
  for (float y = top + gridStep; y < bottom; y += gridStep, ++gridIndex) {
    m_bedFineLines.append(BoldLine{left, y, right, y, lineR, lineG, lineB, 0.6f});
    appendBottomLine(left, y, right, y);
    if (gridIndex % kBoldEveryNth == 0)
      appendBoldLine(left, y, right, y, lineR, lineG, lineB);
  }
}

void PrepareSceneData::clearModelGeometry()
{
  // PICK-BVH: any geometry rebuild invalidates the picking tree; the next
  // pick rebuilds it lazily (upstream MeshRaycaster is rebuilt the same way
  // when a volume's mesh changes).
  m_pickingRaycaster.reset();
  m_metadataOnlySnapshot.reset();
  m_instancePlates.reset();
  m_modelVertices.clear();
  m_modelIndices.clear();
  m_modelBatches.clear();
  m_modelBounds = ModelBounds{};
  m_hasModelBounds = false;
  // S3: the decomposed format + its transform channel describe the resident
  // batches; with the batches gone they are meaningless.
  m_meshDecomposedFormat = false;
  m_batchWorldTransforms.clear();
  // O1 (TINT): derived tint channels follow the batches.
  m_batchPickColors.clear();
  m_batchGhostColors.clear();
  // O2 (REGION UPLOAD): revisions follow the batches. The identity->hash
  // map deliberately SURVIVES the clear: a re-parse of an edited scene
  // inherits revisions for batches whose bytes did not change.
  m_batchVertexRevisions.clear();
  // P15.5 (SINK)/P15.3 (OUTOFBED): derived state follows the batches.
  m_sinkingContourVertices.clear();
  m_sinkingContourRanges.clear();
  m_anyVolumeOutside = false;
}

// O2 (REGION UPLOAD): fast 8-byte word-wise deterministic hash over a byte
// range (optionally seeded, so a color digest can be folded into the geometry hash).
quint64 PrepareSceneData::fnv1aHash(const char *data, qsizetype size, quint64 seed)
{
  quint64 hash = seed ^ quint64(0xcbf29ce484222325ULL);
  qsizetype i = 0;
  for (; i + 8 <= size; i += 8) {
    quint64 word = 0;
    std::memcpy(&word, data + i, sizeof(word));
    hash ^= word;
    hash *= quint64(0x9e3779b97f4a7c15ULL);
    hash ^= hash >> 32;
  }
  for (; i < size; ++i) {
    hash ^= quint64(uchar(data[i]));
    hash *= quint64(0x100000001b3ULL);
  }
  return hash;
}

// O1 (TINT): per-batch uniform colors for the tint pipelines. The renderer
// draws the model VB once per batch with a dynamic-offset tint instead of
// building recolored vertex duplicates (the pick thumbnail + the preview
// ghost shell were two full-size copies of the model).
//
// Pick: the renderer palette hash (2654435761u keyed by source object,
// opaque alpha) -- the same colors the deleted pick-soup recolor walk used.
// Ghost: the batch's extruder color + the upstream load_shells 0.5 alpha
// (GCodeViewer.cpp:2330-2337); non-model batches (modifiers/negatives) get
// a never-drawn sentinel (negative alpha). Invalid extruder ids clamp to
// the first color; a missing extruder list falls back to the neutral gray
// (GLVolume::NEUTRAL_COLOR).
void PrepareSceneData::rebuildBatchTintColors()
{
  const int batchCount = int(m_modelBatches.size());
  m_batchPickColors.resize(batchCount);
  m_batchGhostColors.resize(batchCount);
  for (int i = 0; i < batchCount; ++i) {
    const ModelBatch &batch = m_modelBatches.at(i);

    const quint32 h = quint32(batch.sourceObjectIndex) * 2654435761u;
    m_batchPickColors[i] = QVector4D(
        float((h >> 16) & 0xFF) / 255.0f,
        float((h >> 8) & 0xFF) / 255.0f,
        float(h & 0xFF) / 255.0f, 1.0f);

    if (batch.volumeType != 0) {
      m_batchGhostColors[i] = QVector4D(0.0f, 0.0f, 0.0f, -1.0f);
      continue;
    }
    constexpr float kGhostAlpha = 0.5f;
    constexpr float kNeutral[3] = {0.8f, 0.8f, 0.8f};
    float tintR = kNeutral[0], tintG = kNeutral[1], tintB = kNeutral[2];
    if (!m_extruderColorsForTints.isEmpty()) {
      int colorIndex = batch.extruderId - 1;
      if (colorIndex < 0 || colorIndex >= m_extruderColorsForTints.size())
        colorIndex = 0; // invalid extruder falls back to the first color
      const QVector4D &color = m_extruderColorsForTints.at(colorIndex);
      tintR = color.x();
      tintG = color.y();
      tintB = color.z();
    }
    m_batchGhostColors[i] = QVector4D(tintR, tintG, tintB, kGhostAlpha);
  }
}

// S3: contour bands rebuilt from the resident world-space batches. Shared by
// the parse path and the transform-only recompose (sinking contact bands
// move with instance transforms).
void PrepareSceneData::rebuildSinkingContours()
{
  m_sinkingContourVertices.clear();
  m_sinkingContourRanges.clear();
  for (const ModelBatch &batch : m_modelBatches) {
    if (batch.bounds.minY < kSinkingThreshold
        && batch.bounds.maxY >= kSinkingThreshold)
      appendSinkingContours(batch);
  }
}

// S3: recompose one batch's vertex range in place through `world`, which is
// the DELTA from the matrix the vertices are currently composed with to the
// new one (setInstanceTransforms passes next * previous^-1). swapWinding flips
// triangle winding per triple (the same compose-time flip the parse path
// applies to decomposed payloads) and is requested on a handedness change.
// Translate-only matrices (the gizmo-drag dominant case) take the exact
// float-add fast path -- see isTranslateOnlyMatrix.
void PrepareSceneData::recomposeBatchRange(ModelBatch &batch,
                                           const QMatrix4x4 &world,
                                           bool swapWinding)
{
  const bool translateOnly = isTranslateOnlyMatrix(world);
  const float tx = world.constData()[12];
  const float ty = world.constData()[13];
  const float tz = world.constData()[14];
  const int first = std::max(0, batch.firstVertex);
  const int end = static_cast<int>(std::min<qsizetype>(
      batch.firstVertex + batch.vertexCount, m_modelVertices.size()));
  for (int i = first; i < end; i += 3) {
    const int tripleEnd = std::min(i + 3, end);
    if (swapWinding && tripleEnd - i == 3) {
      // (0,1,2) -> (0,2,1): exchange the second and third vertex.
      std::swap(m_modelVertices[i + 1], m_modelVertices[i + 2]);
    }
    for (int j = i; j < tripleEnd; ++j) {
      ModelVertex &v = m_modelVertices[j];
      if (translateOnly) {
        v.x += tx;
        v.y += ty;
        v.z += tz;
      } else {
        const QVector3D p = world.map(QVector3D(v.x, v.y, v.z));
        v.x = p.x();
        v.y = p.y();
        v.z = p.z();
      }
    }
  }

  bool batchHasBounds = false;
  for (int i = first; i < end; ++i) {
    const ModelVertex &v = m_modelVertices.at(i);
    if (!batchHasBounds) {
      batch.bounds = ModelBounds{v.x, v.y, v.z, v.x, v.y, v.z};
      batchHasBounds = true;
    } else {
      batch.bounds.minX = std::min(batch.bounds.minX, v.x);
      batch.bounds.minY = std::min(batch.bounds.minY, v.y);
      batch.bounds.minZ = std::min(batch.bounds.minZ, v.z);
      batch.bounds.maxX = std::max(batch.bounds.maxX, v.x);
      batch.bounds.maxY = std::max(batch.bounds.maxY, v.y);
      batch.bounds.maxZ = std::max(batch.bounds.maxZ, v.z);
    }
  }
}

void PrepareSceneData::setInstanceTransforms(
    const QList<QMatrix4x4> &batchWorldTransforms)
{
  // Legacy world-baked blobs carry their transforms inside the vertices --
  // a channel update must not compose a second time on top.
  if (!m_meshDecomposedFormat)
    return;
  if (m_batchWorldTransforms == batchWorldTransforms)
    return;

  const int batchCount = m_modelBatches.size();
  const bool fullRecompose = batchWorldTransforms.size() != m_batchWorldTransforms.size();
  bool anyChanged = false;
  // FIX5M-B3: volume-local mode keeps the vertices untouched -- the per-
  // batch channel matrix IS the transform (upstream GLVolume semantics).
  // Only the CPU-side world bounds (8 local-box corners through the new
  // matrix), a possible handedness index flip, and the derived state
  // (sinking/outside) update here; the renderer re-uploads the tiny matrix
  // array -- zero vertex traffic per drag frame.
  if (m_meshVolumeLocal) {
    for (int batchIndex = 0; batchIndex < batchCount; ++batchIndex) {
      ModelBatch &batch = m_modelBatches[batchIndex];
      const int xformIdx = (batch.blobIndex >= 0) ? batch.blobIndex : batchIndex;
      const bool inNext = (xformIdx >= 0 && xformIdx < batchWorldTransforms.size());
      const bool inPrev = (xformIdx >= 0 && xformIdx < m_batchWorldTransforms.size());
      const QMatrix4x4 next = inNext ? batchWorldTransforms.at(xformIdx) : QMatrix4x4();
      const QMatrix4x4 previous = inPrev ? m_batchWorldTransforms.at(xformIdx) : QMatrix4x4();
      if (!fullRecompose && inNext && inPrev && next == previous)
        continue;
      // Handedness flip: the winding lives in the index triples (the
      // vertices are volume-local), so flip them in place.
      if (!m_metadataOnlySnapshot && batch.indexCount >= 3
          && (next.determinant() < 0.0f) != (previous.determinant() < 0.0f)) {
        for (int t = batch.firstIndex; t + 2 < batch.firstIndex + batch.indexCount; t += 3)
          std::swap(m_modelIndices[t + 1], m_modelIndices[t + 2]);
        // O2: the batch's index bytes changed -- bump its revision so the
        // renderer re-uploads this index range too.
        if (batchIndex < m_batchVertexRevisions.size())
          m_batchVertexRevisions[batchIndex] = ++m_batchDataRevisionCounter;
        ++m_batchDataGeneration;
      }
      // World bounds: map the 8 corners of the cached volume-local AABB
      // through the new matrix in O(1) (avoiding a multi-million vertex scan
      // on every mouse-move frame). Falls back to scanning local vertices only
      // for legacy paths that did not populate localBounds.
      ModelBounds local = batch.localBounds;
      bool localStarted = batch.hasLocalBounds;
      if (!localStarted) {
        const int vEnd = batch.firstVertex + batch.vertexCount;
        for (int v = batch.firstVertex; v < vEnd; ++v) {
          const ModelVertex &lv = m_modelVertices.at(v);
          if (!localStarted) {
            local = ModelBounds{lv.x, lv.y, lv.z, lv.x, lv.y, lv.z};
            localStarted = true;
          } else {
            local.minX = std::min(local.minX, lv.x);
            local.minY = std::min(local.minY, lv.y);
            local.minZ = std::min(local.minZ, lv.z);
            local.maxX = std::max(local.maxX, lv.x);
            local.maxY = std::max(local.maxY, lv.y);
            local.maxZ = std::max(local.maxZ, lv.z);
          }
        }
        if (localStarted) {
          batch.localBounds = local;
          batch.hasLocalBounds = true;
        }
      }
      if (localStarted) {
        bool worldStarted = false;
        for (int corner = 0; corner < 8; ++corner) {
          const QVector3D worldPoint = next.map(QVector3D(
              (corner & 1) ? local.maxX : local.minX,
              (corner & 2) ? local.maxY : local.minY,
              (corner & 4) ? local.maxZ : local.minZ));
          if (!worldStarted) {
            batch.bounds = ModelBounds{worldPoint.x(), worldPoint.y(), worldPoint.z(),
                                     worldPoint.x(), worldPoint.y(), worldPoint.z()};
            worldStarted = true;
          } else {
            batch.bounds.minX = std::min(batch.bounds.minX, worldPoint.x());
            batch.bounds.minY = std::min(batch.bounds.minY, worldPoint.y());
            batch.bounds.minZ = std::min(batch.bounds.minZ, worldPoint.z());
            batch.bounds.maxX = std::max(batch.bounds.maxX, worldPoint.x());
            batch.bounds.maxY = std::max(batch.bounds.maxY, worldPoint.y());
            batch.bounds.maxZ = std::max(batch.bounds.maxZ, worldPoint.z());
          }
        }
      }
      if (inPrev)
        m_batchWorldTransforms[xformIdx] = next;
      anyChanged = true;
    }
  } else {
    // World-composed scene (v2 blobs / pick scene): the vertices carry
    // the previous channel composition; apply only the delta
    // (next * previous^-1) to the resident world-space vertices.
  for (int batchIndex = 0; batchIndex < batchCount; ++batchIndex) {
    ModelBatch &batch = m_modelBatches[batchIndex];
    const int xformIdx = (batch.blobIndex >= 0) ? batch.blobIndex : batchIndex;
    const bool inNext = (xformIdx >= 0 && xformIdx < batchWorldTransforms.size());
    const bool inPrev = (xformIdx >= 0 && xformIdx < m_batchWorldTransforms.size());
    const QMatrix4x4 next = inNext ? batchWorldTransforms.at(xformIdx) : QMatrix4x4();
    const QMatrix4x4 previous = inPrev ? m_batchWorldTransforms.at(xformIdx) : QMatrix4x4();
    if (!fullRecompose && inNext && inPrev && next == previous)
      continue; // untouched batch: no vertex recompose, no bounds rebuild
    // m_modelVertices already hold the batch composed through the PREVIOUS
    // channel matrix, so the in-place recompose must apply only the change
    // from previous to next (next * previous^-1). Applying `next` itself
    // composed the instance transform a second time: any edit after the
    // initial parse -- whose channel matrix is never identity once the
    // object sits at its plate position -- displaced the batch (a mirror
    // flipped the already-positioned vertices about the world origin).
    if (m_modelVertices.isEmpty() && batch.hasLocalBounds) {
      batch.bounds = OWzx::SceneSnapshot::transformBounds(batch.localBounds, next);
      if (batchIndex < m_batchVertexRevisions.size())
        m_batchVertexRevisions[batchIndex] = ++m_batchDataRevisionCounter;
      ++m_batchDataGeneration;
      anyChanged = true;
      if (inPrev)
        m_batchWorldTransforms[xformIdx] = next;
      continue;
    }

    bool previousInvertible = false;
    const QMatrix4x4 previousInverse = previous.inverted(&previousInvertible);
    const QMatrix4x4 delta = previousInvertible ? next * previousInverse : next;
    // Winding was flipped at parse/recompose time for a mirroring previous
    // matrix; flip again only when the handedness changes.
    const bool swapWinding = (next.determinant() < 0.0f) != (previous.determinant() < 0.0f);
    recomposeBatchRange(batch, delta, swapWinding);
    // O2: the recompose rewrote this batch's vertex bytes -- bump its
    // revision so the renderer re-uploads exactly this range.
    if (batchIndex < m_batchVertexRevisions.size())
      m_batchVertexRevisions[batchIndex] = ++m_batchDataRevisionCounter;
    ++m_batchDataGeneration;
    anyChanged = true;
    if (inPrev)
      m_batchWorldTransforms[xformIdx] = next;
  }
  }

  // Full-recompose mode may also SHRINK the channel (protocol violation from
  // the producer); keep the stored list aligned with what was applied.
  if (fullRecompose) {
    m_batchWorldTransforms = batchWorldTransforms;
    anyChanged = true;
  }
  if (!anyChanged)
    return;

  // Scene bounds = union of the per-batch bounds (the batches tile the
  // vertex list, so the union equals the per-vertex scan the parse does).
  m_modelBounds = ModelBounds{};
  m_hasModelBounds = false;
  for (const ModelBatch &batch : m_modelBatches) {
    if (batch.vertexCount <= 0)
      continue;
    if (!m_hasModelBounds) {
      m_modelBounds = batch.bounds;
      m_hasModelBounds = true;
      continue;
    }
    m_modelBounds.minX = std::min(m_modelBounds.minX, batch.bounds.minX);
    m_modelBounds.minY = std::min(m_modelBounds.minY, batch.bounds.minY);
    m_modelBounds.minZ = std::min(m_modelBounds.minZ, batch.bounds.minZ);
    m_modelBounds.maxX = std::max(m_modelBounds.maxX, batch.bounds.maxX);
    m_modelBounds.maxY = std::max(m_modelBounds.maxY, batch.bounds.maxY);
    m_modelBounds.maxZ = std::max(m_modelBounds.maxZ, batch.bounds.maxZ);
  }
  // Derived world-space state follows the moved batches. PICK-BVH: the tree
  // spans world-space triangles, so a moved batch invalidates it.
  m_pickingRaycaster.reset();
  rebuildSinkingContours();
  recomputeOutsideState();
  ++m_instanceTransformGeneration;
  // THE S3 cheap path ends here: the registry arms exactly what a mesh
  // revision would arm, but no blob was re-produced and no payload
  // re-parsed -- render()'s single rule re-uploads from the recomposed
  // resident vertices.
  markDirty(DirtyMesh | DirtyGpu);
}

void PrepareSceneData::updateModelBounds(const ModelVertex &vertex)
{
  if (!m_hasModelBounds) {
    m_modelBounds = ModelBounds{vertex.x, vertex.y, vertex.z, vertex.x, vertex.y, vertex.z};
    m_hasModelBounds = true;
    return;
  }

  m_modelBounds.minX = std::min(m_modelBounds.minX, vertex.x);
  m_modelBounds.minY = std::min(m_modelBounds.minY, vertex.y);
  m_modelBounds.minZ = std::min(m_modelBounds.minZ, vertex.z);
  m_modelBounds.maxX = std::max(m_modelBounds.maxX, vertex.x);
  m_modelBounds.maxY = std::max(m_modelBounds.maxY, vertex.y);
  m_modelBounds.maxZ = std::max(m_modelBounds.maxZ, vertex.z);
}

bool PrepareSceneData::activeSourceContains(const QList<int> &activeSourceObjectIndices, int sourceObjectIndex)
{
  return activeSourceObjectIndices.contains(sourceObjectIndex);
}

quint32 PrepareSceneData::colorForSourceObject(int sourceObjectIndex, float &r, float &g, float &b)
{
  // v5.15 (MODELLIT): upstream renders default model volumes in a single
  // neutral color (GLVolume::NEUTRAL_COLOR = 0.8/0.8/0.8, 3DScene.cpp:169);
  // distinct per-object hues were an OWzx invention. The return value keeps
  // the historical palette-index contract (callers use it as a stable hash).
  static constexpr float kNeutral[3] = {0.8f, 0.8f, 0.8f};
  r = kNeutral[0];
  g = kNeutral[1];
  b = kNeutral[2];
  return quint32(std::abs(sourceObjectIndex)) % 6;
}

void PrepareSceneData::appendLine(float x1, float y1, float x2, float y2, float r, float g, float b, float a)
{
  m_bedLineVertices.append(Vertex{x1, y1, r, g, b, a});
  m_bedLineVertices.append(Vertex{x2, y2, r, g, b, a});
  // BEDAUDIT v4: callers of this sink are the border/contour chords only
  // (the grid moved to fine/bold strip records), so mirror every edge into
  // the never-fade strip set — a hard 1px hardware line strobes at grazing
  // angles exactly like the grid did.
  m_bedEdgeLines.append(BoldLine{x1, y1, x2, y2, r, g, b, a});
}

void PrepareSceneData::appendBottomLine(float x1, float y1, float x2, float y2)
{
  // v5.16 (BEDBOTTOM): LINE_BOTTOM_COLOR grid line for below-horizon views
  // (upstream PartPlate::render_grid(true), PartPlate.cpp:85).
  m_bedBottomLineVertices.append(Vertex{x1, y1, kLineBottomR, kLineBottomG, kLineBottomB, kLineBottomA});
  m_bedBottomLineVertices.append(Vertex{x2, y2, kLineBottomR, kLineBottomG, kLineBottomB, kLineBottomA});
}

void PrepareSceneData::appendBoldLine(float x1, float y1, float x2, float y2, float r, float g, float b)
{
  // P15.8 (BOLDGRID): upstream draws the every-5th-line set a second time
  // with glLineWidth(2.0f * scale) (PartPlate.cpp:909-911); on core profile
  // that goes through the dashed_thick_lines geometry shader — a constant
  // ~2px screen-space strip. The port stores one line record here and the
  // renderer's bold_line pipeline does the screen-space expansion, so the
  // pixel width no longer swings with zoom/orbit (the old 0.5mm world-space
  // quad did). The bottom-view twin uses two parallel 1px lines in
  // LINE_BOTTOM_COLOR (render_grid draws the same bolder set from below).
  const float dx = x2 - x1;
  const float dy = y2 - y1;
  const float len = std::sqrt(dx * dx + dy * dy);
  if (len <= 1e-6f)
    return;
  m_bedBoldLines.append(BoldLine{x1, y1, x2, y2, r, g, b, 1.0f});
  // Bottom view: same bolder hierarchy in LINE_BOTTOM_COLOR as two parallel
  // 1px lines offset by the quad half width.
  const float nx = -dy / len * kBoldHalfWidthMm;
  const float ny = dx / len * kBoldHalfWidthMm;
  appendBottomLine(x1 + nx, y1 + ny, x2 + nx, y2 + ny);
  appendBottomLine(x1 - nx, y1 - ny, x2 - nx, y2 - ny);
}

void PrepareSceneData::appendRectFill(float left, float top, float right, float bottom,
                                       float r, float g, float b, float a)
{
  m_bedFillVertices.append(Vertex{left, top, r, g, b, a});
  m_bedFillVertices.append(Vertex{right, top, r, g, b, a});
  m_bedFillVertices.append(Vertex{right, bottom, r, g, b, a});
  m_bedFillVertices.append(Vertex{left, top, r, g, b, a});
  m_bedFillVertices.append(Vertex{right, bottom, r, g, b, a});
  m_bedFillVertices.append(Vertex{left, bottom, r, g, b, a});
}

void PrepareSceneData::appendRectBorder(float left, float top, float right, float bottom,
                                         float r, float g, float b)
{
  appendLine(left, top, right, top, r, g, b, 0.95f);
  appendLine(right, top, right, bottom, r, g, b, 0.95f);
  appendLine(right, bottom, left, bottom, r, g, b, 0.95f);
  appendLine(left, bottom, left, top, r, g, b, 0.95f);
}

void PrepareSceneData::appendExcludeFills(float plateLeft, float plateTop, bool selected)
{
  // Upstream render_exclude_area (PartPlate.cpp:856-878): exclude polygons
  // filled over the background with selected/unselected grays. Points are
  // bed-relative; each plate offsets them by its grid position (upstream
  // set_shape PartPlate.cpp:2614 adds the plate position to every point).
  // The stream is FLAT [x,y,...]; upstream groups every 4 consecutive points
  // into one rectangle (init_exclude_bounding_box PartPlate.cpp:373-389,
  // index % 4 == 3), so we fan-triangulate each 4-point group.
  if (m_bedExcludeAreas.isEmpty())
    return;

  const float r = selected ? kExclSelR : kExclUnsel;
  const float g = selected ? kExclSelG : kExclUnsel;
  const float b = selected ? kExclSelB : kExclUnsel;
  const float a = selected ? kExclSelA : kExclUnselA;
  const float dx = plateLeft - m_bedOriginX;
  const float dy = plateTop - m_bedOriginY;

  auto coordAt = [this](int index, float &value) -> bool {
    bool ok = false;
    value = m_bedExcludeAreas.at(index).toFloat(&ok);
    return ok && std::isfinite(value);
  };
  const int rectCount = m_bedExcludeAreas.size() / 8;
  for (int rect = 0; rect < rectCount; ++rect) {
    const int base = rect * 8;
    float px[4];
    float py[4];
    bool ok = true;
    for (int p = 0; p < 4 && ok; ++p)
      ok = coordAt(base + p * 2, px[p]) && coordAt(base + p * 2 + 1, py[p]);
    if (!ok)
      continue;
    // Fan triangulation from point 0 (init_model_from_poly convex fan):
    // triangles (p0,p1,p2) and (p0,p2,p3). AXES-ROT: the stream carries
    // slic3r bed-absolute Y; scene Z negates it (dy already folds in the
    // normalized rect origin + plate offset).
    m_bedExcludeFillVertices.append(Vertex{px[0] + dx, -py[0] + dy, r, g, b, a});
    m_bedExcludeFillVertices.append(Vertex{px[1] + dx, -py[1] + dy, r, g, b, a});
    m_bedExcludeFillVertices.append(Vertex{px[2] + dx, -py[2] + dy, r, g, b, a});
    m_bedExcludeFillVertices.append(Vertex{px[0] + dx, -py[0] + dy, r, g, b, a});
    m_bedExcludeFillVertices.append(Vertex{px[2] + dx, -py[2] + dy, r, g, b, a});
    m_bedExcludeFillVertices.append(Vertex{px[3] + dx, -py[3] + dy, r, g, b, a});
  }
}

// IDEX/IQEX parallel zone fills (multi-nozzle batch B; upstream
// PartPlate::render_imex_zones, PartPlate.cpp:1325-1417 — every zone is a
// bed-local rectangle clipped to the plate). Theme palettes ported verbatim
// from upstream; the alpha values are the upstream ones (low on purpose: the
// fills cover whole quadrants and sit under the model for the session).
void PrepareSceneData::appendImexZoneFills(float plateLeft, float plateTop)
{
  if (m_imexParallelZones.isEmpty())
    return;

  struct ImexZoneTheme
  {
    float copy[4];
    float mirror[4];
    float danger[4];
    float margin[4];
  };
  // Standard (Okabe-Ito orange + sky blue).
  static constexpr ImexZoneTheme kStandard = {
      {0.337f, 0.706f, 0.914f, 0.22f},  // copy   — sky blue #56B4E9
      {0.902f, 0.624f, 0.000f, 0.22f},  // mirror — orange   #E69F00
      {0.850f, 0.100f, 0.100f, 0.40f},  // danger — red (dimmed less than fills)
      {0.300f, 0.900f, 0.200f, 0.20f},  // margin — lime green
  };
  static constexpr ImexZoneTheme kDeuteranopia = {
      {0.000f, 0.447f, 0.698f, 0.50f},  // copy   — blue #0072B2
      {0.941f, 0.894f, 0.259f, 0.50f},  // mirror — yellow #F0E442
      {0.200f, 0.100f, 0.800f, 0.65f},  // danger — blue-violet (red not visible)
      {0.800f, 0.475f, 0.655f, 0.45f},  // margin — reddish purple #CC79A7
  };
  static constexpr ImexZoneTheme kTritanopia = {
      {0.835f, 0.369f, 0.000f, 0.50f},  // copy   — vermilion #D55E00
      {0.800f, 0.475f, 0.655f, 0.50f},  // mirror — reddish purple #CC79A7
      {0.850f, 0.100f, 0.100f, 0.55f},  // danger — red (visible to tritanopes)
      {0.000f, 0.700f, 0.600f, 0.45f},  // margin — teal
  };
  static constexpr ImexZoneTheme kHighContrast = {
      {0.000f, 0.600f, 1.000f, 0.65f},  // copy   — vivid blue
      {1.000f, 0.600f, 0.000f, 0.65f},  // mirror — vivid orange
      {1.000f, 0.000f, 0.000f, 0.75f},  // danger — full red
      {0.000f, 1.000f, 0.200f, 0.60f},  // margin — bright green
  };
  const ImexZoneTheme *theme = &kStandard;
  if (m_imexVizTheme == QLatin1String("deuteranopia"))
    theme = &kDeuteranopia;
  else if (m_imexVizTheme == QLatin1String("tritanopia"))
    theme = &kTritanopia;
  else if (m_imexVizTheme == QLatin1String("high_contrast"))
    theme = &kHighContrast;

  const float dx = plateLeft - m_bedOriginX;
  const float dy = plateTop - m_bedOriginY;
  for (const QVariant &entry : m_imexParallelZones)
  {
    const QVariantMap rect = entry.toMap();
    const float x0 = rect.value(QStringLiteral("x0")).toFloat();
    const float y0 = rect.value(QStringLiteral("y0")).toFloat();
    const float x1 = rect.value(QStringLiteral("x1")).toFloat();
    const float y1 = rect.value(QStringLiteral("y1")).toFloat();
    const QString kind = rect.value(QStringLiteral("kind")).toString();
    const float *color = kind == QLatin1String("mirror")   ? theme->mirror
                         : kind == QLatin1String("collision") ? theme->danger
                         : kind == QLatin1String("margin")    ? theme->margin
                                                              : theme->copy;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
      continue;
    // Bed-local rect -> scene quad. AXES-ROT: scene Z negates slic3r bed Y
    // (dy already folds in the normalized rect origin + plate offset).
    const float sx0 = x0 + dx;
    const float sx1 = x1 + dx;
    const float sz0 = -y0 + dy;
    const float sz1 = -y1 + dy;
    m_imexZoneFillVertices.append(Vertex{sx0, sz0, color[0], color[1], color[2], color[3]});
    m_imexZoneFillVertices.append(Vertex{sx1, sz0, color[0], color[1], color[2], color[3]});
    m_imexZoneFillVertices.append(Vertex{sx1, sz1, color[0], color[1], color[2], color[3]});
    m_imexZoneFillVertices.append(Vertex{sx0, sz0, color[0], color[1], color[2], color[3]});
    m_imexZoneFillVertices.append(Vertex{sx1, sz1, color[0], color[1], color[2], color[3]});
    m_imexZoneFillVertices.append(Vertex{sx0, sz1, color[0], color[1], color[2], color[3]});
  }
}

// v2.5.3 collision volumes (B2): translucent prism faces + wireframe edges
// (upstream init_exclusion_volume_prism_model PartPlate.cpp:1559-1613 builds
// side walls + a NORMALS_UP top cap, rendered in prism_color
// {0.52, 0.52, 0.52, 0.38}, PartPlate.cpp:2381; per-nozzle ownership colors
// ride the fallback nozzle palette PartPlate.cpp:2217-2224 — OWzx carries
// them on the wireframe edges, the ground border ribbons' role). Faces stay
// grey like upstream; the payload arrives from the REAL upstream resolver
// (EditorViewModel::refreshCollisionVolumes), so the drawn volumes are the
// exact ones the engine's travel avoidance checks against. Collision volumes
// only — the legacy flat bed_exclude_area keep-out keeps its EXCLAREA fill.
// AXES-ROT: scene Z negates the payload's slic3r bed Y; heights ride the
// ModelVertex Y axis (same layout as the height-limit lines).
void PrepareSceneData::appendCollisionVolumePrisms(float plateLeft, float plateTop)
{
  if (m_collisionVolumes.isEmpty())
    return;

  // Upstream grey prism color (PartPlate.cpp:2381); edges share the hue at a
  // legible alpha.
  static constexpr float kPrismR = 0.52f, kPrismG = 0.52f, kPrismB = 0.52f;
  static constexpr float kFaceA = 0.38f, kEdgeA = 0.85f;
  // Nozzle-ownership palette verbatim from upstream (PartPlate.cpp:2217-
  // 2220): blue, red, green, purple, yellow, teal.
  static constexpr float kNozzlePalette[][3] = {
      {0.18f, 0.52f, 0.95f}, {0.95f, 0.35f, 0.22f}, {0.25f, 0.72f, 0.38f},
      {0.72f, 0.34f, 0.88f}, {0.95f, 0.68f, 0.16f}, {0.18f, 0.76f, 0.78f},
  };
  bool multiNozzle = false;
  {
    QSet<int> owners;
    for (const QVariant &entry : m_collisionVolumes)
      owners.insert(entry.toMap().value(QStringLiteral("extruder")).toInt());
    multiNozzle = owners.size() > 1;
  }

  const float dx = plateLeft - m_bedOriginX;
  const float dy = plateTop - m_bedOriginY;
  for (const QVariant &entry : m_collisionVolumes)
  {
    const QVariantMap prism = entry.toMap();
    const QVariantList points = prism.value(QStringLiteral("points")).toList();
    const double zMin = prism.value(QStringLiteral("zMin")).toDouble();
    const double zMax = prism.value(QStringLiteral("zMax")).toDouble();
    const int extruder = prism.value(QStringLiteral("extruder")).toInt();
    const int pointCount = points.size() / 2;
    if (pointCount < 3 || !(zMax > zMin))
      continue;

    auto sceneX = [dx](double px) { return float(px) + dx; };
    auto sceneZ = [dy](double py) { return float(-py) + dy; };
    auto pointX = [&points](int i) {
      return points.at(i * 2).toDouble();
    };
    auto pointY = [&points](int i) {
      return points.at(i * 2 + 1).toDouble();
    };

    // Side walls: one quad (2 triangles) per footprint edge, spanning
    // z_min..z_max (upstream side-wall loop, PartPlate.cpp:1576-1593).
    for (int i = 0; i < pointCount; ++i)
    {
      const int j = (i + 1) % pointCount;
      const float x0 = sceneX(pointX(i));
      const float z0 = sceneZ(pointY(i));
      const float x1 = sceneX(pointX(j));
      const float z1 = sceneZ(pointY(j));
      m_collisionVolumeFaces.append(ModelVertex{x0, float(zMin), z0, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{x1, float(zMin), z1, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{x1, float(zMax), z1, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{x0, float(zMin), z0, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{x1, float(zMax), z1, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{x0, float(zMax), z0, kPrismR, kPrismG, kPrismB, kFaceA});
    }

    // Top cap: convex fan from vertex 0, NORMALS_UP (upstream triangulate_
    // expolygon_2f cap, PartPlate.cpp:1596-1611; the resolver polygons are
    // CCW so the fan matches it).
    const float capX0 = sceneX(pointX(0));
    const float capZ0 = sceneZ(pointY(0));
    for (int i = 1; i + 1 < pointCount; ++i)
    {
      const int j = i + 1;
      m_collisionVolumeFaces.append(ModelVertex{capX0, float(zMax), capZ0, kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{sceneX(pointX(i)), float(zMax), sceneZ(pointY(i)), kPrismR, kPrismG, kPrismB, kFaceA});
      m_collisionVolumeFaces.append(ModelVertex{sceneX(pointX(j)), float(zMax), sceneZ(pointY(j)), kPrismR, kPrismG, kPrismB, kFaceA});
    }

    // Wireframe: bottom loop + top loop + one vertical per vertex. A single
    // owning group keeps the upstream grey; multiple owners switch to the
    // nozzle palette so the footprint ownership reads at a glance (upstream
    // carries ownership on the ground border ribbons — PartPlate.cpp:2236-
    // 2256 — the edges are OWzx's carrier for the same information).
    const float eR = multiNozzle ? kNozzlePalette[size_t(extruder) % 6][0] : kPrismR;
    const float eG = multiNozzle ? kNozzlePalette[size_t(extruder) % 6][1] : kPrismG;
    const float eB = multiNozzle ? kNozzlePalette[size_t(extruder) % 6][2] : kPrismB;
    for (int i = 0; i < pointCount; ++i)
    {
      const int j = (i + 1) % pointCount;
      const float xi = sceneX(pointX(i));
      const float zi = sceneZ(pointY(i));
      const float xj = sceneX(pointX(j));
      const float zj = sceneZ(pointY(j));
      m_collisionVolumeEdges.append(ModelVertex{xi, float(zMin), zi, eR, eG, eB, kEdgeA});
      m_collisionVolumeEdges.append(ModelVertex{xj, float(zMin), zj, eR, eG, eB, kEdgeA});
      m_collisionVolumeEdges.append(ModelVertex{xi, float(zMax), zi, eR, eG, eB, kEdgeA});
      m_collisionVolumeEdges.append(ModelVertex{xj, float(zMax), zj, eR, eG, eB, kEdgeA});
      m_collisionVolumeEdges.append(ModelVertex{xi, float(zMin), zi, eR, eG, eB, kEdgeA});
      m_collisionVolumeEdges.append(ModelVertex{xi, float(zMax), zi, eR, eG, eB, kEdgeA});
    }
  }
}

// Per-extruder printable-area outlines (pin PartPlate::calc_extruder_only_
// area / init_extruder_only_area_info, PartPlate.cpp:8956-9042: the zones
// only one extruder can reach). Upstream draws bed-texture labels for the
// two-nozzle case; the generic QT port draws each configured area's closed
// contour as a never-fade edge strip (same sink as the bed border) with a
// per-extruder palette color, for every plate. Coordinates are preset
// (slic3r) bed-relative, mapped like the exclude fills (AXES-ROT: scene
// Z negates slic3r Y; plate offset folds the grid slot in).
void PrepareSceneData::appendExtruderAreaOutlines(float plateLeft, float plateTop)
{
  if (m_extruderPrintableAreas.isEmpty())
    return;
  static constexpr float kPalette[][3] = {
      {0.20f, 0.80f, 0.90f}, // E0 cyan
      {0.95f, 0.55f, 0.20f}, // E1 orange
      {0.55f, 0.90f, 0.45f}, // E2 green
      {0.85f, 0.45f, 0.85f}, // E3 magenta
  };
  const float dx = plateLeft - m_bedOriginX;
  const float dy = plateTop - m_bedOriginY;
  for (int g = 0; g < m_extruderPrintableAreas.size(); ++g)
  {
    const QVariantList flat = m_extruderPrintableAreas.at(g).toList();
    const int pointCount = flat.size() / 2;
    if (pointCount < 3)
      continue;
    const float *color = kPalette[g % 4];
    const auto pointAt = [&flat, pointCount, dx, dy](int i, float &x, float &y) -> bool {
      bool okX = false, okY = false;
      const float px = flat.at((i % pointCount) * 2).toFloat(&okX);
      const float py = flat.at((i % pointCount) * 2 + 1).toFloat(&okY);
      if (!okX || !okY || !std::isfinite(px) || !std::isfinite(py))
        return false;
      x = px + dx;
      y = -py + dy;
      return true;
    };
    for (int i = 0; i < pointCount; ++i)
    {
      float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
      if (!pointAt(i, x0, y0) || !pointAt(i + 1, x1, y1))
        continue;
      m_extruderAreaLines.append(BoldLine{x0, y0, x1, y1, color[0], color[1], color[2], 0.95f});
    }
  }
}

// P15.7 (AXES): origin coordinate arrows on the selected plate, replacing
// the former invented green cross. Upstream Bed3D::Axes::render
// (3DBed.cpp:183-245): three stilized arrows — X (AXIS_X_COLOR), Y
// (AXIS_Y_COLOR), Z (AXIS_Z_COLOR) — with stem length 0.1x the bed size
// (3DBed.cpp:326), rooted at the plate origin at GROUND_Z (-0.04,
// 3DBed.cpp:30/325). Colors are ColorRGBA::X()/Y()/Z() = 0.75 on their
// channel (Color.hpp:143-145). Upstream world axes map to Qt scene axes as
// X->X, Y->Z (depth), Z->Y (height); each arrow is generated along the
// upstream +Z frame (GLModel.cpp:850-932 stilized_arrow) and remapped.
void PrepareSceneData::rebuildAxesGeometry()
{
  m_bedAxesVertices.clear();
  if (!m_showBed)
    return;

  const int plateCount = m_plateCount > 0 ? m_plateCount : 1;
  const bool validPlate = m_currentPlateIndex >= 0 && m_currentPlateIndex < plateCount;
  const int current = validPlate ? m_currentPlateIndex : 0;
  float offsetX = 0.0f;
  float offsetY = 0.0f;
  plateGridOffset(current, plateCount, m_bedWidth, m_bedDepth, offsetX, offsetY);
  const float left = m_bedOriginX + offsetX;
  const float top = m_bedOriginY + offsetY;
  // Bed3D::set_shape: stem length = 0.1 * bounding_volume max size
  // (3DBed.cpp:326); printable height is not tracked here, so the max uses
  // the plate footprint.
  const float stemLength = 0.1f * std::max(m_bedWidth, m_bedDepth);
  // AXES-ROT: the axes origin is slic3r (minX, minY) = the plate's scene
  // NEAR corner (max Z) under the rotation mapping — the normalized
  // m_bedOriginY is the plate's far (min-Z) edge, so the near edge adds the
  // depth back.
  const float origin[3] = {left, kAxesGroundZ, top + m_bedDepth};

  // x axis (upstream assemble_transform(origin, {0, 0.5*PI, 0}), 3DBed.cpp:232)
  const float dirX[3] = {1.0f, 0.0f, 0.0f};
  appendArrow(origin, dirX, stemLength, kAxisXR, 0.0f, 0.0f);
  // y axis (upstream {-0.5*PI, 0, 0}, 3DBed.cpp:236); slic3r +Y = scene -Z
  // under the AXES-ROT rotation mapping.
  const float dirZ[3] = {0.0f, 0.0f, -1.0f};
  appendArrow(origin, dirZ, stemLength, 0.0f, kAxisYG, 0.0f);
  // z axis (upstream identity, 3DBed.cpp:240); = Qt +Y (height).
  const float dirY[3] = {0.0f, 1.0f, 0.0f};
  appendArrow(origin, dirY, stemLength, 0.0f, 0.0f, kAxisZB);
}

// stilized_arrow port (GLModel.cpp:850-932): triangle soup generated along
// upstream +Z (tip at z = stemLength + tipHeight), rotated onto `dir`,
// remapped to Qt scene axes and translated to `origin`. Per-face normals
// are recomputed by the renderer from the winding; the lit shader is
// winding-agnostic, so the handedness of the axis remap is irrelevant.
void PrepareSceneData::appendArrow(const float origin[3], const float dir[3],
                                   float stemLength, float r, float g, float b)
{
  const int resolution = 16;
  const float tipRadius = kArrowTipRadius;
  const float tipHeight = kArrowTipLength;
  const float stemRadius = kArrowStemRadius;
  const float stemHeight = stemLength;
  const float totalHeight = tipHeight + stemHeight;

  float cosines[resolution];
  float sines[resolution];
  for (int i = 0; i < resolution; ++i) {
    const float angle = 2.0f * kPi * float(i) / float(resolution);
    cosines[i] = std::cos(angle);
    sines[i] = -std::sin(angle);
  }

  // Emit in the upstream frame; the branch below applies the upstream axis
  // rotation and the (X,Y,Z)upstream -> (X,Z,Y)qt remap in one step.
  auto emitVertex = [&](float x, float y, float z) {
    float qx, qy, qz;
    if (dir[1] > 0.5f) {
      // upstream +Z arrow (identity): (x,y,z) -> (x, z, y)
      qx = x; qy = z; qz = y;
    } else if (dir[0] > 0.5f) {
      // upstream +X arrow (rotY +90deg): (x,y,z) -> (z, y, -x) -> qt
      qx = z; qy = y; qz = -x;
    } else {
      // upstream +Y arrow (rotX -90deg): (x,y,z) -> (x, z, -y) -> qt
      // qt remap (a,b,c)->(a,c,b) puts the arrow length (upstream z) on the
      // depth axis; AXES-ROT: slic3r +Y = scene -Z, so qz negates (the
      // arrow points away from the viewer, Bed3D.cpp:236).
      qx = x; qy = -y; qz = -z;
    }
    m_bedAxesVertices.append(ModelVertex{origin[0] + qx, origin[1] + qy,
                                         origin[2] + qz, r, g, b, 1.0f});
  };

  // tip: apex (index 0) + ring (GLModel.cpp:871-881)
  const int ringBase = 1;
  {
    float vx[resolution + 1];
    float vy[resolution + 1];
    float vz[resolution + 1];
    vx[0] = 0.0f; vy[0] = 0.0f; vz[0] = totalHeight;
    for (int i = 0; i < resolution; ++i) {
      vx[ringBase + i] = tipRadius * sines[i];
      vy[ringBase + i] = tipRadius * cosines[i];
      vz[ringBase + i] = stemHeight;
    }
    for (int i = 0; i < resolution; ++i) {
      const int v3 = (i < resolution - 1) ? ringBase + i + 1 : ringBase;
      emitVertex(vx[0], vy[0], vz[0]);
      emitVertex(vx[ringBase + i], vy[ringBase + i], vz[ringBase + i]);
      emitVertex(vx[v3], vy[v3], vz[v3]);
    }
  }
  // stem side + bottom cap (GLModel.cpp:901-929). The tip cap faces into
  // the cone joint and is omitted (invisible at render scale).
  for (int i = 0; i < resolution; ++i) {
    const int j = (i < resolution - 1) ? i + 1 : 0;
    const float ax = stemRadius * sines[i], ay = stemRadius * cosines[i];
    const float bx = stemRadius * sines[j], by = stemRadius * cosines[j];
    // side quad
    emitVertex(ax, ay, stemHeight);
    emitVertex(bx, by, stemHeight);
    emitVertex(bx, by, 0.0f);
    emitVertex(ax, ay, stemHeight);
    emitVertex(bx, by, 0.0f);
    emitVertex(ax, ay, 0.0f);
    // bottom cap fan wedge
    emitVertex(0.0f, 0.0f, 0.0f);
    emitVertex(bx, by, 0.0f);
    emitVertex(ax, ay, 0.0f);
  }
}

// P15.3 (OUTOFBED): current-plate print volume in Qt scene coordinates for
// the model_lit fragment test. Mirrors GLCanvas3D.cpp:7177-7205: the
// rectangle volume is the plate bounds inflated by BuildVolume::SceneEpsilon
// (:7180), the circle volume carries center/radius+SceneEpsilon (:7188) and
// printable_height (+SceneEpsilon) (:7189).
void PrepareSceneData::updatePrintVolume()
{
  float dx, dz;
  plateGridOffset(m_currentPlateIndex, m_plateCount, m_bedWidth, m_bedDepth, dx, dz);
  const float left = m_bedOriginX + dx;
  const float top = m_bedOriginY + dz;
  if (m_bedShapeType == 1) {
    m_printVolume.type = 1;
    const float cx = left + m_bedWidth * 0.5f;
    const float cz = top + m_bedDepth * 0.5f;
    const float radius = m_bedDiameter * 0.5f + kSceneEpsilon;
    m_printVolume.xyData = QVector4D(cx, cz, radius, 0.0f);
    m_printVolume.zMin = 0.0f;
    m_printVolume.zMax = m_printableHeight > 0.0f
        ? m_printableHeight + kSceneEpsilon
        : std::numeric_limits<float>::max();
  } else {
    m_printVolume.type = 0;
    m_printVolume.xyData = QVector4D(left - kSceneEpsilon, top - kSceneEpsilon,
                                     left + m_bedWidth + kSceneEpsilon,
                                     top + m_bedDepth + kSceneEpsilon);
    m_printVolume.zMin = 0.0f;
    m_printVolume.zMax = m_printableHeight > 0.0f
        ? m_printableHeight
        : std::numeric_limits<float>::max();
  }
  // Pin gate (3DScene.cpp:1319): tint only for >1 per-extruder heights;
  // single-extruder stays flag-0 (pixel-identical upstream path). Multi-nozzle
  // batch A tightens the contract: the shader band test is
  // `extruderHeight0 < worldY < extruderHeight1`, so the flag only lights up
  // when the two heights actually DIFFER (an equal-height dual extruder keeps
  // an empty band anyway, but the task contract — and any future consumer of
  // the flag — expects 0.0), and the packed heights are ordered min->max so
  // the darkened band is always [minH, maxH] "reachable only by the taller
  // extruder" regardless of the config's extruder order.
  const float h0 = m_extruderPrintableHeights.size() > 0
      ? m_extruderPrintableHeights.at(0) : 0.0f;
  const float h1 = m_extruderPrintableHeights.size() > 1
      ? m_extruderPrintableHeights.at(1) : 0.0f;
  const bool heightsDiffer =
      h0 > 0.0f && h1 > 0.0f && std::abs(h1 - h0) > 1e-4f;
  m_printVolume.extruderHeightTint = m_extruderPrintableHeights.size() > 1
      && heightsDiffer;
  m_printVolume.extruderHeights[0] = heightsDiffer ? std::min(h0, h1) : h0;
  m_printVolume.extruderHeights[1] = heightsDiffer ? std::max(h0, h1) : h1;
}

// P15.3 (OUTOFBED): upstream GLVolumeCollection::check_outside_state
// (3DScene.cpp:1043-1171) classifies every model-part instance
// Inside / Partly / Fully outside / Below; _render_background then turns
// the viewport red when any volume is not Inside
// (GLCanvas3D.cpp:7069-7090 _is_any_volume_outside). QRhi works on the
// baked per-batch bounds, so the classification runs on the per-instance
// union bbox with volume_state_bbox semantics (BuildVolume.cpp:308-320:
// Below when max z <= -SceneEpsilon, Inside when contained, Colliding when
// intersecting, Outside otherwise). The circle variant approximates the
// convex-hull vertex test (BuildVolume::object_state, BuildVolume.cpp:291)
// with the bbox corners. Only model-part batches participate
// (shader_outside_printer_detection_enabled = is_model_part,
// 3DScene.cpp:728).
void PrepareSceneData::recomputeOutsideState()
{
  m_anyVolumeOutside = false;
  if (m_modelBatches.isEmpty())
    return;

  struct InstanceBounds
  {
    ModelBounds box;
    bool valid = false;
  };
  QHash<QPair<int, int>, InstanceBounds> instances;
  for (const ModelBatch &batch : m_modelBatches) {
    if (batch.volumeType != 0)
      continue;
    InstanceBounds &slot = instances[{batch.sourceObjectIndex, batch.instanceIndex}];
    if (!slot.valid) {
      slot.box = batch.bounds;
      slot.valid = true;
    } else {
      slot.box.minX = std::min(slot.box.minX, batch.bounds.minX);
      slot.box.minY = std::min(slot.box.minY, batch.bounds.minY);
      slot.box.minZ = std::min(slot.box.minZ, batch.bounds.minZ);
      slot.box.maxX = std::max(slot.box.maxX, batch.bounds.maxX);
      slot.box.maxY = std::max(slot.box.maxY, batch.bounds.maxY);
      slot.box.maxZ = std::max(slot.box.maxZ, batch.bounds.maxZ);
    }
  }

  // MP3 (dev plan 多盘 2026-10-20): the prepare canvas renders every
  // plate's objects, so "inside" = fully inside ANY plate's print volume
  // (upstream membership is intersect_instance against the plates;
  // unassigned instances fully in the parking slot are exempt). A
  // single-plate scene degenerates to the previous single-volume check.
  const int plateCount = m_plateCount > 0 ? m_plateCount : 1;
  struct PlateVolume
  {
    bool circle = false;
    float x0 = 0.0f, z0 = 0.0f, x1 = 0.0f, z1 = 0.0f;  // padded rect
    float cx = 0.0f, cz = 0.0f, r = 0.0f;              // padded circle
  };
  PlateVolume plates[OWzx::kMaxPlateCount];
  for (int p = 0; p < plateCount && p < OWzx::kMaxPlateCount; ++p) {
    float offX = 0.0f;
    float offY = 0.0f;
    plateGridOffset(p, plateCount, m_bedWidth, m_bedDepth, offX, offY);
    PlateVolume &vol = plates[p];
    if (m_bedShapeType == 1) {
      vol.circle = true;
      vol.cx = m_bedOriginX + offX + m_bedWidth * 0.5f;
      vol.cz = m_bedOriginY + offY + m_bedDepth * 0.5f;
      vol.r = m_bedDiameter * 0.5f + kSceneEpsilon;
    } else {
      // Same rect rebuildBedGeometry draws: z spans [origin' + offY,
      // +depth] (setBed already normalized origin' to the scene far edge).
      vol.x0 = m_bedOriginX + offX - kSceneEpsilon;
      vol.z0 = m_bedOriginY + offY - kSceneEpsilon;
      vol.x1 = m_bedOriginX + offX + m_bedWidth + kSceneEpsilon;
      vol.z1 = m_bedOriginY + offY + m_bedDepth + kSceneEpsilon;
    }
  }

  for (auto it = instances.constBegin(); it != instances.constEnd(); ++it) {
    const InstanceBounds &inst = it.value();
    // Convert scene depth back to slic3r Y before sharing the editor's
    // parking test. An absent layout must retain normal outside checks.
    if (m_instancePlates && !m_instancePlates->contains(it.key())
        && OWzx::PartPlateGridLayout::PlateDock{plateCount, m_bedWidth, m_bedDepth}
               .fullyParked(inst.box.minX, -inst.box.maxZ, inst.box.maxX, -inst.box.minZ,
                            m_bedOriginX, -m_bedOriginY - m_bedDepth))
      continue;
    // Below the print bed (volume_state_bbox first clause).
    if (inst.box.maxY <= -kSceneEpsilon) {
      m_anyVolumeOutside = true;
      break;
    }
    const bool heightOk = inst.box.maxY <= m_printVolume.zMax;
    // Inside only when contained; Colliding and Outside both count as
    // "not inside" for the error background.
    bool insideAny = false;
    for (int p = 0; p < plateCount && p < OWzx::kMaxPlateCount && !insideAny; ++p) {
      const PlateVolume &vol = plates[p];
      if (vol.circle) {
        const float cornersX[4] = {inst.box.minX, inst.box.maxX, inst.box.minX, inst.box.maxX};
        const float cornersZ[4] = {inst.box.minZ, inst.box.minZ, inst.box.maxZ, inst.box.maxZ};
        bool allInside = true;
        for (int c = 0; c < 4 && allInside; ++c) {
          const float d2 = (cornersX[c] - vol.cx) * (cornersX[c] - vol.cx)
              + (cornersZ[c] - vol.cz) * (cornersZ[c] - vol.cz);
          allInside = d2 <= vol.r * vol.r;
        }
        insideAny = allInside && heightOk;
      } else {
        insideAny = inst.box.minX >= vol.x0
            && inst.box.minZ >= vol.z0
            && inst.box.maxX <= vol.x1
            && inst.box.maxZ <= vol.z1
            && heightOk;
      }
    }
    if (!insideAny) {
      m_anyVolumeOutside = true;
      break;
    }
  }
}

// P15.5 (SINK): bed-plane contour band of one sinking batch (upstream
// GLVolume::SinkingContours::update, 3DScene.cpp:124-161): slice the batch
// triangles with the bed plane (upstream slice_mesh at 0.0, :144), build
// the 0.5mm-wide white band around the contour (expand/shrink by HalfWidth
// 0.25, :108/:145) and lift it by 0.015 against z-fighting (:150). The
// clipper polygon offsetting is approximated per slice segment with a
// perpendicular quad of the same total width; upstream unions the slice
// polygons first, so self-overlapping contours may double-draw where the
// clipper path would not.
void PrepareSceneData::appendSinkingContours(const ModelBatch &batch)
{
  SinkingContourRange range;
  range.sourceObjectIndex = batch.sourceObjectIndex;
  range.firstVertex = m_sinkingContourVertices.size();
  const bool applyWorld = m_meshVolumeLocal
      && batch.blobIndex >= 0
      && batch.blobIndex < m_batchWorldTransforms.size();
  const QMatrix4x4 batchWorld = applyWorld
      ? m_batchWorldTransforms.at(batch.blobIndex)
      : QMatrix4x4();
  const bool translateOnly = applyWorld && isTranslateOnlyMatrix(batchWorld);
  const float tx = batchWorld.constData()[12];
  const float ty = batchWorld.constData()[13];
  const float tz = batchWorld.constData()[14];

  auto processTriangle = [&](float ax, float ay, float az,
                             float bx, float by, float bz,
                             float cx, float cy, float cz) {
    if (applyWorld) {
      if (translateOnly) {
        ax += tx; ay += ty; az += tz;
        bx += tx; by += ty; bz += tz;
        cx += tx; cy += ty; cz += tz;
      } else {
        const QVector3D pa = batchWorld.map(QVector3D(ax, ay, az));
        const QVector3D pb = batchWorld.map(QVector3D(bx, by, bz));
        const QVector3D pc = batchWorld.map(QVector3D(cx, cy, cz));
        ax = pa.x(); ay = pa.y(); az = pa.z();
        bx = pb.x(); by = pb.y(); bz = pb.z();
        cx = pc.x(); cy = pc.y(); cz = pc.z();
      }
    }
    const float py[3] = {ay, by, cy};
    const float px[3] = {ax, bx, cx};
    const float pz[3] = {az, bz, cz};
    // Edge crossings with the y = 0 bed plane (2 for a real intersection).
    float sx[2];
    float sz[2];
    int crossings = 0;
    for (int e = 0; e < 3 && crossings < 2; ++e) {
      const int f = (e + 1) % 3;
      const bool eAbove = py[e] > 0.0f;
      const bool fAbove = py[f] > 0.0f;
      if (eAbove == fAbove)
        continue;
      const float t = py[e] / (py[e] - py[f]);
      sx[crossings] = px[e] + (px[f] - px[e]) * t;
      sz[crossings] = pz[e] + (pz[f] - pz[e]) * t;
      ++crossings;
    }
    if (crossings < 2)
      return;
    float dx = sx[1] - sx[0];
    float dz = sz[1] - sz[0];
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len <= 1e-6f)
      return;
    dx /= len;
    dz /= len;
    const float nx = -dz * kSinkingHalfWidth;
    const float nz = dx * kSinkingHalfWidth;
    const float y = kSinkingZLift;
    const float ax2 = sx[0] + nx, az2 = sz[0] + nz;
    const float bx2 = sx[1] + nx, bz2 = sz[1] + nz;
    const float cx2 = sx[1] - nx, cz2 = sz[1] - nz;
    const float dx2 = sx[0] - nx, dz2 = sz[0] - nz;
    m_sinkingContourVertices.append(ModelVertex{ax2, y, az2, 1.0f, 1.0f, 1.0f, 1.0f});
    m_sinkingContourVertices.append(ModelVertex{bx2, y, bz2, 1.0f, 1.0f, 1.0f, 1.0f});
    m_sinkingContourVertices.append(ModelVertex{cx2, y, cz2, 1.0f, 1.0f, 1.0f, 1.0f});
    m_sinkingContourVertices.append(ModelVertex{ax2, y, az2, 1.0f, 1.0f, 1.0f, 1.0f});
    m_sinkingContourVertices.append(ModelVertex{cx2, y, cz2, 1.0f, 1.0f, 1.0f, 1.0f});
    m_sinkingContourVertices.append(ModelVertex{dx2, y, dz2, 1.0f, 1.0f, 1.0f, 1.0f});
  };

  if (m_modelVertices.isEmpty() && m_metadataOnlySnapshot) {
    const OWzx::MeshChunk *chunk = nullptr;
    if (batch.blobIndex >= 0 && batch.blobIndex < m_metadataOnlySnapshot->batches.size()) {
      const OWzx::SceneBatchSnapshot &sb = m_metadataOnlySnapshot->batches.at(batch.blobIndex);
      if (sb.chunk && sb.sourceObjectIndex == batch.sourceObjectIndex
          && sb.volumeIndex == batch.volumeIndex && sb.instanceIndex == batch.instanceIndex)
        chunk = sb.chunk.get();
    }
    if (!chunk) {
      for (const OWzx::SceneBatchSnapshot &sb : m_metadataOnlySnapshot->batches) {
        if (sb.chunk && sb.sourceObjectIndex == batch.sourceObjectIndex
            && sb.volumeIndex == batch.volumeIndex && sb.instanceIndex == batch.instanceIndex) {
          chunk = sb.chunk.get();
          break;
        }
      }
    }
    if (chunk && !chunk->isEmpty()) {
      const float *pos = chunk->positions.data();
      const quint32 *idx = chunk->indices.data();
      const size_t icount = chunk->indices.size();
      const size_t vcount = size_t(chunk->vertexCount());
      for (size_t i = 0; i + 2 < icount; i += 3) {
        const quint32 ia = idx[i], ib = idx[i + 1], ic = idx[i + 2];
        if (size_t(ia) >= vcount || size_t(ib) >= vcount || size_t(ic) >= vcount)
          continue;
        processTriangle(pos[size_t(ia) * 3 + 0], pos[size_t(ia) * 3 + 1], pos[size_t(ia) * 3 + 2],
                        pos[size_t(ib) * 3 + 0], pos[size_t(ib) * 3 + 1], pos[size_t(ib) * 3 + 2],
                        pos[size_t(ic) * 3 + 0], pos[size_t(ic) * 3 + 1], pos[size_t(ic) * 3 + 2]);
      }
    }
  } else {
    // FIX-5M: triangle source follows the resident format (indexed v3 walks the
    // shared corner stream, legacy soup walks consecutive vertex runs).
    forEachBatchTriangle(batch, processTriangle);
  }
  range.vertexCount = m_sinkingContourVertices.size() - range.firstVertex;
  if (range.vertexCount > 0)
    m_sinkingContourRanges.append(range);
}

void PrepareSceneData::rebuildHeightLimitGeometry()
{
  // Upstream calc_height_limit (PartPlate.cpp:512-561) rendered by
  // render_height_limit (:914): for each bed-shape corner a vertical from
  // the ground to extruder_clearance_height_to_rod plus a horizontal ring
  // at that height (BOTTOM color), then verticals rod->lid plus a ring at
  // the lid height (TOP color). Drawn only for ByObject plates; the active
  // flag carries that gate from the viewmodel.
  m_bedLimitVertices.clear();
  if (!m_showBed || !m_heightLimitActive || m_heightToRod <= 0.0f)
    return;

  const int plateCount = m_plateCount > 0 ? m_plateCount : 1;

  auto appendVertical = [](QList<ModelVertex> &vertices,
                           float x, float depth, float z0, float z1,
                           float r, float g, float b) {
    vertices.append(ModelVertex{x, z0, depth, r, g, b, 1.0f});
    vertices.append(ModelVertex{x, z1, depth, r, g, b, 1.0f});
  };
  auto appendRing = [&](float left, float top, float right, float bottom,
                        float height, float r, float g, float b) {
    QList<QPair<float, float>> corners{
        {left, top}, {right, top}, {right, bottom}, {left, bottom}};
    for (int i = 0; i < corners.size(); ++i) {
      const auto &a = corners.at(i);
      const auto &bEnd = corners.at((i + 1) % corners.size());
      m_bedLimitVertices.append(ModelVertex{a.first, height, a.second, r, g, b, 1.0f});
      m_bedLimitVertices.append(ModelVertex{bEnd.first, height, bEnd.second, r, g, b, 1.0f});
    }
  };

  for (int i = 0; i < plateCount; ++i) {
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    plateGridOffset(i, plateCount, m_bedWidth, m_bedDepth, offsetX, offsetY);
    const float left = m_bedOriginX + offsetX;
    const float top = m_bedOriginY + offsetY;
    const float right = left + m_bedWidth;
    const float bottom = top + m_bedDepth;

    QList<QPair<float, float>> corners{
        {left, top}, {right, top}, {right, bottom}, {left, bottom}};
    for (const auto &corner : corners) {
      appendVertical(m_bedLimitVertices, corner.first, corner.second,
                     kLimitGroundZ, m_heightToRod,
                     kLimitBottomR, kLimitBottomG, kLimitBottomB);
      if (m_heightToLid > m_heightToRod) {
        appendVertical(m_bedLimitVertices, corner.first, corner.second,
                       m_heightToRod, m_heightToLid,
                       kLimitTopR, kLimitTopG, kLimitTopB);
      }
    }
    appendRing(left, top, right, bottom, m_heightToRod,
               kLimitBottomR, kLimitBottomG, kLimitBottomB);
    if (m_heightToLid > m_heightToRod) {
      appendRing(left, top, right, bottom, m_heightToLid,
                 kLimitTopR, kLimitTopG, kLimitTopB);
    }
  }
}
