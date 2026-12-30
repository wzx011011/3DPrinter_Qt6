#include <QtTest>

#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/MeshLodBuilder.h"
#include <meshoptimizer.h>
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"
#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/TexturePreviewRenderData.h"  // B5-B preview payload/bus
#include "core/rendering/BedSurfaceLayout.h"
#include "core/rendering/SmoothNormals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
  void appendInt32(QByteArray &bytes, qint32 value)
  {
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
  }

  void appendFloat(QByteArray &bytes, float value)
  {
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
  }

  void appendTriangle(QByteArray &bytes,
                      int objectId,
                      const QList<float> &vertices)
  {
    appendInt32(bytes, objectId);
    appendInt32(bytes, 1);
    for (float value : vertices)
      appendFloat(bytes, value);
  }

  QByteArray packedMeshWithBatches(const QList<int> &objectIds,
                                   const QList<QList<float>> &triangles)
  {
    QByteArray bytes;
    appendInt32(bytes, objectIds.size());
    for (int i = 0; i < objectIds.size(); ++i)
      appendTriangle(bytes, objectIds.at(i), triangles.at(i));

    appendFloat(bytes, -10.0f);
    appendFloat(bytes, -20.0f);
    appendFloat(bytes, -30.0f);
    appendFloat(bytes, 40.0f);
    appendFloat(bytes, 50.0f);
    appendFloat(bytes, 60.0f);
    return bytes;
  }

  // S3 (2026-10-14): decomposed blob v2 (magic 'MDS2') -- volume-LOCAL
  // vertices + world bbox trailer at production time. Mirrors
  // ProjectService::meshDataDecomposed's layout.
  constexpr qint32 kMeshBlobMagicV2 = 0x3244534D;

  QByteArray packedDecomposedMesh(const QList<int> &objectIds,
                                  const QList<QList<float>> &triangles)
  {
    QByteArray bytes;
    appendInt32(bytes, kMeshBlobMagicV2);
    appendInt32(bytes, objectIds.size());
    for (int i = 0; i < objectIds.size(); ++i)
      appendTriangle(bytes, objectIds.at(i), triangles.at(i));

    appendFloat(bytes, -10.0f);
    appendFloat(bytes, -20.0f);
    appendFloat(bytes, -30.0f);
    appendFloat(bytes, 40.0f);
    appendFloat(bytes, 50.0f);
    appendFloat(bytes, 60.0f);
    return bytes;
  }

  // FIX-5M: indexed blob v3 (magic 'MDS3') -- per batch
  // [objectId][vertexCount][indexCount][xyz * vertexCount][uint32 * indexCount].
  // vertices packs xyz triples; indices packs corner triples.
  constexpr qint32 kMeshBlobMagicV3 = 0x3353444D;

  QByteArray packedIndexedMesh(const QList<int> &objectIds,
                               const QList<QList<float>> &vertexBlocks,
                               const QList<QList<quint32>> &indexBlocks)
  {
    QByteArray bytes;
    appendInt32(bytes, kMeshBlobMagicV3);
    appendInt32(bytes, objectIds.size());
    for (int i = 0; i < objectIds.size(); ++i) {
      appendInt32(bytes, objectIds.at(i));
      appendInt32(bytes, qint32(vertexBlocks.at(i).size() / 3));
      appendInt32(bytes, qint32(indexBlocks.at(i).size()));
      for (float value : vertexBlocks.at(i))
        appendFloat(bytes, value);
      for (quint32 corner : indexBlocks.at(i)) {
        bytes.append(reinterpret_cast<const char *>(&corner), sizeof(corner));
      }
    }
    appendFloat(bytes, -10.0f);
    appendFloat(bytes, -20.0f);
    appendFloat(bytes, -30.0f);
    appendFloat(bytes, 40.0f);
    appendFloat(bytes, 50.0f);
    appendFloat(bytes, 60.0f);
    return bytes;
  }
}

class PrepareSceneDataTests final : public QObject
{
  Q_OBJECT

private slots:
  void bedGeometryUsesDimensionsAndGridIntervals();
  // v5.16: upstream PartPlateList multi-plate grid + select/unselect colors.
  void bedGridRendersEveryPlateWithSelectionColors();
  void plateCountChangeArmsBedTextureAndModelChannels();
  void threePlateFillVerticesSpanAllPlateOffsets();
  void dirtyFlagsAreConsumedOnlyOnRequest();
  void activePlateContextDoesNotLeakInactiveObjects();
  void plateContextDirtyFlagsOnlyChangeOnPlateDifferences();
  void invalidBedDimensionsDoNotGenerateUnboundedBuffers();
  void modelBatchesParsePackedMeshWithSourceIndices();
  // FIX-5M: indexed blob v3 parse locks (shared verts + corner indices +
  // mirrored compose winding + BVH dereference; fail-loud corner guard).
  void indexedMeshV3ParsesSharedVerticesAndIndices();
  void indexedMeshV3RejectsOutOfRangeCorners();
  // FIX5M-B3 step 0: volume-local parse contract (composeWorld=false).
  // Vertices stay in the VOLUME frame; world data (bounds, contours,
  // channel semantics) is derived, never baked into the stream.
  void volumeLocalParseKeepsVolumeFrameVertices();
  void volumeLocalParseAccumulatesWorldModelBounds();
  void volumeLocalSetInstanceTransformsUpdatesDerivedStateOnly();
  void filteredActiveObjectSetInstanceTransformsUsesBlobIndex();
  void volumeLocalContourWalkTransformsThroughBatchMatrix();
  // O1 (TINT): per-batch pick (palette) + ghost (extruder tint) color
  // channels -- the renderer draws the model VB with uniform per-batch
  // tints instead of building recolored vertex duplicates.
  void batchTintChannelsCoverEveryBatch();
  void batchTintChannelsSurviveSoupExpansion();
  // O2 (REGION UPLOAD): per-batch geometry revisions keyed by (object,
  // volume) identity -- an edit re-encodes the whole plate blob, but only
  // the edited batch's bytes change, so only its revision may bump and the
  // renderer re-uploads only that batch's byte range.
  void batchRevisionsInheritOnSameGeometryReparse();
  void batchRevisionBumpsOnlyForEditedBatch();
  void batchRevisionBumpsOnColorChange();
  void batchRevisionFollowsIdentityAcrossReorder();
  // P15.1/15.2 (COLOR): upstream volume coloring lock.
  void modelColorsFollowUpstreamVolumeSemantics();
  // v2.5.3 precise seam: the six modifier subtypes render the upstream
  // GLVolume translucent colors (3DScene.cpp:204-209), never model-part
  // semantics.
  void preciseSeamVolumeTintsMatchUpstreamColors();
  void modelBatchesRejectMalformedPayloads();
  void modelBatchesRejectMisalignedIdentityMetadata();
  void currentPlateFootprintClassifiesRectangleAndCircle();
  void activePlateFilteringKeepsOnlyCurrentPlateSources();
  void emptyActivePlateDoesNotFallbackToAllModelBatches();
  void selectionAndHoverDoNotDirtyModelGeometry();
  // v5.16 (EXCLAREA): upstream render_exclude_area fill per plate.
  void bedExcludeAreasFillPerPlateWithUpstreamColors();
  // Multi-nozzle batch B: IDEX/IQEX parallel zone fills — per-kind theme
  // palettes + per-plate offsets (upstream render_imex_zones), theme switch,
  // and an empty payload (primary mode) renders nothing.
  void imexZoneFillsFollowKindThemeAndPlateOffsets();
  // v2.5.3 collision volumes (B2): translucent prism faces + wireframe
  // edges — upstream prism grey, per-nozzle ownership palette with multiple
  // owners, exact z_min..z_max heights, per-plate grid offsets, zero
  // vertices for an empty payload or a degenerate (zMax <= zMin) volume.
  void collisionVolumePrismsFollowModesHeightsAndPlateOffsets();
  // B5-B: texture-displacement preview surface extraction -- Shaded draws
  // the whole displaced soup (GL chain applied, weight per painted corner),
  // UVCheck draws painted triangles only, Off/PaintMask draw nothing, and
  // the std140 PreviewBlock matches the uniform contract.
  void texturePreviewExtractionFollowsModesAndTransforms();
  void extruderAreaOutlinesAndHeightTintFollowPinGates();
  // v5.16 (HTLIMIT): upstream calc_height_limit rings + verticals.
  void heightLimitVerticesFollowUpstreamPalette();
  // v5.16 (BEDBOTTOM): below-horizon grid in LINE_BOTTOM_COLOR.
  void bedBottomLineGridUsesUpstreamBottomColor();
  // P15.8 (BOLDGRID): every-5th grid line quads (PartPlate.cpp:909-911).
  void bolderGridQuadsFollowEveryFifthLine();
  // P15.6 (CIRCLEBED): circular plate fan fill + circle-clipped grid.
  void roundBedBuildsFanFillWithClippedGrid();
  // P15.3 (OUTOFBED): print volume uniforms + error-background state
  // (gouraud.fs:154-171 data, GLCanvas3D.cpp:7069-7097).
  void printVolumeUniformAndErrorBackgroundState();
  // MP3: multi-plate outside classification against any plate.
  void multiPlateOutsideStateClassifiesAgainstAnyPlate();
  // P15.5 (SINK): bed-plane contour bands of sinking batches
  // (3DScene.cpp:108-161).
  void sinkingContoursSliceSinkingBatchesAtBedPlane();
  // Q2 (PLATEICONS-WIP): permanent upload-gate + hover-gate cases. The
  // renderer's uploadPlateIcons delegates to the pure seams, so these lock
  // the protocols without a GPU: one cacheKey = one atlas upload, and hover
  // refreshes key on the TARGET (empty->empty is a no-op). S2: the upload
  // GATE itself is the DirtyPlateIconAtlas/DirtyPlateIconQuads registry
  // bits (armed from the documented thread-handoff latches); the seams stay
  // the content-key layer underneath.
  void plateIconAtlasUploadGateSkipsUnchangedCacheKey();
  void plateIconHoverGateKeysOnTargetNotHitFlag();
  // Q3 (CAP-GATE): permanent cap upload-gate case. synchronize() arms the
  // DirtyPreviewCap registry channel only through the pure seam
  // PrepareSceneData::previewCapUploadArmed, so the moveEnd change
  // detection actually gates the rebuildPreviewCap span scan: an unchanged
  // moveEnd never re-arms, a change arms exactly once, and the first-frame
  // / resetPreviewGpuState paths (GPU-side cap dropped) still arm.
  void previewCapUploadGateArmsOnRealChangeOnly();
  // S2 (2026-10-14): the single upload registry — routing, seeding and the
  // masked settle are the permanent contracts behind render()'s single rule.
  void uploadRegistryRoutingFollowsCanvasAndPayload();
  void seedMaskArmsEveryRoutableChannelForFirstFrame();
  void maskedClearKeepsFailedChannelsPending();
  // S3 (2026-10-14): decomposed blob v2 + per-batch instance transform
  // channel. These lock the parse/compose contract and the transform-only
  // cheap path (recompose-changed-batches + generation bump + registry arm)
  // without a GPU.
  void decomposedBlobRequiresCoveringTransformChannel();
  void decomposedBlobComposesInstanceTransformsAtParse();
  void decomposedBlobMirrorMatrixFlipsTriangleWindingAtCompose();
  void setInstanceTransformsRecomposesChangedBatchesAndBumpsGeneration();
  void setInstanceTransformsComposesAgainstPreviousChannelOnly();
  void legacyBlobIgnoresInstanceTransformChannel();
  // ── Batch 4B: crease-aware smooth vertex normals ──
  void smoothNormalsCubeKeepsCrispCorners();
  void smoothNormalsCylinderSmoothsSidesNotRim();
  void smoothNormalsAllOutputsUnitLength();
  void smoothNormalsNonManifoldEdgeSplitsEveryFace();
  void smoothNormalsDegenerateFacePreservesManifoldPair();
  void smoothNormalsHighValencePointContactKeepsPatches();
  void meshChunkCreateProducesNormalsAndConsistentIndices();
  void lod1PreservesSlitBorderNormalsAndCurvature();
  void meshChunkCreateClearsDataOnInvalidIndices();
  // ── Batch 4B: multi-plate bed texture + cached bed model ──
  void bedTextureQuadsCoverEveryPlateOrigin();
  void bedModelBakeKeySurvivesPlateSwitchAndRebakesOnLayoutChange();
  void bedModelBakeCoversEveryPlateWithoutReparse();
};

// v5.16 (EXCLAREA): one rectangle polygon must fan-fill on every plate with
// the upstream selected/unselected grays, offset by each plate's grid stride
// (upstream set_shape adds the plate position to every exclude point).
void PrepareSceneDataTests::bedExcludeAreasFillPerPlateWithUpstreamColors()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 2, {});
  scene.takeDirtyFlags();
  const qsizetype baseFillCount = scene.bedFillVertices().size();

  // Flat point stream (upstream coPoints): one rectangle = 8 coords.
  QVariantList excludeFlat{10.0, 10.0, 50.0, 10.0, 50.0, 40.0, 10.0, 40.0};
  scene.setBedExcludeAreas(excludeFlat);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  QCOMPARE(scene.bedExcludeAreas().size(), 8);

  // Exclude fills live in dedicated translucent bedExcludeFillVertices(),
  // separate from opaque bedFillVertices().
  QCOMPARE(scene.bedFillVertices().size(), baseFillCount);
  QCOMPARE(scene.bedExcludeFillVertices().size(), 12);

  const float strideX = 220.0f * 1.2f;
  auto findExcludeVertex = [&scene](float x, float y, float r, float g, float b, float a) {
    for (const auto &v : scene.bedExcludeFillVertices()) {
      if (qFuzzyCompare(v.x, x) && qFuzzyCompare(v.y, y)
          && qFuzzyCompare(v.r, r) && qFuzzyCompare(v.g, g)
          && qFuzzyCompare(v.b, b) && qFuzzyCompare(v.a, a))
        return true;
    }
    return false;
  };
  // Plate 0 is selected: upstream PartPlate::render_exclude_area selected RGBA.
  // AXES-ROT: scene Z negates the exclude stream's slic3r Y.
  QVERIFY(findExcludeVertex(10.0f, -10.0f, 0.90f, 0.86f, 0.82f, 0.70f));
  // Plate 1 sits at stride X and uses the unselected translucent gray.
  QVERIFY(findExcludeVertex(10.0f + strideX, -10.0f, 0.60f, 0.60f, 0.60f, 0.30f));

  // Circular beds also emit exclude fills without early-returning before them.
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 1, 220.0f);
  QCOMPARE(scene.bedExcludeFillVertices().size(), 12);
  QVERIFY(findExcludeVertex(10.0f, -10.0f, 0.90f, 0.86f, 0.82f, 0.70f));

  // Malformed payloads are ignored: odd coordinate count and an incomplete
  // rectangle group (< 8 coords) never reach the fill buffer.
  scene.setBedExcludeAreas(QVariantList{1.0, 2.0, 3.0, 4.0, 5.0});
  QCOMPARE(scene.bedExcludeFillVertices().size(), 0);
}

// Multi-nozzle batch B: the IDEX/IQEX parallel zone rects draw per plate with
// the upstream render_imex_zones standard palette (copy sky-blue / mirror
// orange / collision red / margin lime), the imex_viz_theme key switches the
// palette, and an empty payload (primary mode / non-IMEX printers) renders
// nothing — the single-carriage bed stays untouched.
void PrepareSceneDataTests::imexZoneFillsFollowKindThemeAndPlateOffsets()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 2, {});
  scene.takeDirtyFlags();
  const qsizetype baseFillCount = scene.bedFillVertices().size();

  // Primary mode: EditorViewModel passes an empty list — no zone vertices,
  // no bed-buffer dirtying.
  scene.setImexParallelZones(QVariantList{}, QStringLiteral("standard"));
  QCOMPARE(scene.imexZoneFillVertices().size(), 0);
  QCOMPARE(scene.bedFillVertices().size(), baseFillCount);

  // One copy strip (x 100..200 full height) + one collision strip
  // (x 70..100 full height): 2 rects x 6 vertices, on every plate.
  auto rect = [](float x0, float y0, float x1, float y1, const char *kind) {
    return QVariantMap{{QStringLiteral("x0"), x0}, {QStringLiteral("y0"), y0},
                       {QStringLiteral("x1"), x1}, {QStringLiteral("y1"), y1},
                       {QStringLiteral("kind"), QString::fromLatin1(kind)}};
  };
  const QVariantList zones = {
      rect(100.0f, 0.0f, 200.0f, 200.0f, "copy"),
      rect(70.0f, 0.0f, 100.0f, 200.0f, "collision"),
  };
  scene.setImexParallelZones(zones, QStringLiteral("standard"));
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  QCOMPARE(scene.imexZoneFillVertices().size(), 24);

  const float strideX = 220.0f * 1.2f;
  auto hasVertex = [&scene](float x, float y, float r, float g, float b, float a) {
    for (const auto &v : scene.imexZoneFillVertices()) {
      if (qFuzzyCompare(v.x, x) && qFuzzyCompare(v.y, y)
          && qFuzzyCompare(v.r, r) && qFuzzyCompare(v.g, g)
          && qFuzzyCompare(v.b, b) && qFuzzyCompare(v.a, a))
        return true;
    }
    return false;
  };
  // Standard theme (PartPlate.cpp:1344-1351): copy sky blue #56B4E9 @0.22,
  // collision red @0.40. AXES-ROT: scene Z negates the bed-local Y.
  QVERIFY(hasVertex(100.0f, 0.0f, 0.337f, 0.706f, 0.914f, 0.22f));
  QVERIFY(hasVertex(200.0f + strideX, -200.0f, 0.337f, 0.706f, 0.914f, 0.22f));
  QVERIFY(hasVertex(70.0f + strideX, 0.0f, 0.850f, 0.100f, 0.100f, 0.40f));

  // The deuteranopia theme swaps the palette (upstream k_deuteranopia).
  scene.setImexParallelZones(zones, QStringLiteral("deuteranopia"));
  QCOMPARE(scene.imexZoneFillVertices().size(), 24);
  QVERIFY(hasVertex(100.0f, 0.0f, 0.000f, 0.447f, 0.698f, 0.50f));

  // Clearing the zones (plate back on primary) empties the stream again.
  scene.setImexParallelZones(QVariantList{}, QStringLiteral("standard"));
  QCOMPARE(scene.imexZoneFillVertices().size(), 0);
}

// v2.5.3 collision volumes (B2): the resolved prism payload renders as
// translucent grey faces (upstream prism_color PartPlate.cpp:2381) plus
// wireframe edges that switch to the upstream per-nozzle palette once the
// payload carries more than one owning nozzle (PartPlate.cpp:2217-2224).
// Heights ride the ModelVertex Y axis verbatim (z_min..z_max mm); every
// plate repeats the prisms at its grid stride; an empty payload — or a
// degenerate zMax <= zMin entry — renders nothing.
void PrepareSceneDataTests::collisionVolumePrismsFollowModesHeightsAndPlateOffsets()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 2, {});
  scene.takeDirtyFlags();

  // Empty payload (no collision volumes configured): zero vertices, and the
  // setter stays a no-op on repeat calls (diff guard).
  scene.setCollisionVolumes(QVariantList{});
  QCOMPARE(scene.collisionVolumeFaces().size(), 0);
  QCOMPARE(scene.collisionVolumeEdges().size(), 0);
  scene.setCollisionVolumes(QVariantList{});
  QCOMPARE((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed), 0u);

  // Shared mode (single owning extruder): one 100x100 rectangle prism,
  // z 10..30. Faces = 4 side quads (24 verts) + top fan (6) = 30 per volume
  // per plate; edges = 4 x (bottom+top+vertical) = 24 per volume per plate;
  // 2 plates double both.
  auto volume = [](QVariantList points, double zMin, double zMax, int extruder) {
    return QVariantMap{{QStringLiteral("points"), points},
                       {QStringLiteral("zMin"), zMin},
                       {QStringLiteral("zMax"), zMax},
                       {QStringLiteral("extruder"), extruder}};
  };
  const QVariantList sharedPayload = {volume(
      QVariantList{100.0, 100.0, 150.0, 100.0, 150.0, 150.0, 100.0, 150.0}, 10.0, 30.0, 0)};
  scene.setCollisionVolumes(sharedPayload);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  QCOMPARE(scene.collisionVolumeFaces().size(), 60);
  QCOMPARE(scene.collisionVolumeEdges().size(), 48);

  const float strideX = 220.0f * 1.2f;
  auto hasFace = [&scene](float x, float y, float z, float r, float g, float b, float a) {
    for (const auto &v : scene.collisionVolumeFaces()) {
      if (qFuzzyCompare(v.x, x) && qFuzzyCompare(v.y, y) && qFuzzyCompare(v.z, z)
          && qFuzzyCompare(v.r, r) && qFuzzyCompare(v.g, g)
          && qFuzzyCompare(v.b, b) && qFuzzyCompare(v.a, a))
        return true;
    }
    return false;
  };
  auto hasEdge = [&scene](float x, float y, float z, float r, float g, float b) {
    for (const auto &v : scene.collisionVolumeEdges()) {
      if (qFuzzyCompare(v.x, x) && qFuzzyCompare(v.y, y) && qFuzzyCompare(v.z, z)
          && qFuzzyCompare(v.r, r) && qFuzzyCompare(v.g, g) && qFuzzyCompare(v.b, b))
        return true;
    }
    return false;
  };
  // Upstream grey prism faces at alpha 0.38; AXES-ROT: scene Z negates the
  // payload's bed Y (100 -> -100). zMin wall vertex + top cap vertices.
  QVERIFY(hasFace(100.0f, 10.0f, -100.0f, 0.52f, 0.52f, 0.52f, 0.38f));
  QVERIFY(hasFace(150.0f, 30.0f, -100.0f, 0.52f, 0.52f, 0.52f, 0.38f));
  QVERIFY(hasFace(100.0f + strideX, 30.0f, -150.0f, 0.52f, 0.52f, 0.52f, 0.38f));
  // Edges: grey in the single-owner case, at both heights and both plates.
  QVERIFY(hasEdge(100.0f, 10.0f, -100.0f, 0.52f, 0.52f, 0.52f));
  QVERIFY(hasEdge(100.0f, 30.0f, -100.0f, 0.52f, 0.52f, 0.52f));
  QVERIFY(hasEdge(150.0f + strideX, 10.0f, -150.0f, 0.52f, 0.52f, 0.52f));

  // Per-extruder mode with two owners: edges switch to the upstream nozzle
  // palette (E0 blue 0.18/0.52/0.95, E1 red 0.95/0.35/0.22) while the faces
  // stay grey; the second volume's own z span carries through verbatim.
  const QVariantList perExtruderPayload = {
      volume(QVariantList{100.0, 100.0, 150.0, 100.0, 150.0, 150.0, 100.0, 150.0}, 10.0, 30.0, 0),
      volume(QVariantList{160.0, 100.0, 190.0, 100.0, 190.0, 140.0, 160.0, 140.0}, 40.0, 80.0, 1)};
  scene.setCollisionVolumes(perExtruderPayload);
  QCOMPARE(scene.collisionVolumeFaces().size(), 120);
  QCOMPARE(scene.collisionVolumeEdges().size(), 96);
  QVERIFY(hasEdge(100.0f, 10.0f, -100.0f, 0.18f, 0.52f, 0.95f));
  QVERIFY(hasEdge(160.0f, 40.0f, -100.0f, 0.95f, 0.35f, 0.22f));
  QVERIFY(hasEdge(190.0f + strideX, 80.0f, -140.0f, 0.95f, 0.35f, 0.22f));
  QVERIFY(hasFace(160.0f, 80.0f, -140.0f, 0.52f, 0.52f, 0.52f, 0.38f));

  // Degenerate entries (fewer than 3 points / zMax <= zMin) render nothing.
  scene.setCollisionVolumes(QVariantList{
      volume(QVariantList{100.0, 100.0, 150.0, 100.0}, 10.0, 30.0, 0),
      volume(QVariantList{100.0, 100.0, 150.0, 100.0, 150.0, 150.0, 100.0, 150.0}, 30.0, 30.0, 0)});
  QCOMPARE(scene.collisionVolumeFaces().size(), 0);
  QCOMPARE(scene.collisionVolumeEdges().size(), 0);
  // Clearing empties the streams again.
  scene.setCollisionVolumes(QVariantList{});
  QCOMPARE(scene.collisionVolumeFaces().size(), 0);
  QCOMPARE(scene.collisionVolumeEdges().size(), 0);
}

// Per-extruder printable areas/heights (pin PartPlate extruder-only areas +
// 3DScene.cpp:1318 height tint gate): each configured area draws a closed
// palette-colored contour into the never-fade bed edge strip set on every
// plate; the tint flag activates only with >1 positive heights and clears
// back to the single-extruder inert state.
void PrepareSceneDataTests::extruderAreaOutlinesAndHeightTintFollowPinGates()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 2, {});
  scene.takeDirtyFlags();
  const qsizetype baseEdges = scene.extruderAreaLines().size();
  QVERIFY(!scene.printVolume().extruderHeightTint);

  scene.setExtruderPrintableAreas(QVariantList{
      QVariantList{0.0, 0.0, 120.0, 0.0, 120.0, 220.0, 0.0, 220.0},
      QVariantList{80.0, 0.0, 220.0, 0.0, 220.0, 220.0, 80.0, 220.0}});
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  // 2 plates x 2 areas x 4 closed-contour edges.
  QCOMPARE(scene.extruderAreaLines().size(), baseEdges + 16);

  const float strideX = 220.0f * 1.2f;
  auto hasEdge = [&scene](float x0, float y0, float x1, float y1, float r, float g, float b) {
    for (const auto &line : scene.extruderAreaLines()) {
      if (qFuzzyCompare(line.x0, x0) && qFuzzyCompare(line.y0, y0)
          && qFuzzyCompare(line.x1, x1) && qFuzzyCompare(line.y1, y1)
          && qFuzzyCompare(line.r, r) && qFuzzyCompare(line.g, g)
          && qFuzzyCompare(line.b, b))
        return true;
    }
    return false;
  };
  // AXES-ROT: scene Z negates preset Y. E0 cyan on plate 0, E1 orange.
  QVERIFY(hasEdge(0.0f, 0.0f, 120.0f, 0.0f, 0.20f, 0.80f, 0.90f));
  QVERIFY(hasEdge(80.0f, -220.0f, 80.0f, 0.0f, 0.95f, 0.55f, 0.20f));
  // Plate 1 repeats both contours at its grid stride.
  QVERIFY(hasEdge(strideX, 0.0f, strideX + 120.0f, 0.0f, 0.20f, 0.80f, 0.90f));

  // Height tint: single height stays inert (pin size()>1 gate).
  scene.setExtruderPrintableHeights(QVector<float>{100.0f});
  QVERIFY(!scene.printVolume().extruderHeightTint);
  scene.setExtruderPrintableHeights(QVector<float>{40.0f, 100.0f});
  QVERIFY(scene.printVolume().extruderHeightTint);
  QVERIFY(qFuzzyCompare(scene.printVolume().extruderHeights[0], 40.0f));
  QVERIFY(qFuzzyCompare(scene.printVolume().extruderHeights[1], 100.0f));
  // Clearing back to one height restores the inert single-extruder state.
  scene.setExtruderPrintableHeights(QVector<float>{100.0f});
  QVERIFY(!scene.printVolume().extruderHeightTint);

  // Multi-nozzle batch A task contract: EQUAL per-extruder heights keep the
  // flag at the inert value (the [minH, maxH] band is empty anyway, but the
  // CameraBlock contract wants flag 0.0), and a REVERSED config order still
  // shades the same band — the packed heights are ordered min->max so the
  // shader's `height0 < worldY < height1` test covers [40, 100] regardless of
  // which extruder is taller.
  scene.setExtruderPrintableHeights(QVector<float>{250.0f, 250.0f});
  QVERIFY(!scene.printVolume().extruderHeightTint);
  scene.setExtruderPrintableHeights(QVector<float>{100.0f, 40.0f});
  QVERIFY(scene.printVolume().extruderHeightTint);
  QVERIFY(qFuzzyCompare(scene.printVolume().extruderHeights[0], 40.0f));
  QVERIFY(qFuzzyCompare(scene.printVolume().extruderHeights[1], 100.0f));
  scene.setExtruderPrintableHeights(QVector<float>{});

  // Malformed groups (<3 points) are skipped, valid ones still drawn.
  scene.setExtruderPrintableAreas(QVariantList{QVariantList{1.0, 2.0},
                                               QVariantList{0.0, 0.0, 10.0, 0.0, 10.0, 10.0}});
  QCOMPARE(scene.extruderAreaLines().size(), baseEdges + 6);
}

// v5.16 (HTLIMIT): active limits draw ground->rod verticals + rod ring in the
// BOTTOM color and rod->lid verticals + lid ring in the TOP color per plate;
// inactive or zero-height requests stay empty.
void PrepareSceneDataTests::heightLimitVerticesFollowUpstreamPalette()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.takeDirtyFlags();

  scene.setHeightLimit(true, 140.0f, 250.0f);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  // Per plate: 4 corner verticals (ground->rod) + rod ring (4 edges) +
  // 4 corner verticals (rod->lid) + lid ring = 8+8+8+8 line vertices.
  QCOMPARE(scene.bedLimitVertices().size(), qsizetype(32));

  auto hasLineAtHeight = [&scene](float height, float r, float g, float b) {
    for (const auto &v : scene.bedLimitVertices()) {
      if (qFuzzyCompare(v.y, height) && qFuzzyCompare(v.r, r)
          && qFuzzyCompare(v.g, g) && qFuzzyCompare(v.b, b))
        return true;
    }
    return false;
  };
  QVERIFY(hasLineAtHeight(140.0f, 0.4f, 0.4f, 1.0f));
  QVERIFY(hasLineAtHeight(250.0f, 0.6f, 0.6f, 1.0f));

  // Inactive gate clears the geometry (upstream HEIGHT_LIMIT_NONE).
  scene.takeDirtyFlags();
  scene.setHeightLimit(false, 140.0f, 250.0f);
  QVERIFY(scene.bedLimitVertices().isEmpty());
}

void PrepareSceneDataTests::bedGeometryUsesDimensionsAndGridIntervals()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);

  QVERIFY(scene.bedFillVertices().size() >= 6);
  QVERIFY(scene.bedLineVertices().size() > 0);
  QCOMPARE(scene.fineGridSpacingMm(), 10.0f);
  QCOMPARE(scene.coarseGridSpacingMm(), 50.0f);
  // v3 (BOLDGRID): the 1px line set keeps only the border; the grid rides
  // the strip records, so the combined count dominates the fill fan.
  QVERIFY(scene.bedLineVertices().size() + scene.bedFineLines().size()
          > scene.bedFillVertices().size());
}

void PrepareSceneDataTests::dirtyFlagsAreConsumedOnlyOnRequest()
{
  PrepareSceneData scene;
  const quint32 initialFlags = scene.peekDirtyFlags();
  QVERIFY((initialFlags & PrepareSceneData::DirtyBed) != 0);
  QVERIFY((initialFlags & PrepareSceneData::DirtyGpu) != 0);
  QCOMPARE(scene.peekDirtyFlags(), initialFlags);
  QCOMPARE(scene.takeDirtyFlags(), initialFlags);
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));

  scene.setBed(200.0f, 210.0f, 5.0f, 6.0f, 0, 200.0f);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyBed) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) != 0);
  scene.takeDirtyFlags();
  scene.setBed(200.0f, 210.0f, 5.0f, 6.0f, 0, 200.0f);
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));
}

void PrepareSceneDataTests::activePlateContextDoesNotLeakInactiveObjects()
{
  PrepareSceneData scene;
  scene.takeDirtyFlags();

  scene.setPlateContext(1, 3, QList<int>{2, 5});
  QCOMPARE(scene.currentPlateIndex(), 1);
  QCOMPARE(scene.plateCount(), 3);
  QCOMPARE(scene.activeObjectIndices(), (QList<int>{2, 5}));
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyPlate) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) != 0);

  scene.takeDirtyFlags();
  scene.setPlateContext(1, 3, QList<int>{2, 5});
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));

  scene.setPlateContext(4, 3, QList<int>{0, 1, 2, 3});
  QCOMPARE(scene.currentPlateIndex(), -1);
  QCOMPARE(scene.plateCount(), 3);
  QVERIFY(scene.activeObjectIndices().isEmpty());
}

void PrepareSceneDataTests::plateContextDirtyFlagsOnlyChangeOnPlateDifferences()
{
  PrepareSceneData scene;
  scene.takeDirtyFlags();

  scene.setPlateContext(0, 2, QList<int>{1});
  quint32 dirtyFlags = scene.peekDirtyFlags();
  QVERIFY((dirtyFlags & PrepareSceneData::DirtyPlate) != 0);
  QVERIFY((dirtyFlags & PrepareSceneData::DirtyGpu) != 0);

  scene.takeDirtyFlags();
  scene.setPlateContext(0, 2, QList<int>{1});
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));

  scene.setPlateContext(1, 2, QList<int>{3, 4});
  dirtyFlags = scene.peekDirtyFlags();
  QVERIFY((dirtyFlags & PrepareSceneData::DirtyPlate) != 0);
  QVERIFY((dirtyFlags & PrepareSceneData::DirtyGpu) != 0);
  QCOMPARE(scene.currentPlateIndex(), 1);
  QCOMPARE(scene.activeObjectIndices(), (QList<int>{3, 4}));
}

void PrepareSceneDataTests::invalidBedDimensionsDoNotGenerateUnboundedBuffers()
{
  PrepareSceneData scene;
  scene.setBed(1000000.0f, -5.0f, 0.0f, 0.0f, 0, 1000000.0f);

  // P15.8 (BOLDGRID): the bolder lines are strip records and (v3) the fine
  // grid left the 1px set, so the clamped bed must keep every line bound
  // (2000mm clamped bed -> ~200 fine lines of which ~40 are bolder records).
  QVERIFY(scene.bedFillVertices().size() <= 1000);
  QVERIFY(scene.bedLineVertices().size() < 2000);
  QVERIFY(scene.bedFineLines().size() < 500);
  QVERIFY(scene.bedWidth() <= 2000.0f);
  QVERIFY(scene.bedDepth() <= 2000.0f);
}

void PrepareSceneDataTests::modelBatchesParsePackedMeshWithSourceIndices()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{101, 202},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 20.0f, 0.0f},
          QList<float>{30.0f, 0.0f, 0.0f, 40.0f, 0.0f, 0.0f, 30.0f, 20.0f, 10.0f}});

  scene.setModelMeshData(mesh, QList<int>{4, 7}, QList<int>{4, 7});

  QCOMPARE(scene.modelVertices().size(), 6);
  QCOMPARE(scene.modelBatches().size(), 2);
  QCOMPARE(scene.modelBatches().at(0).renderObjectId, 101);
  QCOMPARE(scene.modelBatches().at(0).sourceObjectIndex, 4);
  QCOMPARE(scene.modelBatches().at(0).firstVertex, 0);
  QCOMPARE(scene.modelBatches().at(0).vertexCount, 3);
  QCOMPARE(scene.modelBatches().at(1).renderObjectId, 202);
  QCOMPARE(scene.modelBatches().at(1).sourceObjectIndex, 7);
  QCOMPARE(scene.modelBatches().at(1).firstVertex, 3);
  QCOMPARE(scene.modelBatches().at(1).vertexCount, 3);
  QVERIFY(scene.hasModelBounds());
  QCOMPARE(scene.modelBounds().minX, 0.0f);
  QCOMPARE(scene.modelBounds().minY, 0.0f);
  QCOMPARE(scene.modelBounds().minZ, 0.0f);
  QCOMPARE(scene.modelBounds().maxX, 40.0f);
  QCOMPARE(scene.modelBounds().maxY, 20.0f);
  QCOMPARE(scene.modelBounds().maxZ, 10.0f);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) != 0);
}

void PrepareSceneDataTests::modelBatchesRejectMalformedPayloads()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  QByteArray truncated;
  appendInt32(truncated, 1);
  appendInt32(truncated, 123);
  appendInt32(truncated, 2);
  appendFloat(truncated, 1.0f);

  scene.setModelMeshData(truncated, QList<int>{0}, QList<int>{0});
  QVERIFY(scene.modelVertices().isEmpty());
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(!scene.hasModelBounds());
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);

  scene.clearDirtyFlags();
  const QByteArray valid = packedMeshWithBatches(
      QList<int>{11},
      QList<QList<float>>{QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}});
  scene.setModelMeshData(valid, QList<int>{0, 1}, QList<int>{0});
  QVERIFY(scene.modelVertices().isEmpty());
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(!scene.hasModelBounds());
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);
}

void PrepareSceneDataTests::modelBatchesRejectMisalignedIdentityMetadata()
{
  PrepareSceneData scene;
  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{10},
      QList<QList<float>>{QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}});
  scene.setModelMeshData(mesh, QList<int>{1}, QList<int>{0, 1},
                         QList<int>{0}, QList<int>{1});
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(scene.modelVertices().isEmpty());
}

void PrepareSceneDataTests::currentPlateFootprintClassifiesRectangleAndCircle()
{
  PrepareSceneData scene;
  scene.setPlateContext(0, 1, QList<int>{});
  scene.setBed(200.0f, 100.0f, 10.0f, 20.0f, 0, 100.0f);
  // AXES-ROT: containsCurrentPlatePoint takes SCENE (x, z); scene Z negates
  // the slic3r Y argument of setBed (rect z in [-120, -20]).
  QVERIFY(scene.containsCurrentPlatePoint(10.0f, -20.0f));
  QVERIFY(scene.containsCurrentPlatePoint(210.0f, -120.0f));
  QVERIFY(!scene.containsCurrentPlatePoint(211.0f, -120.0f));

  scene.setBed(100.0f, 100.0f, 0.0f, 0.0f, 1, 100.0f);
  QVERIFY(scene.containsCurrentPlatePoint(50.0f, -50.0f));
  QVERIFY(!scene.containsCurrentPlatePoint(0.0f, 0.0f));
  scene.setPlateContext(4, 6, {});
  QVERIFY(scene.containsCurrentPlatePoint(170.f, 70.f));
  QVERIFY(!scene.containsCurrentPlatePoint(50.f, -50.f));
  QVERIFY(!scene.containsCurrentPlatePoint(120.f, 20.f));
  QCOMPARE(scene.printVolume().xyData.x(), 170.f);
  QCOMPARE(scene.printVolume().xyData.y(), 70.f);

  scene.setBed(200.f, 100.f, 10.f, 20.f, 0, 100.f);
  QVERIFY(scene.containsCurrentPlatePoint(250.f, 0.f));
  QVERIFY(scene.containsCurrentPlatePoint(450.f, 100.f));
  QVERIFY(!scene.containsCurrentPlatePoint(10.f, -20.f));
  const auto &rect = scene.printVolume().xyData;
  QVERIFY(std::abs(rect.x() - 250.f) < 0.001f && std::abs(rect.y()) < 0.001f);
  QVERIFY(std::abs(rect.z() - 450.f) < 0.001f && std::abs(rect.w() - 100.f) < 0.001f);
  scene.setBedExcludeAreas({10.f, 20.f, 20.f, 20.f, 20.f, 30.f, 10.f, 30.f});
  const auto &exclusions = scene.bedExcludeFillVertices();
  QCOMPARE(exclusions.size(), 36);
  QCOMPARE(exclusions[4 * 6].x, 250.f);
  QCOMPARE(exclusions[4 * 6].y, 100.f);
  const auto badge = PrepareSceneData::plateIndexBadgeRect(4, 6, 200.f, 100.f, 10.f, -120.f);
  QVERIFY(badge.x0 > 450.f && badge.z1 < 100.f && badge.z0 > 90.f);

  scene.setPlateContext(2, 1, QList<int>{});
  QVERIFY(!scene.containsCurrentPlatePoint(50.0f, -50.0f));
}

void PrepareSceneDataTests::activePlateFilteringKeepsOnlyCurrentPlateSources()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{10, 20, 30},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
          QList<float>{5.0f, 0.0f, 0.0f, 6.0f, 0.0f, 0.0f, 5.0f, 1.0f, 0.0f},
          QList<float>{9.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 9.0f, 1.0f, 0.0f}});

  scene.setModelMeshData(mesh, QList<int>{0, 1, 2}, QList<int>{1});

  QCOMPARE(scene.modelBatches().size(), 1);
  QCOMPARE(scene.modelVertices().size(), 3);
  QCOMPARE(scene.modelBatches().first().renderObjectId, 20);
  QCOMPARE(scene.modelBatches().first().sourceObjectIndex, 1);
  QVERIFY(scene.hasModelBounds());
  QCOMPARE(scene.modelBounds().minX, 5.0f);
  QCOMPARE(scene.modelBounds().maxX, 6.0f);
}

void PrepareSceneDataTests::emptyActivePlateDoesNotFallbackToAllModelBatches()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{10, 20},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
          QList<float>{5.0f, 0.0f, 0.0f, 6.0f, 0.0f, 0.0f, 5.0f, 1.0f, 0.0f}});

  scene.setModelMeshData(mesh, QList<int>{0, 1}, QList<int>{});

  QVERIFY(scene.modelVertices().isEmpty());
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(!scene.hasModelBounds());
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);
}

void PrepareSceneDataTests::selectionAndHoverDoNotDirtyModelGeometry()
{
  PrepareSceneData scene;
  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{10},
      QList<QList<float>>{QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}});
  scene.setModelMeshData(mesh, QList<int>{5}, QList<int>{5});
  scene.clearDirtyFlags();

  scene.setSelectedSourceObjectIndex(5);
  QCOMPARE(scene.selectedSourceObjectIndex(), 5);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtySelection) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) == 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) == 0);

  scene.takeDirtyFlags();
  scene.setHoveredSourceObjectIndex(5);
  QCOMPARE(scene.hoveredSourceObjectIndex(), 5);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtySelection) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) == 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) == 0);

  scene.takeDirtyFlags();
  scene.setHoveredSourceObjectIndex(5);
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));
}



// v5.16: upstream renders every plate in a ceil(sqrt(n))-column grid with
// stride = bed size * 1.2 (PartPlate.hpp:38, PartPlate.cpp:53). The
// selected plate uses SELECT_COLOR (0.2666/0.2784/0.2784), the others
// UNSELECT_DARK_COLOR (0.384/0.384/0.412) — PartPlate.cpp:77-79.
void PrepareSceneDataTests::bedGridRendersEveryPlateWithSelectionColors()
{
  QCOMPARE(PrepareSceneData::computePlateColumns(1), 1);
  QCOMPARE(PrepareSceneData::computePlateColumns(4), 2);
  QCOMPARE(PrepareSceneData::computePlateColumns(5), 3);
  QCOMPARE(PrepareSceneData::computePlateColumns(36), 6);

  PrepareSceneData scene;
  scene.setBed(200.0f, 200.0f, 0.0f, 0.0f, 0, 200.0f);
  scene.setShowBed(true);
  scene.setPlateContext(1, 2, QList<int>{0});

  // Two plates -> two 6-vertex fills.
  QCOMPARE(scene.bedFillVertices().size(), 12);

  bool hasSelected = false;
  bool hasUnselected = false;
  for (const auto &v : scene.bedFillVertices()) {
    if (v.r == 0.2666f && v.g == 0.2784f && v.b == 0.2784f)
      hasSelected = true;
    if (v.r == 0.384f && v.g == 0.384f && v.b == 0.412f)
      hasUnselected = true;
  }
  QVERIFY2(hasSelected, "selected plate fill must use upstream SELECT_COLOR");
  QVERIFY2(hasUnselected, "unselected plate fill must use upstream UNSELECT_DARK_COLOR");

  // Second plate sits one stride (bed width * 1.2) to the right.
  const float strideX = 200.0f * 1.2f;
  bool foundAtStride = false;
  for (const auto &v : scene.bedFillVertices()) {
    if (v.x >= strideX - 0.5f && v.x <= strideX + 200.5f)
      foundAtStride = true;
  }
  QVERIFY2(foundAtStride, "plate 2 must be laid out one stride right of plate 1");
}

void PrepareSceneDataTests::plateCountChangeArmsBedTextureAndModelChannels()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setShowBed(true);
  scene.setPlateContext(0, 1, QList<int>{});
  scene.takeDirtyFlags();

  // Adding plates must re-arm the per-plate texture quads and the baked bed
  // model; otherwise uploadBedTextureQuad/uploadBedModelMesh keep the stale
  // single-plate geometry and new plates render blank/clipped.
  scene.setPlateContext(0, 3, QList<int>{});
  const quint32 dirty = scene.takeDirtyFlags();
  QVERIFY2((dirty & PrepareSceneData::DirtyBed) != 0, "plate count change must dirty bed");
  QVERIFY2((dirty & PrepareSceneData::DirtyBedTexture) != 0,
           "plate count change must rebuild per-plate texture quads");
  QVERIFY2((dirty & PrepareSceneData::DirtyBedModel) != 0,
           "plate count change must re-bake the bed model for all plates");
  QCOMPARE(scene.plateCount(), 3);

  // A mere plate switch (count unchanged) must NOT re-arm both heavy channels.
  scene.takeDirtyFlags();
  scene.setPlateContext(1, 3, QList<int>{});
  const quint32 switchDirty = scene.takeDirtyFlags();
  QVERIFY((switchDirty & PrepareSceneData::DirtyPlate) != 0);
  QVERIFY((switchDirty & PrepareSceneData::DirtyBedTexture) == 0);
  QVERIFY((switchDirty & PrepareSceneData::DirtyBedModel) == 0);
}

void PrepareSceneDataTests::threePlateFillVerticesSpanAllPlateOffsets()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setShowBed(true);
  scene.setPlateContext(0, 1, QList<int>{});
  QCOMPARE(scene.bedFillVertices().size(), 6);

  scene.setPlateContext(0, 3, QList<int>{});
  QCOMPARE(scene.plateCount(), 3);
  const auto fill = scene.bedFillVertices();
  QCOMPARE(fill.size(), 18); // 6 verts per plate * 3 plates

  // setBed normalizes originY to -(originY + depth) under the AXES-ROT
  // slic3r->scene mapping, so plate 0's fill starts at scene Y = -220.
  const float normalizedOriginY = -220.0f;
  for (int plate = 0; plate < 3; ++plate) {
    // Independent of the renderer: slic3r plate 2 has origin (0, -264).
    const float offsetX = plate == 1 ? 264.f : 0.f;
    const float expectedTop = normalizedOriginY + (plate == 2 ? 264.f : 0.f);
    float minX = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float minY = std::numeric_limits<float>::max();
    float maxY = std::numeric_limits<float>::lowest();
    for (int i = plate * 6; i < (plate + 1) * 6; ++i) {
      minX = std::min(minX, fill[i].x);
      maxX = std::max(maxX, fill[i].x);
      minY = std::min(minY, fill[i].y);
      maxY = std::max(maxY, fill[i].y);
    }
    QVERIFY2(std::abs(minX - offsetX) < 0.01f,
             qPrintable(QStringLiteral("plate %1 fill X start %2 != grid offset %3")
                            .arg(plate).arg(minX).arg(offsetX)));
    QVERIFY2(std::abs(maxX - (offsetX + 220.0f)) < 0.01f,
             "each plate fill must span a full bed width");
    QVERIFY2(std::abs(minY - expectedTop) < 0.01f,
             qPrintable(QStringLiteral("plate %1 fill Y start %2 != %3")
                            .arg(plate).arg(minY).arg(expectedTop)));
    QVERIFY2(std::abs(maxY - (expectedTop + 220.0f)) < 0.01f,
             "plate fill Y end must match the plate top + bed depth");
  }

  // All three plates occupy distinct grid cells (two in the first row, one
  // in the second), so their fill quads cannot all share one origin.
  QVERIFY(fill[0].x != fill[6].x || fill[0].y != fill[6].y);
  QVERIFY(fill[0].x != fill[12].x || fill[0].y != fill[12].y);
}

// v5.16 (BEDBOTTOM): upstream PartPlate::render keeps ONLY render_grid alive
// when viewed from below, in LINE_BOTTOM_COLOR {0.8, 0.8, 0.8, 0.4}
// (PartPlate.cpp:85, render_grid(true)). The bottom line buffer must hold
// the same fine grid as the top buffer but exclude the border and origin
// axes (both live in render_background upstream, gated by `if (!bottom)`).
// P15.8 (BOLDGRID): the every-5th-line bolder set renders from below too --
// each bold line contributes two parallel 1px twin lines in the same bottom
// color (upstream render_grid draws m_gridlines_bolder in both passes).
void PrepareSceneDataTests::bedBottomLineGridUsesUpstreamBottomColor()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 1, {});

  const auto &bottom = scene.bedBottomLineVertices();
  QVERIFY2(bottom.size() > 0, "below-horizon grid must exist");

  // 220mm bed, 10mm spacing: 21 vertical + 21 horizontal lines; 4 of each
  // are bold (distance 50/100/150/200 from the plate edge). Non-bold lines
  // emit one plain line (2 verts), bold ones two twin lines (4 verts).
  // x: 17*2 + 4*4 = 50, y: 21*2 + 4*4 = 58 -> 108 vertices.
  QCOMPARE(bottom.size(), qsizetype(108));

  for (const auto &v : bottom) {
    QVERIFY2(qFuzzyCompare(v.r, 0.8f) && qFuzzyCompare(v.g, 0.8f)
                 && qFuzzyCompare(v.b, 0.8f) && qFuzzyCompare(v.a, 0.4f),
             "every below-horizon grid vertex must use LINE_BOTTOM_COLOR");
  }

  // Border (0.95 alpha) never leaks into the bottom set; with the invented
  // green origin cross removed by P15.7 there is no axes color either.
  for (const auto &v : bottom) {
    QVERIFY2(!qFuzzyCompare(v.a, 0.95f), "plate border must stay top-view only");
  }
}


// P15.1/15.2 (COLOR): locks the upstream model coloring semantics --
// color_from_model_volume (3DScene.cpp:306-334) for the special volume
// types, update_colors_by_extruder (:1184-1235) filament colors for parts
// with the extruder index clamped to 0, UNPRINTABLE_COLOR, and
// adjust_color_for_rendering (black lift / fully-transparent fix).
void PrepareSceneDataTests::modelColorsFollowUpstreamVolumeSemantics()
{
  const float kTri[9] = {0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f};
  const QList<float> triangle{kTri, kTri + 9};
  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{1, 2, 3, 4, 5, 6, 7},
      QList<QList<float>>{triangle, triangle, triangle, triangle,
                          triangle, triangle, triangle});
  // Batches: 0=part extruder2, 1=part extruder out-of-range (clamp to 1),
  // 2=negative, 3=modifier, 4=blocker, 5=enforcer, 6=unprintable part.
  const QList<int> types{0, 0, 1, 2, 3, 4, 0};
  const QList<int> extruders{2, 99, 1, 1, 1, 1, 1};
  const QList<int> printable{1, 1, 1, 1, 1, 1, 0};
  // Filament colors: extruder1 = near-black (0.05), extruder2 = red.
  const QList<QVector4D> colors{
      QVector4D(0.05f, 0.05f, 0.05f, 1.0f),
      QVector4D(1.0f, 0.0f, 0.0f, 1.0f),
  };

  PrepareSceneData scene;
  scene.setModelMeshData(mesh, QList<int>{0, 1, 2, 3, 4, 5, 6},
                         QList<int>{0, 1, 2, 3, 4, 5, 6},
                         QList<int>{0, 1, 2, 3, 4, 5, 6},
                         QList<int>{0, 1, 2, 3, 4, 5, 6},
                         types, extruders, printable, colors);

  const auto &batches = scene.modelBatches();
  QCOMPARE(batches.size(), 7);
  // Part with extruder 2 -> filament color 2 (red), opaque.
  QCOMPARE(batches.at(0).translucent, false);
  QCOMPARE(batches.at(0).firstVertex, 0);
  QCOMPARE(scene.modelVertices().at(0).r, 1.0f);
  QCOMPARE(scene.modelVertices().at(0).g, 0.0f);
  QCOMPARE(scene.modelVertices().at(0).b, 0.0f);
  QCOMPARE(scene.modelVertices().at(0).a, 1.0f);
  // Out-of-range extruder clamps to color 0; near-black lifts to 0.2
  // (adjust_color_for_rendering).
  QCOMPARE(scene.modelVertices().at(3).r, 0.2f);
  QCOMPARE(scene.modelVertices().at(3).g, 0.2f);
  QCOMPARE(scene.modelVertices().at(3).b, 0.2f);
  // Negative volume: (0.3,0.3,0.3,0.4), translucent pass.
  QCOMPARE(batches.at(2).translucent, true);
  QCOMPARE(scene.modelVertices().at(6).r, 0.3f);
  QCOMPARE(scene.modelVertices().at(6).a, 0.4f);
  // Modifier: (1,1,0,0.6).
  QCOMPARE(batches.at(3).translucent, true);
  QCOMPARE(scene.modelVertices().at(9).g, 1.0f);
  QCOMPARE(scene.modelVertices().at(9).b, 0.0f);
  QCOMPARE(scene.modelVertices().at(9).a, 0.6f);
  // Blocker: (1,0.3,0.3,0.4). Enforcer: (0.3,0.3,1,0.4).
  QCOMPARE(scene.modelVertices().at(12).r, 1.0f);
  QCOMPARE(scene.modelVertices().at(12).a, 0.4f);
  QCOMPARE(scene.modelVertices().at(15).b, 1.0f);
  QCOMPARE(scene.modelVertices().at(15).a, 0.4f);
  // Unprintable part: (0,0,0,0.5) -> adjust lifts to 0.2 gray @0.5.
  QCOMPARE(batches.at(6).translucent, true);
  QCOMPARE(scene.modelVertices().at(18).r, 0.2f);
  QCOMPARE(scene.modelVertices().at(18).g, 0.2f);
  QCOMPARE(scene.modelVertices().at(18).a, 0.5f);

  // Without render channels (the picking scene form) the neutral fallback
  // keeps every batch opaque.
  PrepareSceneData neutral;
  neutral.setModelMeshData(mesh, QList<int>{0, 1, 2, 3, 4, 5, 6},
                           QList<int>{0, 1, 2, 3, 4, 5, 6},
                           QList<int>{0, 1, 2, 3, 4, 5, 6},
                           QList<int>{0, 1, 2, 3, 4, 5, 6});
  QCOMPARE(neutral.modelVertices().at(0).r, 0.8f);
  QCOMPARE(neutral.modelVertices().at(0).a, 1.0f);
  QCOMPARE(neutral.modelBatches().at(0).translucent, false);
}

// P15.8 (BOLDGRID): upstream calc_gridlines bolds every 5th grid line
// (PartPlate.cpp:483/496) and render_grid draws the bolder set a second time
// as a constant ~2px screen-space strip (PartPlate.cpp:909-911). The QRhi
// transport stores one record per bolder line (the renderer's bold_line
// pipeline does the screen-space expansion); X bold lines leave the fine set
// v2.5.3 precise seam (upstream GLVolume colors, 3DScene.cpp:204-209):
// strong Center/Left/Right warm oranges, weak Enforced green / Blocked red /
// Neutral gray, all translucent @0.6 alpha and pairwise distinct -- never
// the model-part filament path.
void PrepareSceneDataTests::preciseSeamVolumeTintsMatchUpstreamColors()
{
  const float kTri[9] = {0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f};
  const QList<float> triangle{kTri, kTri + 9};
  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{101, 102, 103, 104, 105, 106},
      QList<QList<float>>{triangle, triangle, triangle, triangle,
                          triangle, triangle});
  // Raw engine enum ints 5..10 (Model.hpp:362-375).
  const QList<int> types{5, 6, 7, 8, 9, 10};

  PrepareSceneData scene;
  scene.setModelMeshData(mesh, QList<int>{0, 1, 2, 3, 4, 5},
                         QList<int>{0, 1, 2, 3, 4, 5},
                         QList<int>{0, 1, 2, 3, 4, 5},
                         QList<int>{0, 1, 2, 3, 4, 5},
                         types, QList<int>(), QList<int>(), QList<QVector4D>());

  const auto &batches = scene.modelBatches();
  QCOMPARE(batches.size(), 6);
  struct Expected { float r, g, b, a; };
  const Expected expected[6] = {
      {1.0f, 0.627f, 0.082f, 0.6f},   // PRECISE_SEAM_CENTER (FFA015 orange)
      {1.0f, 0.753f, 0.0f, 0.6f},     // PRECISE_SEAM_LEFT (FFC000 golden)
      {1.0f, 0.514f, 0.0f, 0.6f},     // PRECISE_SEAM_RIGHT (FF8300 dark orange)
      {0.412f, 0.820f, 0.412f, 0.6f}, // PRECISE_SEAM_ENFORCED (69D169 green)
      {0.820f, 0.412f, 0.412f, 0.6f}, // PRECISE_SEAM_BLOCKED (D16969 red)
      {0.655f, 0.655f, 0.655f, 0.6f}, // PRECISE_SEAM_NEUTRAL (A7A7A7 gray)
  };
  for (int i = 0; i < 6; ++i) {
    QCOMPARE(batches.at(i).volumeType, types.at(i));
    QCOMPARE(batches.at(i).translucent, true);
    const auto &v = scene.modelVertices().at(i * 3);
    QVERIFY2(qFuzzyCompare(v.r, expected[i].r) && qFuzzyCompare(v.g, expected[i].g)
                 && qFuzzyCompare(v.b, expected[i].b) && qFuzzyCompare(v.a, expected[i].a),
             qPrintable(QStringLiteral("subtype %1 tint %2,%3,%4,%5 != upstream %6,%7,%8,%9")
                            .arg(types.at(i)).arg(v.r).arg(v.g).arg(v.b).arg(v.a)
                            .arg(expected[i].r).arg(expected[i].g).arg(expected[i].b)
                            .arg(expected[i].a)));
  }
  // Pairwise distinct (a shape-only modifier must never read as another).
  for (int i = 0; i < 6; ++i)
    for (int j = i + 1; j < 6; ++j)
      QVERIFY2(!(qFuzzyCompare(expected[i].r, expected[j].r)
                 && qFuzzyCompare(expected[i].g, expected[j].g)
                 && qFuzzyCompare(expected[i].b, expected[j].b)),
               qPrintable(QStringLiteral("subtypes %1 and %2 share a tint")
                              .arg(types.at(i)).arg(types.at(j))));
}

// P15.8 (BOLDGRID): upstream calc_gridlines bolds every 5th grid line
// (PartPlate.cpp:483/496) and render_grid draws the bolder set a second time
// as a constant ~2px screen-space strip (PartPlate.cpp:909-911). The QRhi
// transport stores one record per bolder line (the renderer's bold_line
// pipeline does the screen-space expansion); X bold lines leave the fine set
// (exclusive) while Y bold lines stay in it too (PartPlate.cpp:478-500).
void PrepareSceneDataTests::bolderGridQuadsFollowEveryFifthLine()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 1, {});

  const auto &bold = scene.bedBoldLines();
  // 4 bold x-lines (x = 50/100/150/200) + 4 bold y-lines, one record each.
  QCOMPARE(bold.size(), qsizetype(8));

  // Every bold line uses the selected-plate line color and is opaque.
  for (const auto &v : bold) {
    QVERIFY2(qFuzzyCompare(v.r, 0.5294f) && qFuzzyCompare(v.g, 0.5451f)
                 && qFuzzyCompare(v.b, 0.5333f) && qFuzzyCompare(v.a, 1.0f),
             "bolder grid must use LINE_TOP_SEL_COLOR");
  }

  // Bold x line sits at x=50 spanning the bed depth; AXES-ROT negates the
  // scene y, so the depth axis runs -220..0 (slic3r y=0 edge at scene z=0).
  bool foundBoldX50 = false;
  for (const auto &v : bold) {
    if (qFuzzyCompare(v.x0, 50.0f) && qFuzzyCompare(v.x1, 50.0f)
        && qFuzzyCompare(v.y0, -220.0f) && qFuzzyCompare(v.y1, 0.0f))
      foundBoldX50 = true;
  }
  QVERIFY2(foundBoldX50, "bolder x line expected at x = 50 (5th grid line)");

  // X bold lines are exclusive to the bolder set: no fine line at x = 50,
  // while the fine x = 10 line stays; Y bold lines remain in the fine set
  // too (upstream y-loop pushes every line into axes_lines). v3: fine grid
  // lines are BoldLine records in bedFineLines (60% alpha); the 1px
  // bedLineVertices keep only the border.
  auto fineHasX = [&scene](float x) {
    for (const auto &v : scene.bedFineLines()) {
      if (qFuzzyCompare(v.x0, x) && qFuzzyCompare(v.x1, x))
        return true;
    }
    return false;
  };
  auto fineHasY = [&scene](float y) {
    for (const auto &v : scene.bedFineLines()) {
      if (qFuzzyCompare(v.y0, y) && qFuzzyCompare(v.y1, y))
        return true;
    }
    return false;
  };
  QVERIFY2(!fineHasX(50.0f), "x bold line must not duplicate in the fine set");
  QVERIFY2(fineHasX(10.0f), "x = 10 stays a fine line");
  // AXES-ROT: y grid lines land on negated scene Z.
  QVERIFY2(fineHasY(-50.0f), "y bold line stays in the fine set (inclusive y rule)");
  // Fine grid records carry 60% alpha; the bolder set stays opaque.
  for (const auto &v : scene.bedFineLines()) {
    QVERIFY2(qFuzzyCompare(v.a, 0.6f), "fine grid strips ride at 60% alpha");
    break;
  }
}

// P15.6 (CIRCLEBED): circular plates fan-fill the boundary polygon and clip
// the straight grid lines to the circle (upstream init_model_from_poly +
// calc_gridlines intersection_pl, PartPlate.cpp:504-515).
void PrepareSceneDataTests::roundBedBuildsFanFillWithClippedGrid()
{
  PrepareSceneData scene;
  scene.setBed(200.0f, 200.0f, 0.0f, 0.0f, 1, 200.0f);
  scene.setPlateContext(0, 1, {});

  const auto &fill = scene.bedFillVertices();
  // 48-segment boundary polygon -> 48 fan triangles = 144 fill vertices.
  QCOMPARE(fill.size(), qsizetype(48 * 3));

  const float cx = 100.0f;
  const float cz = -100.0f;  // AXES-ROT: scene Z negates slic3r Y.
  const float radius = 100.0f;
  bool hasCenterVertex = false;
  for (const auto &v : fill) {
    const float dx = v.x - cx;
    const float dz = v.y - cz;
    QVERIFY2(dx * dx + dz * dz <= radius * radius + 0.5f,
             "circular fill fan must stay inside the bed circle");
    if (qFuzzyCompare(v.x, cx) && qFuzzyCompare(v.y, cz))
      hasCenterVertex = true;
  }
  QVERIFY2(hasCenterVertex, "fan fill must originate at the circle center");

  // Selected-plate fill color on the fan.
  QVERIFY2(fill.at(0).r == 0.2666f && fill.at(0).g == 0.2784f,
           "circle fill must use the selected plate color");

  // Grid chords exist and stay inside the circle; the bolder set is present
  // (every 5th line) and the boundary chords close the contour. v3: the fine
  // chords are strip records; the 1px set keeps only the boundary contour.
  QVERIFY2(scene.bedLineVertices().size() > 0, "circle border contour must exist");
  QVERIFY2(scene.bedBoldLines().size() > 0, "circle bolder grid must exist");
  QVERIFY2(scene.bedFineLines().size() > 0, "circle fine grid must exist");
  for (const auto &v : scene.bedFineLines()) {
    const float dx = v.x0 - cx;
    const float dz = v.y0 - cz;
    QVERIFY2(dx * dx + dz * dz <= (radius + 1.0f) * (radius + 1.0f),
             "circle grid chords must be clipped to the bed circle");
  }

  // The print volume follows the circle branch (P15.3 shader data).
  QCOMPARE(scene.printVolume().type, 1);
  QVERIFY(qFuzzyCompare(scene.printVolume().xyData.x(), cx));
  QVERIFY(qFuzzyCompare(scene.printVolume().xyData.y(), cz));
  QVERIFY(qFuzzyCompare(scene.printVolume().xyData.z(), radius + 1e-4f));
}

// P15.3 (OUTOFBED): the print volume uniforms mirror GLCanvas3D.cpp:7177-7205
// (plate bounds inflated by BuildVolume::SceneEpsilon) and the error
// background state mirrors check_outside_state/_is_any_volume_outside
// (3DScene.cpp:1043-1171, GLCanvas3D.cpp:7069-7097).
void PrepareSceneDataTests::printVolumeUniformAndErrorBackgroundState()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 1, {});

  const auto &pv = scene.printVolume();
  QCOMPARE(pv.type, 0);
  // Rectangle inflated by SceneEpsilon = 1e-4 (GLCanvas3D.cpp:7180).
  // AXES-ROT: scene Z negates slic3r Y — the rect spans [-220-eps, +eps].
  QVERIFY(qFuzzyCompare(pv.xyData.x(), -1e-4f));
  QVERIFY(qFuzzyCompare(pv.xyData.y(), -220.0f - 1e-4f));
  QVERIFY(qFuzzyCompare(pv.xyData.z(), 220.0f + 1e-4f));
  QVERIFY(qFuzzyCompare(pv.xyData.w(), 1e-4f));
  QCOMPARE(pv.zMin, 0.0f);
  // Printable height is not yet plumbed from the viewmodel: unbounded top.
  QVERIFY(pv.zMax > 1e30f);

  auto triangleAt = [](float x0, float z0, float x1, float z1) {
    return QList<float>{x0, 0.0f, z0, x1, 0.0f, z0, x0, 10.0f, z1};
  };

  // Fully inside object -> no error background.
  // AXES-ROT: the packed triangle vertices are SCENE coords; the bed rect
  // spans z in [-220, 0], so the depth arguments negate.
  QByteArray inside = packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(10.0f, -10.0f, 30.0f, -40.0f)});
  scene.setModelMeshData(inside, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0});
  QVERIFY2(!scene.anyVolumeOutside(), "inside object must not turn the background red");

  // Object crossing the +X plate edge -> error background.
  QByteArray outside = packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(210.0f, -10.0f, 230.0f, -40.0f)});
  scene.setModelMeshData(outside, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0});
  QVERIFY2(scene.anyVolumeOutside(), "object over the plate edge must turn the background red");

  // Object fully below the bed plane -> Below state counts as outside
  // (volume_state_bbox: max z <= -SceneEpsilon, BuildVolume.cpp:308-320).
  QByteArray below;
  {
    appendInt32(below, 1);
    appendInt32(below, 1);
    appendInt32(below, 1);
    const QList<float> sunk{-10.0f, -5.0f, 10.0f, 10.0f, -5.0f, 10.0f,
                            -10.0f, -1.0f, 20.0f};
    for (float value : sunk)
      appendFloat(below, value);
    appendFloat(below, -10.0f);
    appendFloat(below, -20.0f);
    appendFloat(below, -30.0f);
    appendFloat(below, 40.0f);
    appendFloat(below, 50.0f);
    appendFloat(below, 60.0f);
  }
  scene.setModelMeshData(below, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0});
  QVERIFY2(scene.anyVolumeOutside(), "object fully below the bed must turn the background red");

  // Modifier batches are excluded from the outside check (upstream
  // shader_outside_printer_detection_enabled = is_model_part,
  // 3DScene.cpp:728): a negative volume over the edge keeps the plate calm.
  PrepareSceneData modifiers;
  modifiers.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  modifiers.setPlateContext(0, 1, {});
  modifiers.setModelMeshData(outside, QList<int>{0}, QList<int>{0},
                             QList<int>{0}, QList<int>{0},
                             QList<int>{1} /* MODEL_NEGTIVE */,
                             QList<int>{1}, QList<int>{1},
                             QList<QVector4D>{QVector4D(1.0f, 0.0f, 0.0f, 1.0f)});
  QVERIFY2(!modifiers.anyVolumeOutside(),
           "negative volumes must not participate in the outside check");
}

// MP3 (dev plan 多盘 2026-10-20): with every plate's objects rendered, the
// error background classifies each instance against ANY plate's print
// volume (upstream membership = intersect_instance over the plates); an
// object beyond the grid warns unless explicitly unassigned and parked.
void PrepareSceneDataTests::multiPlateOutsideStateClassifiesAgainstAnyPlate()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  // Two plates -> compute_colum_count(2) = 2 columns, so plate 1 sits one
  // stride right of plate 0 (stride = 220 * 1.2 = 264): x in [264, 484].
  scene.setPlateContext(0, 2, {});

  auto triangleAt = [](float x0, float z0, float x1, float z1) {
    return QList<float>{x0, 0.0f, z0, x1, 0.0f, z0, x0, 10.0f, z1};
  };
  const auto setSingleObject = [&scene](const QByteArray &mesh) {
    scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                           QList<int>{0}, QList<int>{0});
  };

  // Object fully on plate 1 (the NON-current plate) -> no error background.
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(280.0f, -10.0f, 300.0f, -40.0f)}));
  QVERIFY2(!scene.anyVolumeOutside(),
           "an instance parked on another plate is a member of that plate, not outside");

  // Object beyond the whole grid -> error background.
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(500.0f, -10.0f, 520.0f, -40.0f)}));
  QVERIFY2(scene.anyVolumeOutside(),
           "an instance beyond every plate must turn the background red");

  // Object fully on plate 0 still classifies inside.
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(10.0f, -10.0f, 30.0f, -40.0f)}));
  QVERIFY2(!scene.anyVolumeOutside(), "single-plate behavior must not regress");

  // After a deletion leaves one plate the dock starts at X=264. Keep
  // arbitrary outside scenes and assigned parts red at the same position.
  scene.setPlateContext(0, 1, {});
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(280, -10, 300, -40)}));
  QVERIFY(scene.anyVolumeOutside());
  scene.setInstancePlates(PrepareSceneData::InstancePlates{});
  QVERIFY(!scene.anyVolumeOutside());
  scene.setInstancePlates(PrepareSceneData::InstancePlates{{{0, 0}, 0}});
  QVERIFY(scene.anyVolumeOutside());
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(210, -10, 300, -40)}));
  scene.setInstancePlates(PrepareSceneData::InstancePlates{});
  QVERIFY(scene.anyVolumeOutside());
  // With two plates the parking slot moves to the next grid row (+Z).
  scene.setPlateContext(0, 2, {});
  setSingleObject(packedMeshWithBatches(
      QList<int>{1}, QList<QList<float>>{triangleAt(20, 60, 50, 90)}));
  scene.setInstancePlates(PrepareSceneData::InstancePlates{});
  QVERIFY(!scene.anyVolumeOutside());
}

// P15.5 (SINK): sinking batches (bbox dips under the bed without being fully
// below it, 3DScene.cpp:614-620) get a white bed-plane contour band lifted by
// 0.015 (3DScene.cpp:150); batches above the bed get none.
void PrepareSceneDataTests::sinkingContoursSliceSinkingBatchesAtBedPlane()
{
  PrepareSceneData scene;
  // Batch 0: triangle spanning y = -10..+10 (sinking). Batch 1: fully above.
  const QList<float> sinkingTri{-10.0f, -10.0f, 0.0f, 10.0f, -10.0f, 0.0f,
                                0.0f, 10.0f, 0.0f};
  const QList<float> aboveTri{-10.0f, 5.0f, 0.0f, 10.0f, 5.0f, 0.0f,
                              0.0f, 15.0f, 0.0f};
  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{1, 2}, QList<QList<float>>{sinkingTri, aboveTri});
  scene.setModelMeshData(mesh, QList<int>{0, 1}, QList<int>{0, 1},
                         QList<int>{0, 1}, QList<int>{0, 1});

  const auto &ranges = scene.sinkingContourRanges();
  QCOMPARE(ranges.size(), 1);
  QCOMPARE(ranges.at(0).sourceObjectIndex, 0);
  QCOMPARE(ranges.at(0).firstVertex, 0);

  const auto &verts = scene.sinkingContourVertices();
  QVERIFY2(verts.size() > 0, "sinking batch must produce contour band vertices");
  QCOMPARE(ranges.at(0).vertexCount, int(verts.size()));
  // The crossing triangle yields one segment band = 6 vertices.
  QCOMPARE(verts.size(), qsizetype(6));
  for (const auto &v : verts) {
    // White band lifted slightly above the bed plane (3DScene.cpp:140/:150).
    QVERIFY(qFuzzyCompare(v.y, 0.015f));
    QVERIFY(v.r == 1.0f && v.g == 1.0f && v.b == 1.0f && v.a == 1.0f);
    // Band stays around the slice segment between x = -5 and x = 5 and
    // within one half width (0.25mm) of the z = 0 contour line.
    QVERIFY(v.x >= -5.6f && v.x <= 5.6f);
    QVERIFY(v.z >= -0.26f && v.z <= 0.26f);
  }

  // A mesh change that lifts the object clears the bands.
  scene.setModelMeshData(packedMeshWithBatches(
                             QList<int>{1, 2},
                             QList<QList<float>>{aboveTri, aboveTri}),
                         QList<int>{0, 1}, QList<int>{0, 1},
                         QList<int>{0, 1}, QList<int>{0, 1});
  QVERIFY(scene.sinkingContourVertices().isEmpty());
  QVERIFY(scene.sinkingContourRanges().isEmpty());
}

// Q2 (PLATEICONS-WIP): the atlas upload decision is a pure seam
// (PrepareSceneData::plateIconAtlasUploadDecision) consumed by
// RhiViewportRenderer::uploadPlateIcons. This case reduces the "two syncs,
// one cacheKey" scenario: the first pull finds no valid texture and must
// upload; the renderer then records the uploaded key; a second sync staging
// the SAME cacheKey (e.g. a re-pull of an atlas whose content did not
// change) must skip the ~16.7MB uploadTexture. Texture loss (device reset
// path releases resources) re-forces the upload even at an unchanged key.
void PrepareSceneDataTests::plateIconAtlasUploadGateSkipsUnchangedCacheKey()
{
  const QSize atlasSize(2048, 2048);

  // First sync: no GPU texture yet -> create + upload.
  const auto first = PrepareSceneData::plateIconAtlasUploadDecision(
      111, 0, false, QSize(), atlasSize);
  QVERIFY(first.recreateTexture);
  QVERIFY(first.uploadPixels);

  // The renderer records the key of the pixels now resident in the texture.
  const quint64 uploadedKey = 111;

  // Second sync, same cacheKey, valid same-sized texture -> no work at all.
  const auto second = PrepareSceneData::plateIconAtlasUploadDecision(
      111, uploadedKey, true, atlasSize, atlasSize);
  QVERIFY(!second.recreateTexture);
  QVERIFY(!second.uploadPixels);

  // A real content change (new key) re-uploads without recreating.
  const auto third = PrepareSceneData::plateIconAtlasUploadDecision(
      222, uploadedKey, true, atlasSize, atlasSize);
  QVERIFY(!third.recreateTexture);
  QVERIFY(third.uploadPixels);

  // Texture loss forces recreation + upload even at an unchanged key.
  const auto fourth = PrepareSceneData::plateIconAtlasUploadDecision(
      111, uploadedKey, false, QSize(), atlasSize);
  QVERIFY(fourth.recreateTexture);
  QVERIFY(fourth.uploadPixels);

  // A size mismatch (stale texture from another atlas geometry) recreates.
  const auto fifth = PrepareSceneData::plateIconAtlasUploadDecision(
      222, uploadedKey, true, QSize(1024, 1024), atlasSize);
  QVERIFY(fifth.recreateTexture);
  QVERIFY(fifth.uploadPixels);
}

// Q2: updatePlateIconHover early-exits through this seam, so an empty-area
// mouse move (miss -> miss) no longer rebuilds the quad batch and latches
// sync-dirty; entering, leaving, or swapping targets still refreshes.
void PrepareSceneDataTests::plateIconHoverGateKeysOnTargetNotHitFlag()
{
  // Empty -> empty (mouse gliding across blank bed): no refresh.
  QVERIFY(!PrepareSceneData::plateIconHoverTargetChanged(-1, -1, false, -1, -1));
  // Holding still over the same icon: no refresh.
  QVERIFY(!PrepareSceneData::plateIconHoverTargetChanged(2, 4, true, 2, 4));
  // Entering an icon from empty space refreshes.
  QVERIFY(PrepareSceneData::plateIconHoverTargetChanged(-1, -1, true, 0, 0));
  // Leaving an icon refreshes.
  QVERIFY(PrepareSceneData::plateIconHoverTargetChanged(2, 4, false, -1, -1));
  // Swapping to another icon of the same plate refreshes.
  QVERIFY(PrepareSceneData::plateIconHoverTargetChanged(2, 4, true, 2, 5));
  // Moving to the same icon of another plate refreshes.
  QVERIFY(PrepareSceneData::plateIconHoverTargetChanged(2, 4, true, 3, 4));
}

// Q3 (CAP-GATE): the sequential-range cap upload latch is armed by the pure
// seam PrepareSceneData::previewCapUploadArmed, consumed by
// RhiViewportRenderer::synchronize. The old code set
// m_previewCapUploadPending unconditionally, which neutered the moveEnd
// change detection: every playback frame with moveEnd > 0 re-ran
// rebuildPreviewCap's linear span scan (m_previewDrawSpans can hold millions
// of spans) and re-uploaded the cap buffer even with the slider parked.
// This walks the renderer's real state machine -- (viewport moveEnd,
// mirrored m_moveEnd, m_previewCapMoveEnd as recorded by the last
// rebuildPreviewCap attempt) -- through one playback session, GPU-free.
void PrepareSceneDataTests::previewCapUploadGateArmsOnRealChangeOnly()
{
  // Boot state: nothing mirrored, nothing resident, moveEnd 0 is the full
  // view -- no partial cap is drawn, so there is nothing to arm.
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(0, 0, -1));

  // First frame with a partial view (fresh or recreated renderer): 0 -> 500
  // is a REAL change even though nothing was resident yet -> arm.
  QVERIFY(PrepareSceneData::previewCapUploadArmed(500, 0, -1));

  // The renderer mirrors 500; the frame consumes the latch and the rebuild
  // records 500. Slider parked: quiet frame after frame, no re-arm.
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(500, 500, 500));
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(500, 500, 500));

  // A drag tick to 900 arms exactly once; after the mirror update and the
  // rebuild's record, the same value is quiet again.
  QVERIFY(PrepareSceneData::previewCapUploadArmed(900, 500, 500));
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(900, 900, 900));

  // resetPreviewGpuState path (payload swap / device reset): the GPU-side
  // cap drops (lastCapMoveEnd -> -1) while moveEnd holds still -> re-arm so
  // the cap comes back, then settles once the re-upload recorded it.
  QVERIFY(PrepareSceneData::previewCapUploadArmed(900, 900, -1));
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(900, 900, 900));

  // Mid-flight state (latch armed, rebuild not yet run): the stale record
  // keeps the seam armed -- this is what retries a failed buffer upload.
  QVERIFY(PrepareSceneData::previewCapUploadArmed(900, 900, 500));

  // Back to the full view: any change arms (harmless -- the render gate
  // needs moveEnd > 0), and moveEnd 0 itself never arms.
  QVERIFY(PrepareSceneData::previewCapUploadArmed(0, 900, 900));
  QVERIFY(!PrepareSceneData::previewCapUploadArmed(0, 0, 900));
}

// S2: render()'s single upload rule reads the registry only through
// uploadChannelsForCanvas. This locks the routing contract: payload bits
// project onto their channel feeds per canvas, canvas-foreign stored bits
// never route (no perma-batch), and the camera feed arms its consumers — the
// camera UBO AND the navigator cube (which re-projects through the inverse
// MVP) — on BOTH canvases. A camera payload that failed to arm the navigator
// would let an orbit redraw the cube's stale world-space vertices through
// the new MVP (drift/deformation): the regression that motivates these keys.
void PrepareSceneDataTests::uploadRegistryRoutingFollowsCanvasAndPayload()
{
  using P = PrepareSceneData;

  // A pure camera move on the scene canvas opens BOTH the scene composite
  // (historical (a) gate — camera is a scene payload bit), the camera UBO,
  // and the navigator cube.
  const quint32 sceneCamera = P::uploadChannelsForCanvas(P::kCanvasView3D, P::DirtyCamera);
  QVERIFY2(sceneCamera & P::DirtySceneBuffers, "camera payload must open the scene composite");
  QVERIFY2(sceneCamera & P::DirtyCameraUniform, "camera payload must arm the camera UBO");
  QVERIFY2(sceneCamera & P::DirtyNavigator,
           "camera payload must re-arm the navigator cube (it consumes the camera MVP/view)");
  // ... and arm no preview-exclusive channel (segment/ghost-shell/tool
  // marker/cap) — navigator rides both canvas masks, the other four do not.
  QCOMPARE(sceneCamera & (P::kPreviewCanvasChannelMask & ~P::kSceneCanvasChannelMask),
           quint32(P::DirtyNone));

  // Moving a paint section with a stationary camera only changes uniforms.
  // It must neither drop the upload nor recompose meshes or the navigator.
  for (int canvas : {P::kCanvasView3D, P::kCanvasAssembleView, P::kCanvasPreview})
    QCOMPARE(P::uploadChannelsForCanvas(canvas, P::DirtyCameraUniform),
             quint32(P::DirtyCameraUniform));

  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasView3D, P::DirtyPaintSection),
           quint32(P::DirtyPaintSection));
  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasPreview, P::DirtyPaintSection),
           quint32(P::DirtyNone));

  // The cut-plane feed: mesh/selection/Gpu payload re-anchors the plane.
  // A selection change also arms the navigator (gizmoCenter rides the camera
  // feed: kCameraFeedMask includes DirtySelection).
  const quint32 cutFeed = P::uploadChannelsForCanvas(P::kCanvasAssembleView, P::DirtySelection);
  QVERIFY2(cutFeed & P::DirtyCutPlane, "selection change must re-anchor the cut plane");
  QVERIFY2(cutFeed & P::DirtySceneBuffers, "selection change must open the scene composite");
  QVERIFY2(cutFeed & P::DirtyNavigator,
           "selection change feeds gizmoCenter to the camera pack and the navigator");

  // A bed-rect change re-anchors the bed-texture quad on the scene canvas.
  QVERIFY2(P::uploadChannelsForCanvas(P::kCanvasView3D, P::DirtyBed) & P::DirtyBedTexture,
           "bed change must re-anchor the bed-texture quad");

  // Preview canvas: the same camera payload arms exactly the camera UBO +
  // the navigator, and nothing else.
  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasPreview, P::DirtyCamera),
           quint32(P::DirtyCameraUniform | P::DirtyNavigator));
  // ...and a bed change routes the camera pair plus the preview bed-vertex
  // channel (PREVIEW-BED: the preview canvas otherwise never uploads its bed
  // buffers, so an externally-opened G-code preview had no plate at all).
  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasPreview, P::DirtyBed),
           quint32(P::DirtyCameraUniform | P::DirtyNavigator | P::DirtyBedBuffers));

  // Stored scene-canvas bits never route on preview and vice versa: a
  // seeded-but-unroutable bit cannot cause a per-frame batch.
  const quint32 mixed = P::DirtyPlateIconQuads | P::DirtyPreviewSegment;
  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasPreview, mixed),
           quint32(P::DirtyPreviewSegment));
  QCOMPARE(P::uploadChannelsForCanvas(P::kCanvasView3D, mixed),
           quint32(P::DirtyPlateIconQuads));

  // The navigator routes on both canvases.
  QVERIFY(P::uploadChannelsForCanvas(P::kCanvasView3D, P::DirtyNavigator)
          & P::DirtyNavigator);
  QVERIFY(P::uploadChannelsForCanvas(P::kCanvasPreview, P::DirtyNavigator)
          & P::DirtyNavigator);

  // Registry/payload separation is static_asserted in the header; re-check
  // the masks at runtime so a test failure names the broken invariant.
  QCOMPARE(P::kRendererChannelMask & P::kScenePayloadMask, quint32(P::DirtyNone));
}

// S2: per-channel first-frame visibility, locked without a GPU — seeding a
// canvas (what initialize() does after every swapchain rebuild) must arm
// EVERY channel that canvas can route, so the first render() uploads each
// channel through the single rule. The preview seed must additionally NOT
// contain scene-canvas channel bits (they would never route and would wedge
// the registry word non-empty forever).
void PrepareSceneDataTests::seedMaskArmsEveryRoutableChannelForFirstFrame()
{
  using P = PrepareSceneData;

  const quint32 sceneSeed = P::seedMaskForCanvas(P::kCanvasView3D);
  const quint32 sceneRouted = P::uploadChannelsForCanvas(P::kCanvasView3D, sceneSeed);
  QCOMPARE(sceneRouted,
           P::kSceneCanvasChannelMask | P::DirtySceneBuffers | P::DirtyCameraUniform);

  const quint32 previewSeed = P::seedMaskForCanvas(P::kCanvasPreview);
  const quint32 previewRouted = P::uploadChannelsForCanvas(P::kCanvasPreview, previewSeed);
  QCOMPARE(previewRouted,
           P::kPreviewCanvasChannelMask | P::DirtyCameraUniform);

  // Seeding is re-runnable: seeding twice equals seeding once (idempotent).
  QCOMPARE(P::seedMaskForCanvas(P::kCanvasView3D), sceneSeed);

  // No foreign channel bits in either seed.
  QCOMPARE(sceneSeed & (P::kPreviewCanvasChannelMask & ~P::kSceneCanvasChannelMask),
           quint32(P::DirtyNone));
  QCOMPARE(previewSeed & (P::kSceneCanvasChannelMask & ~P::kPreviewCanvasChannelMask),
           quint32(P::DirtyNone));
}

// S2: the masked settle — a failed channel keeps its bit (and its payload
// context) while the succeeded siblings' bits drop; a full settle consumes
// the whole word. This is the render() partial-failure contract.
void PrepareSceneDataTests::maskedClearKeepsFailedChannelsPending()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  scene.markDirty(PrepareSceneData::DirtyPaintOverlay
                  | PrepareSceneData::DirtyPlateIconQuads);
  QCOMPARE(scene.peekDirtyFlags(),
           PrepareSceneData::DirtyPaintOverlay | PrepareSceneData::DirtyPlateIconQuads);

  // markDirty is idempotent and composes with payload bits.
  scene.markDirty(PrepareSceneData::DirtyPaintOverlay | PrepareSceneData::DirtyMesh);
  QVERIFY(scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh);
  QVERIFY(scene.peekDirtyFlags() & PrepareSceneData::DirtyPaintOverlay);
  QCOMPARE(scene.peekDirtyFlags() & PrepareSceneData::DirtyPlateIconQuads,
           PrepareSceneData::DirtyPlateIconQuads);

  // Partial settle: the icon-quads upload succeeded, the paint overlay and
  // the mesh payload stay pending for the next frame.
  scene.clearDirtyFlags(PrepareSceneData::DirtyPlateIconQuads);
  QCOMPARE(scene.peekDirtyFlags() & PrepareSceneData::DirtyPlateIconQuads,
           quint32(PrepareSceneData::DirtyNone));
  QVERIFY(scene.peekDirtyFlags() & PrepareSceneData::DirtyPaintOverlay);
  QVERIFY(scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh);

  // The all-settled fast path still consumes everything.
  scene.takeDirtyFlags();
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));
}

// ── S3 (2026-10-14): decomposed blob v2 + instance transform channel ────────

// A decomposed blob without a covering per-batch transform list must fail the
// parse (fail loud) -- an identity compose would silently place the scene at
// the plate origin.
void PrepareSceneDataTests::decomposedBlobRequiresCoveringTransformChannel()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedDecomposedMesh(
      QList<int>{101},
      QList<QList<float>>{QList<float>{0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 20.0f, 0.0f}});

  // Legacy 3-arg overload passes no transforms: the v2 payload must be
  // rejected, leaving an empty scene.
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0});
  QVERIFY(scene.modelVertices().isEmpty());
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(!scene.meshDecomposed());

  // A short transform list (protocol violation) is rejected too.
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>());
  QVERIFY(scene.modelVertices().isEmpty());

  // The covering list parses and records the decomposed format.
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{QMatrix4x4()});
  QCOMPARE(scene.modelBatches().size(), 1);
  QVERIFY(scene.meshDecomposed());
  QCOMPARE(scene.batchWorldTransforms().size(), 1);
}

// Decomposed payloads compose through the batch's world transform as they
// append: vertices, per-batch bounds and scene bounds are WORLD coordinates
// (the scene's world contract is unchanged for every consumer).
void PrepareSceneDataTests::decomposedBlobComposesInstanceTransformsAtParse()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedDecomposedMesh(
      QList<int>{101},
      QList<QList<float>>{QList<float>{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f}});

  QMatrix4x4 world;
  world.translate(10.0f, 20.0f, 30.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{world});

  QCOMPARE(scene.modelVertices().size(), 3);
  const auto &v0 = scene.modelVertices().at(0);
  QCOMPARE(v0.x, 11.0f);
  QCOMPARE(v0.y, 22.0f);
  QCOMPARE(v0.z, 33.0f);
  const auto &batch = scene.modelBatches().at(0);
  QCOMPARE(batch.bounds.minX, 11.0f);
  QCOMPARE(batch.bounds.minY, 22.0f);
  QCOMPARE(batch.bounds.minZ, 33.0f);
  QCOMPARE(batch.bounds.maxX, 17.0f);
  QCOMPARE(batch.bounds.maxY, 28.0f);
  QCOMPARE(batch.bounds.maxZ, 39.0f);
  QVERIFY(scene.hasModelBounds());
  QCOMPARE(scene.modelBounds().maxZ, 39.0f);
}

// A mirrored instance (det<0) flips triangle winding at compose time -- the
// production-side swap only covers a left-handed VOLUME transform, so the
// compose side must carry the instance's own mirror (P15.10 semantics split
// across bake and compose; the composed triangle soup lights identically to
// the legacy bake's combined-matrix swap).
void PrepareSceneDataTests::decomposedBlobMirrorMatrixFlipsTriangleWindingAtCompose()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedDecomposedMesh(
      QList<int>{101},
      QList<QList<float>>{QList<float>{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}});

  QMatrix4x4 mirror;
  mirror.scale(-1.0f, 1.0f, 1.0f); // det = -1
  QVERIFY(mirror.determinant() < 0.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{mirror});

  QCOMPARE(scene.modelVertices().size(), 3);
  // Appended order is (0, 2, 1): v0 -> (0,0,0), then the mirrored v2
  // (0,1,0)->(0,1,0) BEFORE the mirrored v1 (1,0,0)->(-1,0,0).
  QCOMPARE(scene.modelVertices().at(0).x, 0.0f);
  QCOMPARE(scene.modelVertices().at(1).y, 1.0f);
  QCOMPARE(scene.modelVertices().at(1).x, 0.0f);
  QCOMPARE(scene.modelVertices().at(2).x, -1.0f);
  QCOMPARE(scene.modelVertices().at(2).y, 0.0f);
}

// THE S3 cheap path: setInstanceTransforms recomposes exactly the changed
// batches, rebuilds the derived world state, bumps the transform generation
// once and arms the registry; an unchanged list is a full no-op.
void PrepareSceneDataTests::setInstanceTransformsRecomposesChangedBatchesAndBumpsGeneration()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedDecomposedMesh(
      QList<int>{101, 202},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 20.0f, 0.0f},
          QList<float>{30.0f, 0.0f, 0.0f, 40.0f, 0.0f, 0.0f, 30.0f, 20.0f, 5.0f}});

  scene.setModelMeshData(mesh, QList<int>{0, 1}, QList<int>{0, 1},
                         QList<int>{0, 1}, QList<int>{0, 1}, QList<int>(),
                         QList<int>(), QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{QMatrix4x4(), QMatrix4x4()});
  QCOMPARE(scene.instanceTransformGeneration(), qint64(0));
  scene.takeDirtyFlags();

  // Move ONLY batch 0 by +5 on X.
  QMatrix4x4 moved;
  moved.translate(5.0f, 0.0f, 0.0f);
  scene.setInstanceTransforms(QList<QMatrix4x4>{moved, QMatrix4x4()});

  QCOMPARE(scene.instanceTransformGeneration(), qint64(1));
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyGpu) != 0);
  const auto &batch0 = scene.modelBatches().at(0);
  const auto &batch1 = scene.modelBatches().at(1);
  QCOMPARE(batch0.bounds.minX, 5.0f);
  QCOMPARE(batch0.bounds.maxX, 15.0f);
  QCOMPARE(batch1.bounds.minX, 30.0f); // untouched batch: unchanged bounds
  QCOMPARE(scene.modelBounds().minX, 5.0f);
  QCOMPARE(scene.modelBounds().maxX, 40.0f);
  QCOMPARE(scene.modelVertices().at(0).x, 5.0f);
  QCOMPARE(scene.modelVertices().at(3).x, 30.0f); // batch 1 vertices intact
  scene.takeDirtyFlags();

  // The SAME list again: no recompose, no generation bump, no dirty arm.
  scene.setInstanceTransforms(QList<QMatrix4x4>{moved, QMatrix4x4()});
  QCOMPARE(scene.instanceTransformGeneration(), qint64(1));
  QCOMPARE(scene.peekDirtyFlags(), quint32(PrepareSceneData::DirtyNone));

  // A size-mismatched channel is a protocol violation: full recompose with
  // identity fallback keeps the scene defined but still counts as a change.
  scene.setInstanceTransforms(QList<QMatrix4x4>{moved});
  QCOMPARE(scene.instanceTransformGeneration(), qint64(2));
  QVERIFY((scene.peekDirtyFlags() & PrepareSceneData::DirtyMesh) != 0);
}

// The resident vertices are already composed through the previous channel
// matrix: a later channel update must apply only the change (next *
// previous^-1), not compose the instance transform a second time, and must
// flip winding only on a handedness change.
void PrepareSceneDataTests::setInstanceTransformsComposesAgainstPreviousChannelOnly()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();
  const QByteArray mesh = packedDecomposedMesh(
      QList<int>{101},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 20.0f, 0.0f}});
  QMatrix4x4 placed;
  placed.translate(100.0f, 0.0f, 0.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{placed});
  QCOMPARE(scene.modelVertices().at(1).x, 110.0f);
  // Move the instance on by +20 total (new matrix is the full world matrix).
  QMatrix4x4 moved;
  moved.translate(120.0f, 0.0f, 0.0f);
  scene.setInstanceTransforms(QList<QMatrix4x4>{moved});
  QCOMPARE(scene.modelVertices().at(0).x, 120.0f);
  QCOMPARE(scene.modelVertices().at(1).x, 130.0f);
  // Mirror about the instance origin at x=120: local x maps to 120 - x, and
  // the handedness flip swaps the 2nd/3rd vertex of the triple once.
  QMatrix4x4 mirrored;
  mirrored.translate(120.0f, 0.0f, 0.0f);
  mirrored.scale(-1.0f, 1.0f, 1.0f);
  scene.setInstanceTransforms(QList<QMatrix4x4>{mirrored});
  QCOMPARE(scene.modelVertices().at(0).x, 120.0f);
  QCOMPARE(scene.modelVertices().at(1).x, 120.0f);
  QCOMPARE(scene.modelVertices().at(1).y, 20.0f);
  QCOMPARE(scene.modelVertices().at(2).x, 110.0f);
  QCOMPARE(scene.modelVertices().at(2).y, 0.0f);
}
// Legacy world-baked blobs carry their transforms inside the vertices: the
// channel must be inert on them (no double transform, no generation bump).
void PrepareSceneDataTests::legacyBlobIgnoresInstanceTransformChannel()
{
  PrepareSceneData scene;
  scene.clearDirtyFlags();

  const QByteArray mesh = packedMeshWithBatches(
      QList<int>{101},
      QList<QList<float>>{QList<float>{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f}});

  QMatrix4x4 world;
  world.translate(10.0f, 20.0f, 30.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>(), QList<int>(),
                         QList<int>(), QList<QVector4D>(),
                         QList<QMatrix4x4>{world});
  QVERIFY(!scene.meshDecomposed());
  QCOMPARE(scene.modelVertices().at(0).x, 1.0f); // raw, NOT composed
  QCOMPARE(scene.modelVertices().at(2).z, 9.0f);

  scene.setInstanceTransforms(QList<QMatrix4x4>{world});
  QCOMPARE(scene.instanceTransformGeneration(), qint64(0)); // inert
  QCOMPARE(scene.modelVertices().at(0).x, 1.0f);
}

void PrepareSceneDataTests::indexedMeshV3ParsesSharedVerticesAndIndices()
{
  // FIX-5M lock: v3 keeps shared vertices + corner indices. One tetrahedron
  // (4 unique verts, 4 faces) under a translate-only batch world; a second
  // batch reuses the encoder's winding-swap path via a mirrored matrix.
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 10.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7, 8},
                                            QList<QList<float>>{tetra, tetra},
                                            QList<QList<quint32>>{tetraIdx, tetraIdx});

  QMatrix4x4 translate;
  translate.translate(5.0f, 0.0f, 0.0f);
  QMatrix4x4 mirror;
  mirror.scale(-1.0f, 1.0f, 1.0f); // det < 0: compose-time winding flip
  scene.setModelMeshData(mesh, QList<int>{0, 1}, QList<int>{0, 0},
                         QList<int>{0, 0}, QList<int>{0, 1},
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{translate, mirror});
  QVERIFY(scene.meshDecomposed());
  QCOMPARE(scene.modelVertices().size(), 8);      // unique verts, not soup 24
  QCOMPARE(scene.modelIndices().size(), 24);      // 8 triangles * 3 corners
  QCOMPARE(scene.modelBatches().size(), 2);

  const PrepareSceneData::ModelBatch &b0 = scene.modelBatches().at(0);
  QCOMPARE(b0.firstVertex, 0);
  QCOMPARE(b0.vertexCount, 4);
  QCOMPARE(b0.firstIndex, 0);
  QCOMPARE(b0.indexCount, 12);
  // translate-only compose moved every vertex +5 in X.
  QCOMPARE(scene.modelVertices().at(1).x, 15.0f);

  const PrepareSceneData::ModelBatch &b1 = scene.modelBatches().at(1);
  QCOMPARE(b1.firstVertex, 4);
  QCOMPARE(b1.vertexCount, 4);
  QCOMPARE(b1.firstIndex, 12);
  QCOMPARE(b1.indexCount, 12);
  // mirrored compose negates X of the second batch's verts (base 0 + mirror).
  QCOMPARE(scene.modelVertices().at(4 + 1).x, -10.0f);
  // O3: the index stream is vertex-cache reordered per batch, so the
  // triples' ORDER is not stable -- assert the triangle SET and the
  // mirrored winding instead: every mirrored triple is the corresponding
  // base triple with the second/third corners swapped.
  const auto triangleKey = [](quint32 a, quint32 b, quint32 c) {
    quint32 lo = std::min(a, std::min(b, c));
    quint32 hi = std::max(a, std::max(b, c));
    return (quint64(lo) << 40) | (quint64(a + b + c - lo - hi) << 20) | quint64(hi);
  };
  const auto windingSignature = [](quint32 a, quint32 b, quint32 c) {
    // canonical rotation: start at the smallest corner
    if (a <= b && a <= c) return QPair<quint32, quint32>(a, b);
    if (b <= a && b <= c) return QPair<quint32, quint32>(b, c);
    return QPair<quint32, quint32>(c, a);
  };
  QHash<quint64, QPair<quint32, quint32>> baseWinding;
  for (int t = 0; t < 12; t += 3) {
    const quint32 a = scene.modelIndices().at(t);
    const quint32 b = scene.modelIndices().at(t + 1);
    const quint32 c = scene.modelIndices().at(t + 2);
    baseWinding.insert(triangleKey(a, b, c), windingSignature(a, b, c));
  }
  QCOMPARE(baseWinding.size(), 4); // the tetrahedron's four faces
  for (int t = 12; t < 24; t += 3) {
    // normalize to batch-local corners (base batch occupies 0..3, the
    // mirrored one 4..7)
    const quint32 a = scene.modelIndices().at(t) - 4;
    const quint32 b = scene.modelIndices().at(t + 1) - 4;
    const quint32 c = scene.modelIndices().at(t + 2) - 4;
    const quint64 key = triangleKey(a, b, c);
    QVERIFY2(baseWinding.contains(key), "mirrored batch must cover the same face set");
    // mirrored winding = the base winding with the second corner swapped
    const QPair<quint32, quint32> base = baseWinding.value(key);
    const QPair<quint32, quint32> mirrored = windingSignature(a, b, c);
    const bool facesShareEdge = (mirrored.first == base.first && mirrored.second != base.second)
        || (mirrored.first != base.first && mirrored.second == base.second)
        || (mirrored.first == base.second && mirrored.second == base.first);
    QVERIFY2(facesShareEdge, "mirrored triple must rotate the base winding, not flip a different edge");
  }

  // BVH pick dereferences the index stream: a ray through the mirrored
  // batch's first triangle hits batch source 1.
  scene.clearDirtyFlags();
  scene.setPlateContext(0, 1, QList<int>{0, 1});
  const ObjectPicking::Hit hit = scene.pickingRaycaster()->pick(
      QVector3D(-1.0f, 1.0f, 50.0f), QVector3D(0.0f, 0.0f, -1.0f),
      scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
  QVERIFY(hit.isValid());
  QCOMPARE(hit.sourceObjectIndex, 1);
}

void PrepareSceneDataTests::indexedMeshV3RejectsOutOfRangeCorners()
{
  PrepareSceneData scene;
  const QByteArray mesh = packedIndexedMesh(QList<int>{7},
                                            QList<QList<float>>{QList<float>{
                                                0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                                0.0f, 1.0f, 0.0f}},
                                            QList<QList<quint32>>{QList<quint32>{
                                                0, 1, 99}});
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0});
  // fail-loud: the scene is cleared, nothing renders, nothing picks.
  QVERIFY(scene.modelVertices().isEmpty());
  QVERIFY(scene.modelBatches().isEmpty());
  QVERIFY(scene.modelIndices().isEmpty());
}

// == FIX5M-B3 step 0: volume-local contract tests =========================
// One tetrahedron under a translate(+50, 0, 0) batch matrix. Volume-local
// parse must keep the raw (0..10, 0..20) coordinates in the vertex stream,
// expose meshVolumeLocal() == true, and still report WORLD bounds.
void PrepareSceneDataTests::volumeLocalParseKeepsVolumeFrameVertices()
{
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 20.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7},
                                            QList<QList<float>>{tetra},
                                            QList<QList<quint32>>{tetraIdx});
  QMatrix4x4 moved;
  moved.translate(50.0f, 0.0f, 0.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0},
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{moved},
                         /*expandIndexedToSoup=*/false,
                         /*composeWorld=*/false);
  QVERIFY(scene.meshDecomposed());
  QVERIFY(scene.meshVolumeLocal());
  // Raw volume frame: the first vertex is still at the origin.
  QCOMPARE(scene.modelVertices().at(0).x, 0.0f);
  QCOMPARE(scene.modelVertices().at(0).y, 0.0f);
  QCOMPARE(scene.modelVertices().at(0).z, 0.0f);
  // Unique vertices kept: 4, not the 12-corner soup.
  QCOMPARE(scene.modelVertices().size(), 4);
  QCOMPARE(scene.modelIndices().size(), 12);
  // Derived WORLD bounds: shifted by +50 on X.
  const PrepareSceneData::ModelBatch &b0 = scene.modelBatches().at(0);
  QCOMPARE(b0.bounds.minX, 50.0f);
  QCOMPARE(b0.bounds.maxX, 60.0f);
  QCOMPARE(b0.blobIndex, 0);
}

void PrepareSceneDataTests::volumeLocalParseAccumulatesWorldModelBounds()
{
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 20.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7},
                                            QList<QList<float>>{tetra},
                                            QList<QList<quint32>>{tetraIdx});
  QMatrix4x4 moved;
  moved.translate(100.0f, 0.0f, -50.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0},
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{moved},
                         /*expandIndexedToSoup=*/false,
                         /*composeWorld=*/false);
  QVERIFY(scene.hasModelBounds());
  QCOMPARE(scene.modelBounds().minX, 100.0f);
  QCOMPARE(scene.modelBounds().maxX, 110.0f);
  QCOMPARE(scene.modelBounds().minY, 0.0f);
  QCOMPARE(scene.modelBounds().maxY, 20.0f);
  QCOMPARE(scene.modelBounds().minZ, -50.0f);
  QCOMPARE(scene.modelBounds().maxZ, -40.0f);
}

void PrepareSceneDataTests::filteredActiveObjectSetInstanceTransformsUsesBlobIndex()
{
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 10.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(
      QList<int>{10, 20},
      QList<QList<float>>{tetra, tetra},
      QList<QList<quint32>>{tetraIdx, tetraIdx});

  for (const bool composeWorld : {false, true}) {
    PrepareSceneData scene;
    QMatrix4x4 obj0Init;
    obj0Init.translate(10.0f, 0.0f, 0.0f);
    QMatrix4x4 obj1Init;
    obj1Init.translate(100.0f, 0.0f, 0.0f);

    // Filter to only source object 1 (blobIndex == 1).
    scene.setModelMeshData(mesh,
                           QList<int>{0, 1},
                           QList<int>{0, 0},
                           QList<int>{0, 0},
                           QList<int>{1},
                           QList<int>(), QList<int>(), QList<int>(),
                           QList<QVector4D>(),
                           QList<QMatrix4x4>{obj0Init, obj1Init},
                           /*expandIndexedToSoup=*/false,
                           /*composeWorld=*/composeWorld);

    QCOMPARE(scene.modelBatches().size(), 1);
    QCOMPARE(scene.modelBatches().at(0).blobIndex, 1);
    QCOMPARE(scene.modelBatches().at(0).bounds.minX, 100.0f);
    QCOMPARE(scene.modelBatches().at(0).bounds.maxX, 110.0f);

    // Move object 1 by +25 on X while object 0 moves by -50 on X.
    // The active batch (blobIndex 1) must follow object 1, not object 0.
    QMatrix4x4 obj0Moved;
    obj0Moved.translate(-40.0f, 0.0f, 0.0f);
    QMatrix4x4 obj1Moved;
    obj1Moved.translate(125.0f, 0.0f, 0.0f);
    scene.setInstanceTransforms(QList<QMatrix4x4>{obj0Moved, obj1Moved});

    QCOMPARE(scene.modelBatches().at(0).bounds.minX, 125.0f);
    QCOMPARE(scene.modelBatches().at(0).bounds.maxX, 135.0f);
    QCOMPARE(scene.modelBounds().minX, 125.0f);
    QCOMPARE(scene.modelBounds().maxX, 135.0f);
    if (composeWorld) {
      QCOMPARE(scene.modelVertices().at(0).x, 125.0f);
    } else {
      QCOMPARE(scene.modelVertices().at(0).x, 0.0f);
    }
  }
}

// A channel move in the volume-local mode must NOT rewrite vertices (they
// are volume-frame constants); it updates the derived world bounds, flips
// winding through the INDEX triples on handedness change, and bumps the
// generation.
void PrepareSceneDataTests::volumeLocalSetInstanceTransformsUpdatesDerivedStateOnly()
{
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 20.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7},
                                            QList<QList<float>>{tetra},
                                            QList<QList<quint32>>{tetraIdx});
  QMatrix4x4 placed;
  placed.translate(50.0f, 0.0f, 0.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0},
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{placed},
                         /*expandIndexedToSoup=*/false,
                         /*composeWorld=*/false);
  scene.clearDirtyFlags();
  const qint64 gen0 = scene.instanceTransformGeneration();
  const quint64 dataGen0 = scene.meshBatchDataGeneration();

  // Move the instance by another +30 on X (the channel carries the FULL
  // world matrix).
  QMatrix4x4 further;
  further.translate(80.0f, 0.0f, 0.0f);
  scene.setInstanceTransforms(QList<QMatrix4x4>{further});

  // Vertices untouched (still the raw volume frame).
  QCOMPARE(scene.modelVertices().at(1).x, 10.0f);
  QCOMPARE(scene.modelVertices().size(), 4);
  // Derived world bounds moved, and meshBatchDataGeneration stays unchanged
  // so the renderer takes the 64B GPU-matrix UBO fast path (zero VB/IB copy).
  const PrepareSceneData::ModelBatch &b0 = scene.modelBatches().at(0);
  QCOMPARE(b0.bounds.minX, 80.0f);
  QCOMPARE(b0.bounds.maxX, 90.0f);
  QVERIFY(b0.hasLocalBounds);
  QVERIFY(scene.instanceTransformGeneration() > gen0);
  QCOMPARE(scene.meshBatchDataGeneration(), dataGen0);

  // Handedness flip goes through the index triples, never the vertices, and
  // bumps meshBatchDataGeneration so the renderer re-uploads the index range.
  QMatrix4x4 mirrored;
  mirrored.translate(80.0f, 0.0f, 0.0f);
  mirrored.scale(-1.0f, 1.0f, 1.0f);
  const quint32 idxBefore = scene.modelIndices().at(1);
  scene.setInstanceTransforms(QList<QMatrix4x4>{mirrored});
  const quint32 idxAfter = scene.modelIndices().at(1);
  QVERIFY(idxBefore != idxAfter); // the triple was swapped
  QVERIFY(scene.meshBatchDataGeneration() > dataGen0);
  QCOMPARE(scene.modelVertices().at(1).x, 10.0f); // stream still untouched
}

// The sinking-contour walk must compose volume-local triangles through the
// batch matrix before slicing at the bed plane (world-space bands).
void PrepareSceneDataTests::volumeLocalContourWalkTransformsThroughBatchMatrix()
{
  PrepareSceneData scene;
  scene.setBed(220.0f, 220.0f, 0.0f, 0.0f, 0, 220.0f);
  scene.setPlateContext(0, 1, QList<int>{0});
  // A flat quad spanning y=0 in the VOLUME frame (bed-plane crosser once the
  // batch matrix drops it below the plane): two triangles.
  const QList<float> quad = {
      0.0f, -5.0f, 0.0f,   10.0f, -5.0f, 0.0f,
      10.0f,   5.0f, 0.0f,   0.0f,   5.0f, 0.0f};
  const QList<quint32> quadIdx = {0, 1, 2,  0, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7},
                                            QList<QList<float>>{quad},
                                            QList<QList<quint32>>{quadIdx});
  QMatrix4x4 shifted;
  shifted.translate(40.0f, 0.0f, 0.0f);
  scene.setModelMeshData(mesh, QList<int>{0}, QList<int>{0},
                         QList<int>{0}, QList<int>{0},
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{shifted},
                         /*expandIndexedToSoup=*/false,
                         /*composeWorld=*/false);
  QVERIFY(!scene.sinkingContourVertices().isEmpty());
  for (const PrepareSceneData::ModelVertex &v : scene.sinkingContourVertices()) {
    QVERIFY2(v.x >= 39.0f && v.x <= 51.0f,
             qPrintable(QStringLiteral("expected world-shifted contour X in [39,51], got %1").arg(double(v.x))));
  }
}

// O1 (TINT): one tint entry per batch. Pick = the renderer palette hash
// (2654435761u keyed by source object), opaque alpha. Ghost = the batch's
// extruder color + the upstream load_shells 0.5 alpha (GCodeViewer.cpp
// :2330-2337); modifier/negative batches carry a never-drawn sentinel
// (negative alpha); invalid extruder ids clamp to the first color; a
// missing extruder list falls back to the neutral gray.
void PrepareSceneDataTests::batchTintChannelsCoverEveryBatch()
{
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 10.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7, 8, 9},
                                            QList<QList<float>>{tetra, tetra, tetra},
                                            QList<QList<quint32>>{tetraIdx, tetraIdx, tetraIdx});
  const QMatrix4x4 identity;
  const QVector4D red(1.0f, 0.0f, 0.0f, 1.0f);
  const QVector4D green(0.0f, 1.0f, 0.0f, 1.0f);
  scene.setModelMeshData(mesh,
                         QList<int>{0, 1, 2},          // source object indices
                         QList<int>{0, 0, 0},          // volume indices
                         QList<int>{0, 0, 0},          // instance indices
                         QList<int>{0, 1, 2},          // active sources
                         QList<int>{0, 1, 0},          // volume types (batch 1 = modifier)
                         QList<int>{2, 1, 9},          // extruder ids, 1-based (9 = invalid)
                         QList<int>{1, 1, 1},          // printable flags
                         QList<QVector4D>{red, green}, // extruder colors (0 = extruder 1)
                         QList<QMatrix4x4>{identity, identity, identity},
                         /*expandIndexedToSoup=*/false,
                         /*composeWorld=*/false);
  QCOMPARE(scene.modelBatches().size(), 3);

  // Pick: the palette hash, alpha 1 (opaque pick pass).
  QCOMPARE(scene.batchPickColors().size(), 3);
  auto expectedPick = [](int sourceObjectIndex) {
    const quint32 h = quint32(sourceObjectIndex) * 2654435761u;
    return QVector4D(float((h >> 16) & 0xFF) / 255.0f,
                     float((h >> 8) & 0xFF) / 255.0f,
                     float(h & 0xFF) / 255.0f, 1.0f);
  };
  QCOMPARE(scene.batchPickColors().at(0), expectedPick(0));
  QCOMPARE(scene.batchPickColors().at(1), expectedPick(1));
  QCOMPARE(scene.batchPickColors().at(2), expectedPick(2));

  // Ghost: extruder tint + 0.5; modifier sentinel; invalid id clamps to 0.
  QCOMPARE(scene.batchGhostColors().size(), 3);
  QCOMPARE(scene.batchGhostColors().at(0), QVector4D(green.x(), green.y(), green.z(), 0.5f));
  QVERIFY(scene.batchGhostColors().at(1).w() < 0.0f); // modifier: never drawn
  QCOMPARE(scene.batchGhostColors().at(2), QVector4D(red.x(), red.y(), red.z(), 0.5f));

  // Missing extruder list (legacy call form): neutral gray fallback.
  PrepareSceneData legacy;
  const QByteArray mesh1 = packedIndexedMesh(QList<int>{7},
                                             QList<QList<float>>{tetra},
                                             QList<QList<quint32>>{tetraIdx});
  legacy.setModelMeshData(mesh1,
                          QList<int>{0}, QList<int>{0}, QList<int>{0},
                          QList<int>{0},
                          QList<int>{0}, QList<int>{1}, QList<int>{1},
                          QList<QVector4D>(),
                          QList<QMatrix4x4>{identity},
                          /*expandIndexedToSoup=*/false,
                          /*composeWorld=*/false);
  QCOMPARE(legacy.batchGhostColors().size(), 1);
  QCOMPARE(legacy.batchGhostColors().at(0), QVector4D(0.8f, 0.8f, 0.8f, 0.5f));
}

// The soup-expansion bridge (render side without the indexed path) remaps
// batches to corner ranges; the tint channels must follow the remap so the
// uniform-tint draws keep addressing the right batch.
void PrepareSceneDataTests::batchTintChannelsSurviveSoupExpansion()
{
  PrepareSceneData scene;
  const QList<float> tetra = {
      0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 10.0f, 0.0f,
      0.0f, 0.0f, 10.0f};
  const QList<quint32> tetraIdx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
  const QByteArray mesh = packedIndexedMesh(QList<int>{7, 8},
                                            QList<QList<float>>{tetra, tetra},
                                            QList<QList<quint32>>{tetraIdx, tetraIdx});
  const QMatrix4x4 identity;
  const QVector4D red(1.0f, 0.0f, 0.0f, 1.0f);
  scene.setModelMeshData(mesh,
                         QList<int>{0, 1}, QList<int>{0, 0}, QList<int>{0, 0},
                         QList<int>{0, 1},
                         QList<int>{0, 0}, QList<int>{1, 2}, QList<int>{1, 1},
                         QList<QVector4D>{red},
                         QList<QMatrix4x4>{identity, identity},
                         /*expandIndexedToSoup=*/true,
                         /*composeWorld=*/true);
  QCOMPARE(scene.modelBatches().size(), 2);
  QVERIFY(scene.modelBatches().at(0).indexCount == 0); // expanded to soup
  QCOMPARE(scene.batchPickColors().size(), 2);
  QCOMPARE(scene.batchGhostColors().size(), 2);
  const quint32 h0 = quint32(0) * 2654435761u;
  QCOMPARE(scene.batchPickColors().at(0).w(), 1.0f);
  QCOMPARE(scene.batchPickColors().at(0).x(), float((h0 >> 16) & 0xFF) / 255.0f);
  QCOMPARE(scene.batchGhostColors().at(0), QVector4D(red.x(), red.y(), red.z(), 0.5f));
  QCOMPARE(scene.batchGhostColors().at(1), QVector4D(red.x(), red.y(), red.z(), 0.5f));
}

// == O2 (REGION UPLOAD): per-batch geometry revision locks =================

namespace {
  // A 1-tetra batch block in the v3 wire form (geometry only, no trailer).
  void appendBatchBlock(QByteArray &bytes, int objectId,
                        const QList<float> &verts, const QList<quint32> &idx)
  {
    appendInt32(bytes, objectId);
    appendInt32(bytes, qint32(verts.size() / 3));
    appendInt32(bytes, qint32(idx.size()));
    for (float v : verts) appendFloat(bytes, v);
    for (quint32 c : idx) bytes.append(reinterpret_cast<const char *>(&c), sizeof(c));
  }

  QByteArray threeBatchBlob(const QList<QList<float>> &verts,
                            const QList<QList<quint32>> &idx)
  {
    QByteArray bytes;
    appendInt32(bytes, 0x3353444D); // MDS3
    appendInt32(bytes, qint32(verts.size()));
    for (int i = 0; i < verts.size(); ++i)
      appendBatchBlock(bytes, 7 + i, verts.at(i), idx.at(i));
    appendFloat(bytes, -10.0f); appendFloat(bytes, -20.0f); appendFloat(bytes, -30.0f);
    appendFloat(bytes, 40.0f); appendFloat(bytes, 50.0f); appendFloat(bytes, 60.0f);
    return bytes;
  }

  QList<QList<float>> tetraBlocks(int count)
  {
    QList<QList<float>> blocks;
    const QList<float> tetra = {
        0.0f, 0.0f, 0.0f,   10.0f, 0.0f, 0.0f,   0.0f, 10.0f, 0.0f,
        0.0f, 0.0f, 10.0f};
    for (int i = 0; i < count; ++i) blocks.append(tetra);
    return blocks;
  }

  QList<QList<quint32>> tetraIndexBlocks(int count)
  {
    QList<QList<quint32>> blocks;
    const QList<quint32> idx = {0, 1, 2,  0, 1, 3,  0, 2, 3,  1, 2, 3};
    for (int i = 0; i < count; ++i) blocks.append(idx);
    return blocks;
  }
}

void PrepareSceneDataTests::batchRevisionsInheritOnSameGeometryReparse()
{
  PrepareSceneData scene;
  const QByteArray blob = threeBatchBlob(tetraBlocks(3), tetraIndexBlocks(3));
  const QList<int> sources{0, 1, 2};
  const QList<QMatrix4x4> ids{QMatrix4x4(), QMatrix4x4(), QMatrix4x4()};
  scene.setModelMeshData(blob, sources, QList<int>{0, 0, 0}, QList<int>{0, 0, 0},
                         sources, QList<int>{0, 0, 0}, QList<int>{1, 1, 1},
                         QList<int>{1, 1, 1}, QList<QVector4D>(),
                         ids, false, false);
  QCOMPARE(scene.modelBatches().size(), 3);
  QCOMPARE(scene.batchVertexRevisions().size(), 3);
  const quint64 gen0 = scene.meshBatchDataGeneration();
  const QList<quint64> rev0 = scene.batchVertexRevisions();

  // Re-parse the SAME blob: identity + geometry bytes unchanged -> revisions
  // inherited, generation not bumped.
  scene.setModelMeshData(blob, sources, QList<int>{0, 0, 0}, QList<int>{0, 0, 0},
                         sources, QList<int>{0, 0, 0}, QList<int>{1, 1, 1},
                         QList<int>{1, 1, 1}, QList<QVector4D>(),
                         ids, false, false);
  QCOMPARE(scene.batchVertexRevisions(), rev0);
  QCOMPARE(scene.meshBatchDataGeneration(), gen0);
}

void PrepareSceneDataTests::batchRevisionBumpsOnlyForEditedBatch()
{
  PrepareSceneData scene;
  const QList<int> sources{0, 1, 2};
  const QList<QMatrix4x4> ids{QMatrix4x4(), QMatrix4x4(), QMatrix4x4()};
  scene.setModelMeshData(threeBatchBlob(tetraBlocks(3), tetraIndexBlocks(3)),
                         sources, QList<int>{0, 0, 0}, QList<int>{0, 0, 0},
                         sources, QList<int>{0, 0, 0}, QList<int>{1, 1, 1},
                         QList<int>{1, 1, 1}, QList<QVector4D>(),
                         ids, false, false);
  const QList<quint64> rev0 = scene.batchVertexRevisions();
  QVERIFY(rev0.at(0) != rev0.at(1)); // fresh assignments are unique

  // Edit the MIDDLE batch's geometry (move one vertex), re-encode.
  auto blocks = tetraBlocks(3);
  blocks[1][0] = 3.0f; // first vertex x: 0 -> 3
  scene.setModelMeshData(threeBatchBlob(blocks, tetraIndexBlocks(3)),
                         sources, QList<int>{0, 0, 0}, QList<int>{0, 0, 0},
                         sources, QList<int>{0, 0, 0}, QList<int>{1, 1, 1},
                         QList<int>{1, 1, 1}, QList<QVector4D>(),
                         ids, false, false);
  const QList<quint64> rev1 = scene.batchVertexRevisions();
  QCOMPARE(rev1.at(0), rev0.at(0)); // untouched batch inherits
  QVERIFY(rev1.at(1) != rev0.at(1)); // edited batch bumps
  QCOMPARE(rev1.at(2), rev0.at(2)); // untouched batch inherits
  QVERIFY(scene.meshBatchDataGeneration() > 0);
}

void PrepareSceneDataTests::batchRevisionBumpsOnColorChange()
{
  // The vertex color is baked into the VB bytes; an extruder recolor must
  // bump the batch revision even though the geometry bytes are identical.
  PrepareSceneData scene;
  const QByteArray blob = threeBatchBlob(tetraBlocks(2), tetraIndexBlocks(2));
  const QList<int> sources{0, 1};
  const QList<QMatrix4x4> ids{QMatrix4x4(), QMatrix4x4()};
  const QVector4D red(1.0f, 0.0f, 0.0f, 1.0f);
  const QVector4D green(0.0f, 1.0f, 0.0f, 1.0f);
  scene.setModelMeshData(blob, sources, QList<int>{0, 0}, QList<int>{0, 0},
                         sources, QList<int>{0, 0}, QList<int>{1, 1},
                         QList<int>{1, 1}, QList<QVector4D>{red, red},
                         ids, false, false);
  const QList<quint64> rev0 = scene.batchVertexRevisions();
  scene.setModelMeshData(blob, sources, QList<int>{0, 0}, QList<int>{0, 0},
                         sources, QList<int>{0, 0}, QList<int>{1, 2},
                         QList<int>{1, 1}, QList<QVector4D>{red, green},
                         ids, false, false);
  const QList<quint64> rev1 = scene.batchVertexRevisions();
  QCOMPARE(rev1.at(0), rev0.at(0));
  QVERIFY(rev1.at(1) != rev0.at(1)); // recolored batch bumps
}

void PrepareSceneDataTests::batchRevisionFollowsIdentityAcrossReorder()
{
  // Re-encode the SAME two (identity, geometry) pairs in swapped positional
  // order: revisions must follow the identity, not the position.
  PrepareSceneData scene;
  auto blocks = tetraBlocks(2);
  auto idx = tetraIndexBlocks(2);
  // Make the two geometries distinct so identity -> bytes mapping matters.
  blocks[1][0] = 5.0f;
  const QList<int> sources{0, 1};
  const QList<QMatrix4x4> ids{QMatrix4x4(), QMatrix4x4()};
  scene.setModelMeshData(threeBatchBlob(blocks, idx),
                         sources, QList<int>{0, 0}, QList<int>{0, 0},
                         sources, QList<int>{0, 0}, QList<int>{1, 1},
                         QList<int>{1, 1}, QList<QVector4D>(),
                         ids, false, false);
  const QList<quint64> rev0 = scene.batchVertexRevisions();

  // Swapped order: identity 1's geometry block first, identity 0's second.
  QByteArray swapped;
  appendInt32(swapped, 0x3353444D);
  appendInt32(swapped, 2);
  appendBatchBlock(swapped, 8, blocks.at(1), idx.at(1));
  appendBatchBlock(swapped, 7, blocks.at(0), idx.at(0));
  appendFloat(swapped, -10.0f); appendFloat(swapped, -20.0f); appendFloat(swapped, -30.0f);
  appendFloat(swapped, 40.0f); appendFloat(swapped, 50.0f); appendFloat(swapped, 60.0f);
  scene.setModelMeshData(swapped,
                         QList<int>{1, 0}, QList<int>{0, 0}, QList<int>{0, 0},
                         QList<int>{0, 1},
                         QList<int>{0, 0}, QList<int>{1, 1},
                         QList<int>{1, 1}, QList<QVector4D>(),
                         ids, false, false);
  const QList<quint64> rev1 = scene.batchVertexRevisions();
  // Position 0 now holds identity (1,0): it must carry identity 1's old
  // revision (rev0.at(1)); position 1 carries identity 0's (rev0.at(0)).
  QCOMPARE(rev1.at(0), rev0.at(1));
  QCOMPARE(rev1.at(1), rev0.at(0));
}

// ── Batch 4B: crease-aware smooth vertex normals ───────────────────────────
// Behavioral lock for the generator the instanced model path shades with:
// a cube keeps crisp per-face normals at its corners (no 90 deg smear), a
// tessellated cylinder averages its side-strip normals (smooth barrel) while
// the cap rim stays crisp, every output normal is unit length, and the
// MeshChunk::create factory remaps the index buffer onto the split vertex
// space (positions/indices/normals stay mutually consistent).

namespace
{
  // Indexed unit cube at the origin: 8 shared corner vertices, 12 triangles.
  // Corners deliberately SHARED across the three faces of each cube corner --
  // that sharing is exactly what the crease splitter must break so the
  // corner normals do not smear into a diagonal.
  void buildIndexedCube(std::vector<float> &positions,
                        std::vector<quint32> &indices)
  {
    const float v[8][3] = {
        {0.f, 0.f, 0.f}, {1.f, 0.f, 0.f}, {1.f, 1.f, 0.f}, {0.f, 1.f, 0.f},
        {0.f, 0.f, 1.f}, {1.f, 0.f, 1.f}, {1.f, 1.f, 1.f}, {0.f, 1.f, 1.f},
    };
    for (const auto &p : v) {
      positions.push_back(p[0]);
      positions.push_back(p[1]);
      positions.push_back(p[2]);
    }
    // 6 faces x 2 CCW triangles (outward winding).
    const quint32 faces[6][4] = {
        {0, 3, 2, 1}, // -Z
        {4, 5, 6, 7}, // +Z
        {0, 1, 5, 4}, // -Y
        {2, 3, 7, 6}, // +Y
        {0, 4, 7, 3}, // -X
        {1, 2, 6, 5}, // +X
    };
    for (const auto &f : faces) {
      for (const quint32 tri[3] = {f[0], f[1], f[2]}; true;) {
        indices.push_back(tri[0]);
        indices.push_back(tri[1]);
        indices.push_back(tri[2]);
        break;
      }
      indices.push_back(f[0]);
      indices.push_back(f[2]);
      indices.push_back(f[3]);
    }
  }

  // N-sided tube along +Y (r=1, y in [0,1]) with two triangulated caps, all
  // rim vertices SHARED between side strip and caps (the worst case for a
  // naive averaging normal generator: the cap rim would smear half-way
  // between +Y and the radial direction).
  void buildSharedRimCylinder(int sides,
                              std::vector<float> &positions,
                              std::vector<quint32> &indices)
  {
    for (int i = 0; i < sides; ++i) {
      const float a = 2.f * float(M_PI) * float(i) / float(sides);
      positions.push_back(std::cos(a));
      positions.push_back(0.f);
      positions.push_back(std::sin(a));
      positions.push_back(std::cos(a));
      positions.push_back(1.f);
      positions.push_back(std::sin(a));
    }
    const quint32 bottomCenter = quint32(positions.size() / 3);
    positions.push_back(0.f);
    positions.push_back(0.f);
    positions.push_back(0.f);
    const quint32 topCenter = quint32(positions.size() / 3);
    positions.push_back(0.f);
    positions.push_back(1.f);
    positions.push_back(0.f);
    for (int i = 0; i < sides; ++i) {
      const quint32 b0 = quint32(i * 2);
      const quint32 b1 = quint32(((i + 1) % sides) * 2);
      const quint32 t0 = b0 + 1;
      const quint32 t1 = b1 + 1;
      // Side strip (outward: cross products verified +radial at angle 0).
      indices.push_back(b0); indices.push_back(t1); indices.push_back(b1);
      indices.push_back(b0); indices.push_back(t0); indices.push_back(t1);
      // Bottom cap (down) + top cap (up), sharing the SAME rim vertices.
      indices.push_back(bottomCenter); indices.push_back(b0); indices.push_back(b1);
      indices.push_back(topCenter); indices.push_back(t1); indices.push_back(t0);
    }
  }
}

void PrepareSceneDataTests::smoothNormalsCubeKeepsCrispCorners()
{
  std::vector<float> positions;
  std::vector<quint32> indices;
  buildIndexedCube(positions, indices);
  std::vector<float> normals;
  const qsizetype appended = OWzx::SmoothNormals::computeCreaseAwareNormals(
      positions, indices, normals);
  QVERIFY(appended > 0);

  // Every triangle corner was remapped onto the post-split vertex space.
  const quint32 outVertCount = quint32(positions.size() / 3);
  for (const quint32 idx : indices)
    QVERIFY2(idx < outVertCount, "index out of range after crease split");

  // A cube corner shared by three orthogonal faces must split into three
  // vertices whose normals are the AXIS normals (|dot| against the two
  // non-face axes stays ~0; the face axis ~1). Corner (1,1,1) region:
  // find every split vertex at position (1,1,1) and require an exact
  // axis-aligned normal set {+X, +Y, +Z}.
  QList<int> axisHits;
  for (quint32 v = 0; v < outVertCount; ++v) {
    const float x = positions[size_t(v) * 3 + 0];
    const float y = positions[size_t(v) * 3 + 1];
    const float z = positions[size_t(v) * 3 + 2];
    if (!qFuzzyCompare(x, 1.0f) || !qFuzzyCompare(y, 1.0f)
        || !qFuzzyCompare(z, 1.0f))
      continue;
    const float nx = normals[size_t(v) * 3 + 0];
    const float ny = normals[size_t(v) * 3 + 1];
    const float nz = normals[size_t(v) * 3 + 2];
    if (qFuzzyCompare(nx, 1.0f) && qFuzzyIsNull(ny) && qFuzzyIsNull(nz))
      axisHits.append(0);
    else if (qFuzzyIsNull(nx) && qFuzzyCompare(ny, 1.0f) && qFuzzyIsNull(nz))
      axisHits.append(1);
    else if (qFuzzyIsNull(nx) && qFuzzyIsNull(ny) && qFuzzyCompare(nz, 1.0f))
      axisHits.append(2);
  }
  QCOMPARE(axisHits.size(), 3);
  std::sort(axisHits.begin(), axisHits.end());
  QCOMPARE(axisHits.at(0), 0);
  QCOMPARE(axisHits.at(1), 1);
  QCOMPARE(axisHits.at(2), 2);
}

void PrepareSceneDataTests::smoothNormalsCylinderSmoothsSidesNotRim()
{
  constexpr int kSides = 12; // 30 deg dihedral on the barrel -> smooth strip
  std::vector<float> positions;
  std::vector<quint32> indices;
  buildSharedRimCylinder(kSides, positions, indices);
  std::vector<float> normals;
  OWzx::SmoothNormals::computeCreaseAwareNormals(positions, indices, normals);

  const quint32 outVertCount = quint32(positions.size() / 3);
  // Behavioral lock: the tube is a straight prism, so the BARREL split of a
  // rim vertex is exactly radial-out (ny ~ 0, nx/nz match the vertex angle),
  // while the CAP split of the SAME source vertex points straight down
  // (ny ~ -1). A naive averaging generator produces ONE smeared normal
  // half-way between radial and -Y and fails both conditions per rim vertex.
  std::vector<bool> radialSeen(size_t(kSides), false);
  std::vector<bool> capSeen(size_t(kSides), false);
  for (quint32 v = 0; v < outVertCount; ++v) {
    const float x = positions[size_t(v) * 3 + 0];
    const float y = positions[size_t(v) * 3 + 1];
    const float z = positions[size_t(v) * 3 + 2];
    const float nx = normals[size_t(v) * 3 + 0];
    const float ny = normals[size_t(v) * 3 + 1];
    const float nz = normals[size_t(v) * 3 + 2];
    // Rim splits sit at (cos a, 0, sin a) — only bottom rim (y==0, radius 1).
    if (y > 0.5f)
      continue;
    const float r2 = x * x + z * z;
    if (std::abs(r2 - 1.0f) > 1e-4f)
      continue; // skip the bottom cap center
    int angleIndex = -1;
    for (int i = 0; i < kSides; ++i) {
      const float a = 2.f * float(M_PI) * float(i) / float(kSides);
      if (std::abs(x - std::cos(a)) < 1e-4f
          && std::abs(z - std::sin(a)) < 1e-4f) {
        angleIndex = i;
        break;
      }
    }
    if (angleIndex < 0)
      continue;
    if (std::abs(ny) < 1e-3f && nx * nx + nz * nz > 0.5f) {
      // Barrel split: the two adjacent strip faces average into a smooth
      // RADIAL normal aimed at the segment bisector (cos(15deg) ~ 0.966 dot
      // with the vertex radial). A smeared cap+barrel average would tilt ny
      // below -0.7 and fail this branch.
      const float dotRadial = (nx * x + nz * z); // position is unit radial
      if (dotRadial > 0.9f)
        radialSeen[size_t(angleIndex)] = true;
    } else if (ny < -0.999f) {
      capSeen[size_t(angleIndex)] = true;      // cap: crisp downward
    }
  }
  for (int i = 0; i < kSides; ++i) {
    QVERIFY2(radialSeen[size_t(i)], "rim barrel split missing radial normal");
    QVERIFY2(capSeen[size_t(i)], "rim cap split missing crisp -Y normal");
  }
}

void PrepareSceneDataTests::smoothNormalsAllOutputsUnitLength()
{
  std::vector<float> positions;
  std::vector<quint32> indices;
  buildIndexedCube(positions, indices);
  // Append a degenerate (zero-area) triangle: its corners must still resolve
  // to unit-length normals, never NaN/Inf.
  indices.push_back(0);
  indices.push_back(0);
  indices.push_back(0);
  std::vector<float> normals;
  OWzx::SmoothNormals::computeCreaseAwareNormals(positions, indices, normals);
  QCOMPARE(normals.size(), positions.size());
  for (size_t i = 0; i < normals.size(); i += 3) {
    const float len = std::sqrt(normals[i] * normals[i]
                                + normals[i + 1] * normals[i + 1]
                                + normals[i + 2] * normals[i + 2]);
    QVERIFY2(std::abs(len - 1.0f) < 1e-4f, "normal not unit length");
  }
}

void PrepareSceneDataTests::smoothNormalsNonManifoldEdgeSplitsEveryFace()
{
  // All three normals are within 29 degrees of one another. Only edge
  // multiplicity prevents smoothing, including for the first two faces.
  std::vector<float> positions{0,0,0, 1,0,0, 0,4,0, 0,-4,-1, 0,4,-1};
  std::vector<quint32> indices{0,1,2, 1,0,3, 0,1,4};
  std::vector<float> normals;
  QCOMPARE(OWzx::SmoothNormals::computeCreaseAwareNormals(positions, indices, normals),
           qsizetype(9));
  QCOMPARE(indices, (std::vector<quint32>{0,1,2, 3,4,5, 6,7,8}));
  QCOMPARE(positions, (std::vector<float>{0,0,0, 1,0,0, 0,4,0,
                                          1,0,0, 0,0,0, 0,-4,-1,
                                          0,0,0, 1,0,0, 0,4,-1}));
  QCOMPARE(normals.size(), positions.size());
  const float y[] = {0, -1, 1};
  for (size_t v = 0; v < 9; ++v) {
    const float dy = y[v / 3];
    const float length = std::sqrt(16.f + dy * dy);
    QVERIFY(std::abs(normals[3*v]) < 1e-5f);
    QVERIFY(std::abs(normals[3*v+1] - dy / length) < 1e-5f);
    QVERIFY(std::abs(normals[3*v+2] - 4.f / length) < 1e-5f);
  }
}

void PrepareSceneDataTests::smoothNormalsDegenerateFacePreservesManifoldPair()
{
  // Source 0 is unused. The collinear middle face also touches edge 2-1.
  std::vector<float> positions{9,9,9, 1,0,0, 0,0,0, 0,-4,-1, 0,2,0, 2,0,0};
  std::vector<quint32> indices{2,1,4, 1,2,5, 1,2,3};
  std::vector<float> normals;
  QCOMPARE(OWzx::SmoothNormals::computeCreaseAwareNormals(positions, indices, normals),
           qsizetype(7));
  QCOMPARE(indices, (std::vector<quint32>{0,1,2, 3,4,5, 1,0,6}));
  QCOMPARE(positions, (std::vector<float>{0,0,0, 1,0,0, 0,2,0,
                                          1,0,0, 0,0,0, 2,0,0, 0,-4,-1}));
  QCOMPARE(normals.size(), positions.size());
  // Shared endpoints accumulate the unnormalized cross products (0,-1,6).
  const float a = 1.f / std::sqrt(37.f);
  const float b = 1.f / std::sqrt(17.f);
  const float expected[] = {0,-a,6*a, 0,-a,6*a, 0,0,1,
                            0,1,0, 0,1,0, 0,1,0, 0,-b,4*b};
  for (size_t i = 0; i < normals.size(); ++i)
    QVERIFY(std::abs(normals[i] - expected[i]) < 1e-5f);
}

void PrepareSceneDataTests::smoothNormalsHighValencePointContactKeepsPatches()
{
  // Each planar wedge consists of two smooth triangles. Gaps separate
  // wedges, so even identical normals must stay split at the origin.
  constexpr quint32 patches = 512;
  std::vector<float> positions{0,0,0};
  std::vector<quint32> indices;
  std::vector<quint32> expected;
  for (quint32 i = 0; i < patches; ++i) {
    for (quint32 j = 0; j < 3; ++j) {
      const float angle = float(4*i + j) * 6.283185307f / (4 * patches);
      positions.insert(positions.end(), {std::cos(angle), std::sin(angle), 0.f});
    }
    const quint32 v = 3*i + 1;
    indices.insert(indices.end(), {0, v, v+1});
    expected.insert(expected.end(), {3*i, 3*i+1, 3*i+2});
  }
  // Revisit every patch after all center splits have been allocated.
  for (quint32 i = 0; i < patches; ++i) {
    indices.insert(indices.end(), {0, 3*i+2, 3*i+3});
    expected.insert(expected.end(), {3*i, 3*i+2, 3*patches+i});
  }
  const auto sourcePositions = positions;
  const auto sourceIndices = indices;
  std::vector<float> normals;
  QCOMPARE(OWzx::SmoothNormals::computeCreaseAwareNormals(positions, indices, normals),
           qsizetype(4 * patches));
  QCOMPARE(indices, expected);
  QCOMPARE(positions.size(), size_t(12 * patches));
  QCOMPARE(normals.size(), positions.size());
  for (size_t c = 0; c < indices.size(); ++c) {
    for (size_t axis = 0; axis < 3; ++axis) {
      const size_t offset = 3 * indices[c] + axis;
      QCOMPARE(positions[offset], sourcePositions[3 * sourceIndices[c] + axis]);
      QVERIFY(std::abs(normals[offset] - (axis == 2 ? 1.f : 0.f)) < 1e-5f);
    }
  }
}

void PrepareSceneDataTests::meshChunkCreateProducesNormalsAndConsistentIndices()
{
  // End-to-end through the factory the render path actually calls: normals
  // sized to the post-split positions and every index inside the vertex
  // range (the GPU upload + pick BVH consume exactly these arrays).
  std::vector<float> positions;
  std::vector<quint32> indices;
  buildIndexedCube(positions, indices);
  PrepareSceneData::ModelBounds bounds{0.f, 0.f, 0.f, 1.f, 1.f, 1.f};
  const std::array<double, 16> identity{};
  const auto chunk = OWzx::MeshChunk::create(7, nullptr, identity, false,
                                             std::move(positions),
                                             std::move(indices), bounds, true);
  QVERIFY(!chunk->isEmpty());
  QCOMPARE(chunk->normals.size(), chunk->positions.size());
  const quint32 vertCount = quint32(chunk->vertexCount());
  QVERIFY(vertCount > 8); // crease split appended corner duplicates
  for (const quint32 idx : chunk->indices)
    QVERIFY(idx < vertCount);
}

void PrepareSceneDataTests::lod1PreservesSlitBorderNormalsAndCurvature()
{
  // 1. Threshold gate: a 200k-triangle mesh (above the old 150k grid threshold
  //    but well below the new 1.2M threshold) must stay at full-precision LOD0
  //    and report hasLod1() == false so the renderer never churns GPU cache state.
  {
    std::vector<float> pos;
    std::vector<quint32> idx;
    const int nx = 320, ny = 320; // 204,800 triangles
    pos.reserve(size_t((nx + 1) * (ny + 1)) * 3);
    for (int y = 0; y <= ny; ++y)
      for (int x = 0; x <= nx; ++x) {
        pos.push_back(float(x) * 0.2f);
        pos.push_back(0.0f);
        pos.push_back(float(y) * 0.2f);
      }
    idx.reserve(size_t(nx * ny) * 6);
    for (int y = 0; y < ny; ++y)
      for (int x = 0; x < nx; ++x) {
        const quint32 a = quint32(y * (nx + 1) + x);
        const quint32 b = a + 1;
        const quint32 c = a + quint32(nx + 1);
        const quint32 d = c + 1;
        idx.push_back(a); idx.push_back(c); idx.push_back(b);
        idx.push_back(b); idx.push_back(c); idx.push_back(d);
      }
    const PrepareSceneData::ModelBounds bounds{0.f, 0.f, 0.f, 64.f, 0.f, 64.f};
    const auto lod = OWzx::buildInteractiveLod1(pos, {}, idx, bounds);
    QVERIFY2(lod.empty(), "200k-tri mesh must remain at full LOD0 under default threshold");
  }

  // 2. Thin slit (0.4 mm gap) + locked open borders + 90-degree crease normals:
  //    buildInteractiveLod1 must simplify interior flat grids without bridging
  //    across the narrow slit, moving open-border vertices, or borrowing
  //    perpendicular crease normals.
  {
    std::vector<float> pos;
    std::vector<float> nrm;
    std::vector<quint32> idx;
    const int gx = 16, gz = 16; // 512 triangles per half-plate

    auto appendPlate = [&](float xStart, float xEnd) {
      const quint32 base = quint32(pos.size() / 3);
      for (int iz = 0; iz <= gz; ++iz) {
        for (int ix = 0; ix <= gx; ++ix) {
          const float u = float(ix) / float(gx);
          const float v = float(iz) / float(gz);
          pos.push_back(xStart + (xEnd - xStart) * u);
          pos.push_back(10.0f);
          pos.push_back(100.0f * v);
          nrm.push_back(0.0f);
          nrm.push_back(1.0f);
          nrm.push_back(0.0f);
        }
      }
      for (int iz = 0; iz < gz; ++iz) {
        for (int ix = 0; ix < gx; ++ix) {
          const quint32 a = base + quint32(iz * (gx + 1) + ix);
          const quint32 b = a + 1;
          const quint32 c = a + quint32(gx + 1);
          const quint32 d = c + 1;
          idx.push_back(a); idx.push_back(c); idx.push_back(b);
          idx.push_back(b); idx.push_back(c); idx.push_back(d);
        }
      }
    };

    // Left plate: X in [0, 49.8], Right plate: X in [50.2, 100.0] -> 0.4 mm slit
    appendPlate(0.0f, 49.8f);
    appendPlate(50.2f, 100.0f);

    // Add a vertical crease wall along X = 49.8 with perpendicular normal (+1,0,0)
    // using split vertices (matching SmoothNormals::computeCreaseAwareNormals).
    const quint32 wallBase = quint32(pos.size() / 3);
    for (int iz = 0; iz <= gz; ++iz) {
      const float z = 100.0f * float(iz) / float(gz);
      for (int iy = 0; iy <= 4; ++iy) {
        const float y = 10.0f - 2.0f * float(iy) / 4.0f;
        pos.push_back(49.8f); pos.push_back(y); pos.push_back(z);
        nrm.push_back(1.0f);  nrm.push_back(0.0f); nrm.push_back(0.0f);
      }
    }
    for (int iz = 0; iz < gz; ++iz) {
      for (int iy = 0; iy < 4; ++iy) {
        const quint32 a = wallBase + quint32(iz * 5 + iy);
        const quint32 b = a + 1;
        const quint32 c = a + 5;
        const quint32 d = c + 1;
        idx.push_back(a); idx.push_back(b); idx.push_back(c);
        idx.push_back(b); idx.push_back(d); idx.push_back(c);
      }
    }

    const PrepareSceneData::ModelBounds bounds{0.f, 8.f, 0.f, 100.f, 10.f, 100.f};
    const auto lod = OWzx::buildInteractiveLod1(pos, nrm, idx, bounds, 80, 300, 0.0025f);
    QVERIFY2(!lod.empty() && lod.size() < (idx.size() * 7) / 10,
             qPrintable(QString("expected >=30%% reduction, got %1/%2").arg(lod.size()).arg(idx.size())));
    QCOMPARE(lod.size() % 3, size_t(0));

    const size_t vcount = pos.size() / 3;
    for (size_t i = 0; i < lod.size(); i += 3) {
      const quint32 a = lod[i], b = lod[i + 1], c = lod[i + 2];
      QVERIFY(a < vcount && b < vcount && c < vcount);
      const float xa = pos[size_t(a) * 3], xb = pos[size_t(b) * 3], xc = pos[size_t(c) * 3];
      const bool anyLeft = (xa < 50.0f) || (xb < 50.0f) || (xc < 50.0f);
      const bool anyRight = (xa > 50.0f) || (xb > 50.0f) || (xc > 50.0f);
      QVERIFY2(!(anyLeft && anyRight), "LOD1 must never bridge triangles across the 0.4 mm slit");

      // Every triangle must keep consistent corner normals (never mix top-face
      // normal (0,1,0) with vertical crease-wall normal (1,0,0)).
      const float naY = nrm[size_t(a) * 3 + 1];
      const float nbY = nrm[size_t(b) * 3 + 1];
      const float ncY = nrm[size_t(c) * 3 + 1];
      QVERIFY2((naY > 0.9f && nbY > 0.9f && ncY > 0.9f)
                   || (naY < 0.1f && nbY < 0.1f && ncY < 0.1f),
               "LOD1 must not mix perpendicular crease normals across vertices");
    }
  }

  // 3. Dense curved sphere simplifies cleanly within geometric error tolerance
  //    with outward winding preserved.
  {
    const int rings = 48, sectors = 96; // ~9,000 triangles
    constexpr float kRadius = 50.0f;
    std::vector<float> pos;
    std::vector<float> nrm;
    std::vector<quint32> idx;
    for (int r = 0; r <= rings; ++r) {
      const float phi = float(M_PI) * float(r) / float(rings);
      const float y = std::cos(phi);
      const float sinPhi = std::sin(phi);
      for (int s = 0; s <= sectors; ++s) {
        const float theta = 2.0f * float(M_PI) * float(s) / float(sectors);
        const float x = sinPhi * std::cos(theta);
        const float z = sinPhi * std::sin(theta);
        pos.push_back(x * kRadius); pos.push_back(y * kRadius); pos.push_back(z * kRadius);
        nrm.push_back(x); nrm.push_back(y); nrm.push_back(z);
      }
    }
    for (int r = 0; r < rings; ++r) {
      for (int s = 0; s < sectors; ++s) {
        const quint32 a = quint32(r * (sectors + 1) + s);
        const quint32 b = a + 1;
        const quint32 c = a + quint32(sectors + 1);
        const quint32 d = c + 1;
        if (r > 0) { idx.push_back(a); idx.push_back(b); idx.push_back(c); }
        if (r < rings - 1) { idx.push_back(b); idx.push_back(d); idx.push_back(c); }
      }
    }
    const PrepareSceneData::ModelBounds bounds{-kRadius, -kRadius, -kRadius, kRadius, kRadius, kRadius};
    const auto lod = OWzx::buildInteractiveLod1(pos, nrm, idx, bounds, 1500, 3000, 0.0025f);
    QVERIFY2(!lod.empty() && lod.size() < (idx.size() * 7) / 10, "dense sphere should simplify by >=30%");
    float maxRadialError = 0.0f;
    for (size_t i = 0; i < lod.size(); i += 3) {
      const auto v = [&](quint32 vi) {
        return QVector3D(pos[size_t(vi) * 3], pos[size_t(vi) * 3 + 1], pos[size_t(vi) * 3 + 2]);
      };
      const QVector3D a = v(lod[i]), b = v(lod[i + 1]), c = v(lod[i + 2]);
      const QVector3D centroid = (a + b + c) / 3.0f;
      const QVector3D faceN = QVector3D::crossProduct(b - a, c - a);
      QVERIFY2(QVector3D::dotProduct(faceN, centroid) > -1e-3f, "simplified sphere must not invert triangles");
      maxRadialError = std::max(maxRadialError, std::abs(centroid.length() - kRadius));
    }
    QVERIFY2(maxRadialError < 0.5f, qPrintable(QString("radial error too high: %1 mm").arg(maxRadialError)));
  }

  // 4. Out-of-range index returns empty safely.
  {
    std::vector<float> pos(60, 0.0f);
    for (size_t i = 0; i < 20; ++i) pos[i * 3] = float(i);
    std::vector<quint32> bad(300, 0u);
    bad[0] = 999u;
    const auto lod = OWzx::buildInteractiveLod1(pos, {}, bad, {0.f, 0.f, 0.f, 20.f, 1.f, 1.f}, 20, 30);
    QVERIFY(lod.empty());
  }
}

void PrepareSceneDataTests::meshChunkCreateClearsDataOnInvalidIndices()
{
  std::vector<float> positions = {0.f, 0.f, 0.f,  1.f, 0.f, 0.f,  0.f, 1.f, 0.f};
  std::vector<quint32> badIndices = {0u, 1u, 99u};
  PrepareSceneData::ModelBounds bounds{0.f, 0.f, 0.f, 1.f, 1.f, 0.f};
  const std::array<double, 16> identity{};
  const auto chunk = OWzx::MeshChunk::create(8, nullptr, identity, false,
                                             std::move(positions),
                                             std::move(badIndices), bounds, false);
  QVERIFY(chunk->isEmpty());
  QVERIFY(chunk->positions.empty());
  QVERIFY(chunk->indices.empty());
  QVERIFY(chunk->normals.empty());
  QCOMPARE(chunk->positions.capacity(), std::vector<float>().capacity());
}

// ── Batch 4B: multi-plate bed texture + cached 3D bed mesh ────────────────
// Locks the pure layout layer the BedGridPass consumes: the branded bed
// texture quad batch covers EVERY plate origin (distinct spans), the bake
// key ignores the active-plate index (a switch never re-bakes) but reacts
// to layout/STL changes, and the all-plates bake emits per-plate draw
// ranges re-centered on each plate without touching the base arrays.

namespace
{
  QVector<float> plateOffsetsFor(int plateCount, float bedWidth, float bedDepth)
  {
    QVector<float> xs(plateCount);
    QVector<float> zs(plateCount);
    for (int p = 0; p < plateCount; ++p)
      PrepareSceneData::plateGridOffset(p, plateCount, bedWidth, bedDepth, xs[p], zs[p]);
    return xs + zs;
  }

  bool approx(float a, float b, float eps)
  {
    return std::abs(a - b) <= eps;
  }
}

void PrepareSceneDataTests::bedTextureQuadsCoverEveryPlateOrigin()
{
  // 2-plate layout: plate 0 at the base origin, plate 1 one stride right.
  const float bedW = 220.0f;
  const float bedD = 220.0f;
  const int plateCount = 2;
  QVector<float> xs(plateCount);
  QVector<float> zs(plateCount);
  for (int p = 0; p < plateCount; ++p)
    PrepareSceneData::plateGridOffset(p, plateCount, bedW, bedD, xs[p], zs[p]);
  const float originX = 10.0f;
  const float originY = 5.0f;
  const float hoverY = 0.3f;
  const auto quads = OWzx::BedSurfaceLayout::plateQuadVertices(
      xs, zs, bedW, bedD, originX, originY, hoverY);
  QCOMPARE(quads.size(), plateCount * 6);

  // Plate 0 spans [originX, originX + bedW]; plate 1 spans strictly to the
  // right (distinct X spans), same Z band when the stride is row-less.
  float minX0 = 1e30f, maxX0 = -1e30f, minZ0 = 1e30f, maxZ0 = -1e30f;
  float minX1 = 1e30f, maxX1 = -1e30f, minZ1 = 1e30f, maxZ1 = -1e30f;
  for (int i = 0; i < 6; ++i) {
    minX0 = std::min(minX0, quads[i].x); maxX0 = std::max(maxX0, quads[i].x);
    minZ0 = std::min(minZ0, quads[i].z); maxZ0 = std::max(maxZ0, quads[i].z);
    minX1 = std::min(minX1, quads[6 + i].x); maxX1 = std::max(maxX1, quads[6 + i].x);
    minZ1 = std::min(minZ1, quads[6 + i].z); maxZ1 = std::max(maxZ1, quads[6 + i].z);
  }
  QVERIFY2(approx(minX0, originX, 1e-3f) && approx(maxX0, originX + bedW, 1e-3f),
           "plate 0 quad must cover the plate-0 X span");
  QVERIFY2(approx(minZ0, originY, 1e-3f) && approx(maxZ0, originY + bedD, 1e-3f),
           "plate 0 quad must cover the plate-0 Z span");
  QVERIFY2(minX1 >= maxX0 - 1e-3f,
           "plate 1 quad must start at or beyond plate 0's right edge");
  QVERIFY2(approx(maxX1, originX + xs[1] + bedW, 1e-3f),
           "plate 1 quad must cover the plate-1 X span");
  QVERIFY2(approx(minZ1, originY + zs[1], 1e-3f),
           "plate 1 quad must cover the plate-1 Z origin");
  // All vertices ride the shared hover plane.
  for (const auto &v : quads)
    QCOMPARE(v.y, hoverY);
}

void PrepareSceneDataTests::bedModelBakeKeySurvivesPlateSwitchAndRebakesOnLayoutChange()
{
  const qint64 generation = 7;
  const quint64 keyPlate0 = OWzx::BedSurfaceLayout::bedModelBakeKey(
      generation, 2, 220.0f, 220.0f, 0.0f, 0.0f);
  // The active-plate index is NOT an input: switching 0 -> 1 keeps the key.
  const quint64 keyPlate0Again = OWzx::BedSurfaceLayout::bedModelBakeKey(
      generation, 2, 220.0f, 220.0f, 0.0f, 0.0f);
  QCOMPARE(keyPlate0, keyPlate0Again);
  QVERIFY2(!OWzx::BedSurfaceLayout::shouldRebakeBedModel(keyPlate0, keyPlate0Again),
           "a plate switch must NOT re-bake the cached bed mesh");

  // A different generation (new STL) or layout (plate count / bed size /
  // origin) forces a re-bake; nothing resident (0) always bakes.
  QVERIFY2(OWzx::BedSurfaceLayout::shouldRebakeBedModel(0, keyPlate0),
           "a non-resident bake must always run");
  QVERIFY2(OWzx::BedSurfaceLayout::shouldRebakeBedModel(keyPlate0, keyPlate0 + 1),
           "any key change must re-bake");
  const quint64 keyThreePlates = OWzx::BedSurfaceLayout::bedModelBakeKey(
      generation, 3, 220.0f, 220.0f, 0.0f, 0.0f);
  QVERIFY2(keyThreePlates != keyPlate0,
           "a plate-count change must change the bake key");
  const quint64 keyOtherGen = OWzx::BedSurfaceLayout::bedModelBakeKey(
      generation + 1, 2, 220.0f, 220.0f, 0.0f, 0.0f);
  QVERIFY2(keyOtherGen != keyPlate0,
           "an STL generation change must change the bake key");
  const quint64 keyOtherOrigin = OWzx::BedSurfaceLayout::bedModelBakeKey(
      generation, 2, 220.0f, 220.0f, 0.0f, 12.0f);
  QVERIFY2(keyOtherOrigin != keyPlate0,
           "a bed-origin change must change the bake key");
}

void PrepareSceneDataTests::bedModelBakeCoversEveryPlateWithoutReparse()
{
  // A tiny "STL": one triangle at a known raw position (raw X span [0,10],
  // Z span [0,4]). The all-plates bake must emit one copy per plate,
  // re-centered on each plate's grid origin, with per-plate draw ranges --
  // derived purely from the CACHED base arrays (no stream re-parse).
  QVector<float> base = {0.f, 1.f, 0.f,
                         10.f, 1.f, 0.f,
                         0.f, 1.f, 4.f};
  const float bedW = 220.0f;
  const float bedD = 220.0f;
  QVector<float> xs(2);
  QVector<float> zs(2);
  for (int p = 0; p < 2; ++p)
    PrepareSceneData::plateGridOffset(p, 2, bedW, bedD, xs[p], zs[p]);
  const auto baked = OWzx::BedSurfaceLayout::bakeBedModelForPlates(
      base, 2, bedW, bedD, 0.0f, 0.0f, xs, zs);
  QCOMPARE(baked.plateFirstVertex.size(), 2);
  QCOMPARE(baked.plateVertexCount.size(), 2);
  QCOMPARE(baked.plateVertexCount.at(0), 3);
  QCOMPARE(baked.plateVertexCount.at(1), 3);
  QCOMPARE(baked.plateFirstVertex.at(1), baked.plateFirstVertex.at(0) + 3);
  QCOMPARE(baked.totalVertexCount(), 6);
  QCOMPARE(baked.normals.size(), 6 * 3);

  // Each copy's X AABB center = plateCenterX = origin + stride + bedW/2
  // (the raw stream spans X [0,10], so the copy spans [pc-5, pc+5]).
  auto copyCenterX = [&](int plate) {
    const int first = baked.plateFirstVertex.at(plate);
    float lo = 1e30f, hi = -1e30f;
    for (int vIdx = 0; vIdx < 3; ++vIdx) {
      const float x = baked.vertices.at((first + vIdx) * 7 + 0);
      lo = std::min(lo, x);
      hi = std::max(hi, x);
    }
    return (lo + hi) * 0.5f;
  };
  QVERIFY2(approx(copyCenterX(0), xs[0] + bedW * 0.5f, 1e-3f),
           "plate 0 copy must re-center onto the plate-0 origin");
  QVERIFY2(approx(copyCenterX(1), xs[1] + bedW * 0.5f, 1e-3f),
           "plate 1 copy must re-center onto the plate-1 origin");
  // The sit offset pins the frame 0.44 below the bed plane.
  QCOMPARE(baked.vertices.at(0 * 7 + 1), 1.0f - 0.44f);
  // The base arrays are untouched (the caller's cache stays valid).
  QCOMPARE(base.size(), 9);
  QCOMPARE(base.at(0), 0.0f);
}


void PrepareSceneDataTests::texturePreviewExtractionFollowsModesAndTransforms()
{
  // ── Payload: a 2-triangle quad in volume-local slic3r mm; triangle 0 is
  // painted, triangle 1 not; per-corner UVs ride along (vertex-uv mapping);
  // a 4x4 grayscale height field; the GL chain translates +1 on GL y
  // (the AXES-ROT height axis) so the transform application is observable.
  auto payload = std::make_shared<OWzx::TexturePreviewRenderData>();
  payload->objectIndex = 0;
  payload->volumeIndex = 0;
  payload->volumeId = 42;
  payload->triangles = {
      // triangle 0 (painted)
      0.f, 0.f, 0.f,  10.f, 0.f, 0.f,  10.f, 10.f, 0.f,
      // triangle 1 (unpainted)
      0.f, 0.f, 0.f,  10.f, 10.f, 0.f,  0.f, 10.f, 0.f,
  };
  payload->paintedPerTriangle = {1, 0};
  payload->cornerUv = {
      0.f, 0.f,  0.5f, 0.f,  0.5f, 0.5f,
      0.f, 0.f,  0.5f, 0.5f, 0.f, 0.5f,
  };
  payload->heightPixels = QByteArray(4 * 4, char(200));
  payload->heightWidth = 4;
  payload->heightHeight = 4;
  payload->patchCenter[0] = 5.f;
  payload->patchCenter[1] = 6.f;
  payload->patchCenter[2] = 7.f;
  payload->patchAxis[0] = 0.f;
  payload->patchAxis[1] = 1.f;
  payload->patchAxis[2] = 0.f;
  payload->hasPatchFrame = true;
  {
    QMatrix4x4 chain;
    chain.translate(1.0f, 2.0f, 3.0f); // GL world offset
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        payload->worldGl[r * 4 + c] = float(chain(r, c));
    payload->hasWorldGl = true;
  }

  const QVector<float> uniforms = {
      0.8f,        // [0] depthMm
      12.5f,       // [1] tilingScale
      0.5236f,     // [2] rotationRad (30 deg)
      1.0f, 2.0f,  // [3/4] offset x/y
      1.0f,        // [5] invert
      0.5f,        // [6] midlevel
      2.0f,        // [7] projectionMode (Spherical)
      1.0f,        // [8] uvCheckMode (distortion)
      6.0f,        // [9] checkerFreq
      2.0f,        // [10] texAspect
  };

  PrepareSceneData scene;

  // ── Off: zero vertices, zeroed block. ──
  scene.setTexturePreviewSurface(0, uniforms, 0, 0);
  scene.attachTexturePreviewPayload(payload, 7);
  QVERIFY(scene.texturePreviewVertices().isEmpty());
  QCOMPARE(scene.texturePreviewUniformBlock().heightParams[0], 0.0f);

  // ── Shaded: all 6 triangles-corners drawn with the chain applied. ──
  scene.setTexturePreviewSurface(1, uniforms, 0, 0);
  QCOMPARE(scene.texturePreviewMode(), 1);
  QCOMPARE(scene.texturePreviewRevision(), quint64(7));
  const QVector<float> shaded = scene.texturePreviewVertices();
  QVERIFY2(!shaded.isEmpty(), "Shaded must emit the whole soup");
  QCOMPARE(shaded.size(), 2 * 18); // 2 triangles x 3 corners x 6 floats
  // Triangle 1's first corner: volume-local (0,0,0) -> GL world (1,2,3).
  const int tri1First = 1 * 18;
  QCOMPARE(shaded.at(tri1First + 0), 1.0f);
  QCOMPARE(shaded.at(tri1First + 1), 2.0f);
  QCOMPARE(shaded.at(tri1First + 2), 3.0f);
  // Painted triangle corners carry weight 1 + their corner uv; unpainted 0.
  QCOMPARE(shaded.at(5), 1.0f); // triangle 0, corner 0 weight
  QCOMPARE(shaded.at(3), 0.0f); // triangle 0, corner 0 uv.x
  QCOMPARE(shaded.at(4), 0.0f);
  // Triangle-major, 6 floats per vertex: triangle 1 corner 1 starts at
  // (1*3 + 1) * 6 = 24; uv.x at +3, weight at +5.
  QCOMPARE(shaded.at(24 + 3), 0.5f); // triangle 1 corner 1 uv.x (from the payload)
  QCOMPARE(shaded.at(24 + 5), 0.0f); // triangle 1 corner 1 weight (unpainted)

  // ── Uniform block contract. ──
  const auto &block = scene.texturePreviewUniformBlock();
  QCOMPARE(block.heightParams[0], 0.8f);   // depth
  QCOMPARE(block.heightParams[1], 12.5f);  // tiling
  QCOMPARE(block.heightParams[2], 0.5236f);
  QCOMPARE(block.heightParams[3], 2.0f);   // texAspect
  QCOMPARE(block.shadingParams[0], 1.0f);  // invert
  QCOMPARE(block.shadingParams[1], 0.5f);  // midlevel
  QCOMPARE(block.shadingParams[2], 1.0f);  // uvCheckMode distortion
  QCOMPARE(block.shadingParams[3], 6.0f);  // checkerFreq
  QCOMPARE(block.texAnchor[0], 1.0f);      // world anchor = chain translation
  QCOMPARE(block.texAnchor[1], 2.0f);
  QCOMPARE(block.texAnchor[2], 3.0f);
  QCOMPARE(block.texAnchor[3], 1.0f);      // hasPatchFrame
  QCOMPARE(block.patchCenter[0], 5.0f);
  QCOMPARE(block.patchAxis[1], 1.0f);
  QCOMPARE(block.misc[0], 4.0f);           // height width/height to the shader
  QCOMPARE(block.misc[1], 4.0f);

  const auto generation = scene.texturePreviewGeometryGeneration();
  const auto signature = scene.texturePreviewSignature();
  auto changed = uniforms;
  changed[0] = 1.25f;
  scene.setTexturePreviewSurface(1, changed, 0, 0);
  QCOMPARE(scene.texturePreviewGeometryGeneration(), generation);
  QVERIFY(scene.texturePreviewSignature() != signature);
  QCOMPARE(scene.texturePreviewUniformBlock().heightParams[0], 1.25f);
  QCOMPARE(scene.texturePreviewVertices().constData(), shaded.constData());
  auto replacement = std::make_shared<OWzx::TexturePreviewRenderData>(*payload);
  replacement->heightPixels.fill(char(127));
  scene.attachTexturePreviewPayload(replacement, 7);
  QVERIFY(scene.texturePreviewGeometryGeneration() != generation);
  QCOMPARE(scene.texturePreviewPayload().get(), replacement.get());

  // ── UVCheck: painted triangles only. ──
  scene.setTexturePreviewSurface(2, uniforms, 0, 0);
  const QVector<float> check = scene.texturePreviewVertices();
  QCOMPARE(check.size(), 18); // painted triangle only
  QCOMPARE(check.at(5), 1.0f);

  // ── PaintMask: the displaced-surface pass draws nothing (the kind-4
  // paint overlay channel owns that view). ──
  scene.setTexturePreviewSurface(3, uniforms, 0, 0);
  QVERIFY(scene.texturePreviewVertices().isEmpty());

  // ── Detached payload (revision 0) clears the surface. ──
  scene.setTexturePreviewSurface(1, uniforms, 0, 0);
  scene.attachTexturePreviewPayload(nullptr, 0);
  QVERIFY(scene.texturePreviewVertices().isEmpty());
  QCOMPARE(scene.texturePreviewRevision(), quint64(0));

  // ── Target-keyed bus: a payload published for another volume is ignored
  // by the sync's pull contract (the extraction only sees what it is given,
  // so this locks the bus keying itself). ──
  OWzx::TexturePreviewBus::instance().publish(3, 4, payload, 9);
  const auto sample = OWzx::TexturePreviewBus::instance().latest(3, 4);
  QCOMPARE(sample.revision, quint64(9));
  QCOMPARE(sample.data->volumeId, quint64(42));
  QVERIFY(OWzx::TexturePreviewBus::instance().latest(0, 0).revision == 0);
  OWzx::TexturePreviewBus::instance().clearAll();
}

QTEST_MAIN(PrepareSceneDataTests)
#include "PrepareSceneDataTests.moc"
