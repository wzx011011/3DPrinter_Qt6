// PerfBench — stage-level headless benchmark for the OWzx perf evaluation
// (docs/perf-baseline.md, scripts/perf/). Runs the REAL service pipeline
// (ProjectService -> meshData -> PrepareSceneData -> ObjectPicking,
// SliceService, PreviewViewModel gcode parse) against the synthetic
// benchmark models and reports per-stage wall time + process memory.
//
// Not part of the pass/fail verify gate: invoke via
//   scripts/perf/run_stage_bench.ps1
// which sets OWZX_PERF_LOG=1, or run the exe directly with
//   OWZX_PERF_LOG=1 PERF_BENCH_MODELS_DIR=... ./PerfBench
// Set PERF_BENCH_HULL=1 to profile a cold arrangement and 3D hull query.
// PERF_BENCH_SCENE_PICK=1 adds an independent prepared-scene ray sweep.
// Use it separately from whole-process memory and slicing measurements.
// PERF_BENCH_EDGE_IDS=1 measures only mesh edge numbering after load.
// PERF_BENCH_SOURCE_INDEX=1 also measures opening the source window for
// a cached single-plate slice. Use separately from peak-memory measurements.
//
// AUTOMOC caveat (see ViewModelSmokeTests CMake comment): single-file QtTest
// with cpp-internal Q_OBJECT — re-run cmake configure after adding slots.
#include <libslic3r/Model.hpp>
#include <libslic3r/ModelArrange.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QSignalSpy>
#include <QtTest>
#include <QtEndian>

#include <array>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/PresetService.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/util/PerfLog.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/rendering/PrepareSceneData.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#elif defined(Q_OS_MACOS)
#include <mach/mach.h>
#elif defined(Q_OS_LINUX)
#include <cstdio>
#include <unistd.h>
#endif

namespace
{

double processMemoryMiB()
{
#ifdef Q_OS_WIN
  PROCESS_MEMORY_COUNTERS counters{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
    return double(counters.WorkingSetSize) / 1048576.0;
#elif defined(Q_OS_MACOS)
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
    return double(info.resident_size) / 1048576.0;
  }
#elif defined(Q_OS_LINUX)
  FILE *f = std::fopen("/proc/self/statm", "r");
  if (f != nullptr) {
    unsigned long sizePages = 0;
    unsigned long residentPages = 0;
    const int parsed = std::fscanf(f, "%lu %lu", &sizePages, &residentPages);
    std::fclose(f);
    if (parsed == 2) {
      const long pageSize = sysconf(_SC_PAGESIZE);
      if (pageSize > 0)
        return double(residentPages) * double(pageSize) / 1048576.0;
    }
  }
#endif
  return -1.0;
}

int batchCountFromMeshData(const QByteArray &meshData)
{
  // Real meshData layout (ProjectService::meshData):
  //   v2/v3 decomposed/indexed: int32 magic 'MDS2' (0x3244534D) or
  //     'MDS3' (0x3353444D), followed by int32 batchCount.
  //   legacy v1 (hand-built blobs only): int32 batchCount directly.
  if (meshData.size() < static_cast<qsizetype>(sizeof(int32_t)))
    return 0;
  int header = 0;
  std::memcpy(&header, meshData.constData(), sizeof(header));
  qsizetype countOffset = 0;
  if (header == 0x3244534D || header == 0x3353444D) { // 'MDS2' / 'MDS3'
    if (meshData.size() < 2 * static_cast<qsizetype>(sizeof(int32_t)))
      return 0;
    countOffset = sizeof(int32_t);
  }
  int count = 0;
  std::memcpy(&count, meshData.constData() + countOffset, sizeof(count));
  return count;
}

void extractTimelineSteps(const std::vector<SliceStepTiming> &timeline,
                          QJsonObject *stepsMsOut,
                          QJsonObject *stepsCountsOut)
{
  if (timeline.empty() || !stepsMsOut || !stepsCountsOut)
    return;
  qint64 doneAtMs = -1;
  for (const auto &entry : timeline) {
    if (entry.key == QLatin1String("done"))
      doneAtMs = entry.firstAtMs;
  }
  for (qsizetype i = 0; i < timeline.size(); ++i) {
    const auto &entry = timeline[i];
    if (entry.key == QLatin1String("done"))
      continue;
    qint64 endAtMs = doneAtMs;
    if (endAtMs < 0) {
      endAtMs = (i + 1 < timeline.size()) ? timeline[i + 1].firstAtMs : entry.firstAtMs;
    } else if (i + 1 < timeline.size() && timeline[i + 1].key != QLatin1String("done")) {
      endAtMs = timeline[i + 1].firstAtMs;
    }
    const double dt = double(qMax<qint64>(0, endAtMs - entry.firstAtMs));
    stepsMsOut->insert(entry.key, stepsMsOut->value(entry.key).toDouble(0.0) + dt);
    stepsCountsOut->insert(entry.key, stepsCountsOut->value(entry.key).toDouble(0.0) + double(entry.count));
  }
}

} // namespace

class PerfBench final : public QObject
{
  Q_OBJECT

private slots:
  void stages();

private:
  void benchModel(const QString &modelPath, bool includeSlice,
                  bool enableSupports, QJsonObject *reportOut);
  void benchMultiPlate(const QString &modelsDir, const QString &orcaRealPath,
                       QJsonObject *reportOut);
  QJsonObject m_root;
};

void PerfBench::benchModel(const QString &modelPath, bool includeSlice,
                           bool enableSupports, QJsonObject *reportOut)
{
  QJsonObject modelReport;
  const QString modelName = QFileInfo(modelPath).fileName();
  qInfo("[BENCH] ==== %s ====", qPrintable(modelName));

  // ── Stage 1: model load (real import path) ─────────────────────────────
  ProjectService projectService;
  QSignalSpy loadSpy(&projectService, &ProjectService::loadFinished);
  QElapsedTimer timer;
  timer.start();
  QVERIFY2(projectService.loadFile(modelPath), "loadFile failed");
  {
    QEventLoop loop;
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    QObject::connect(&projectService, &ProjectService::loadFinished,
                     &loop, &QEventLoop::quit);
    if (loadSpy.isEmpty())
      loop.exec();
  }
  const qint64 loadMs = timer.elapsed();
  const double memAfterLoad = processMemoryMiB();
  modelReport[QStringLiteral("load_ms")] = double(loadMs);
  modelReport[QStringLiteral("mem_after_load_mib")] = memAfterLoad;
  qInfo("[BENCH] %-24s %8.1f ms | mem=%8.1f MiB", "load", double(loadMs),
        memAfterLoad);

  if (qEnvironmentVariableIntValue("PERF_BENCH_EDGE_IDS") == 1) {
    // Run separately: building the adjacency data would warm the slice.
    // Hash every face slot, including order, outside the measured section.
    QCryptographicHash digest(QCryptographicHash::Sha256);
    qint64 elapsedNs = 0;
    qint64 faces = 0;
    for (const auto *object : projectService.rawModel()->objects) {
      for (const auto *volume : object->volumes) {
        const auto &mesh = volume->mesh().its;
        timer.start();
        const auto ids = Slic3r::its_face_edge_ids(mesh);
        elapsedNs += timer.nsecsElapsed();
        QCOMPARE(ids.size(), mesh.indices.size());
        static_assert(sizeof(Slic3r::Vec3i32) == 3 * sizeof(qint32));
        digest.addData(QByteArrayView(reinterpret_cast<const char *>(ids.data()),
                                      qsizetype(ids.size() * sizeof(Slic3r::Vec3i32))));
        faces += qint64(ids.size());
      }
    }
    QVERIFY(faces > 0);
    modelReport["edge_ids_faces"] = faces;
    modelReport["edge_ids_ms"] = double(elapsedNs) / 1.0e6;
    modelReport["edge_ids_sha256"] = QString::fromLatin1(digest.result().toHex());
    *reportOut = modelReport;
    return;
  }

  // ── Stage 2: meshData blob build (S3 decomposed: volume-local geometry;
  // instance transforms ride the transform channel, not the blob) ─────────
  timer.start();
  PerfLog::memory("before meshData");
  const QByteArray meshData = projectService.meshData();
  const qint64 meshDataMs = timer.elapsed();
  const double memAfterMesh = processMemoryMiB();
  modelReport[QStringLiteral("meshdata_ms")] = double(meshDataMs);
  modelReport[QStringLiteral("meshdata_bytes")] = double(meshData.size());
  modelReport[QStringLiteral("mem_after_meshdata_mib")] = memAfterMesh;
  qInfo("[BENCH] %-24s %8.1f ms | blob=%6.1f MiB mem=%8.1f MiB", "meshData",
        double(meshDataMs), meshData.size() / 1048576.0, memAfterMesh);

  // ── Stage 3: PrepareSceneData CPU expansion (per-page scene copy) ──────
  PrepareSceneData scene;
  const int batchCount = batchCountFromMeshData(meshData);
  QList<int> sourceIndices;
  for (int i = 0; i < batchCount; ++i)
    sourceIndices.append(i);
  timer.start();
  // S3: the decomposed blob carries VOLUME-LOCAL vertices; the per-batch
  // instance transform channel (live from the service) composes them into
  // world coordinates at parse -- that compose IS the production scene path
  // this stage measures. A v2 blob without the covering channel fails the
  // parse by contract, so the pre-S3-aim form of this call (3-arg, no
  // channel) measured a rejected parse: empty geometry, dead pick anchors.
  const QList<QMatrix4x4> batchWorldTransforms =
      projectService.meshBatchInstanceTransforms();
  scene.setModelMeshData(meshData, sourceIndices,
                         QList<int>(batchCount, 0),
                         QList<int>(batchCount, 0), sourceIndices,
                         QList<int>(), QList<int>(), QList<int>(),
                         QList<QVector4D>(), batchWorldTransforms);
  const qint64 expandMs = timer.elapsed();
  const double memAfterExpand = processMemoryMiB();
  modelReport[QStringLiteral("scene_expand_ms")] = double(expandMs);
  modelReport[QStringLiteral("scene_vertex_count")] =
      double(scene.modelVertices().size());
  modelReport[QStringLiteral("mem_after_expand_mib")] = memAfterExpand;
  qInfo("[BENCH] %-24s %8.1f ms | verts=%lld mem=%8.1f MiB", "scene_expand",
        double(expandMs), static_cast<long long>(scene.modelVertices().size()),
        memAfterExpand);

  // ── Stage 4: object picking sweep (hover-cost proxy) ───────────────────
  // Fan 32 rays at the scene bbox center (from the batch bounds union) at a
  // typical camera distance through the production ObjectPicking::pick path
  // (ray -> AABB prefilter -> Moller-Trumbore).
  {
    float cminX = 1e30f, cminY = 1e30f, cminZ = 1e30f;
    float cmaxX = -1e30f, cmaxY = -1e30f, cmaxZ = -1e30f;
    for (const auto &batch : scene.modelBatches()) {
      cminX = std::min(cminX, batch.bounds.minX);
      cminY = std::min(cminY, batch.bounds.minY);
      cminZ = std::min(cminZ, batch.bounds.minZ);
      cmaxX = std::max(cmaxX, batch.bounds.maxX);
      cmaxY = std::max(cmaxY, batch.bounds.maxY);
      cmaxZ = std::max(cmaxZ, batch.bounds.maxZ);
    }
    const QVector3D center((cminX + cmaxX) * 0.5f, (cminY + cmaxY) * 0.5f,
                           (cminZ + cmaxZ) * 0.5f);

    // PICK-BVH: the production paths pick through the scene's cached
    // PickingRaycaster (PrepareSceneData::pickingRaycaster, upstream
    // MeshRaycaster counterpart). The build is one-off per scene revision;
    // every ray then descends the BVH. The brute-force ObjectPicking::pick
    // sweep stays in the loop as the per-ray parity reference.
    const int kRayCount = 32;
    // STAGE-BENCH (pick resonance): the azimuth gets a half-step offset so
    // no ray lands on the model's symmetry planes. At the axis phases
    // (0 / pi/2 / pi / 3pi/2) the ray stays inside the plane through the
    // sphere center that coincides with the UV sphere's triangle boundary
    // ring/meridian lines whenever rings is even (400k tier: rings=258,
    // sectors=516 -- the equator ring is exactly phi=pi/2 and the meridian
    // j=sectors/4 is exactly theta=pi/2). The hit point then sits ON a
    // triangle edge, u/v land on the 0/1 boundary, and the Moller-Trumbore
    // verdict flips with ULP-level input drift (the bench STLs are
    // regenerated whenever build/perf_models is wiped): the 2026-09-13
    // baseline round scored 32/32 on a byte-different STL while the
    // 2026-10-10 regeneration deterministically flips two of the four
    // axis-phase rays to misses -- parity stays ok (brute-force agrees),
    // but the seam-crossing misses traverse far deeper and polluted
    // pick_ray_p95 by +14% purely on float luck. The odd-rings 2m tier
    // (rings=577) has no resonance and held 32/32 through the same
    // regeneration, which pins the mechanism. Half a step off the axis
    // phases puts every hit strictly inside a triangle, making hits and
    // p50/p95 measure picking cost instead of the generator's libm.
    const float kAzimuthHalfStep = 0.5f;
    timer.start();
    PickingRaycaster *raycaster = scene.pickingRaycaster();
    const qint64 buildMs = timer.elapsed();
    modelReport[QStringLiteral("pick_build_ms")] = double(buildMs);
    modelReport[QStringLiteral("pick_bvh_nodes")] =
        double(raycaster->nodeCount());
    qInfo("[BENCH] %-24s %8.1f ms | tris=%d nodes=%d",
          "pick_build", double(buildMs), raycaster->triangleCount(),
          raycaster->nodeCount());

    int hits = 0;
    int parityMismatches = 0;
    QVector<double> rayMs;
    timer.start();
    for (int i = 0; i < kRayCount; ++i) {
      const float angle = (float(i) + kAzimuthHalfStep)
                          * (2.0f * float(M_PI) / kRayCount);
      const QVector3D origin(center.x() + 200.0f * std::cos(angle),
                             center.y() + 150.0f,
                             center.z() + 200.0f * std::sin(angle));
      const QVector3D direction = (center - origin).normalized();
      const ObjectPicking::Hit brute =
          ObjectPicking::pick(origin, direction, scene.modelVertices(),
                              scene.modelIndices(), scene.modelBatches());
      QElapsedTimer rayTimer;
      rayTimer.start();
      const ObjectPicking::Hit hit = raycaster->pick(
          origin, direction, scene.modelVertices(), scene.modelIndices(),
          scene.modelBatches());
      rayMs.append(double(rayTimer.nsecsElapsed()) / 1e6);
      if (hit.isValid())
        ++hits;

      const bool sameIdentity = hit.isValid() == brute.isValid()
          && hit.sourceObjectIndex == brute.sourceObjectIndex
          && hit.volumeIndex == brute.volumeIndex
          && hit.instanceIndex == brute.instanceIndex;
      const float tolerance = 1e-3f * std::max(1.0f, brute.distance);
      const bool sameGeometry = !brute.isValid()
          || (std::abs(hit.distance - brute.distance) <= tolerance
              && (hit.position - brute.position).length() <= tolerance);
      if (!sameIdentity || !sameGeometry) {
        ++parityMismatches;
        qWarning("[BENCH] pick parity mismatch on ray %d: bvh(obj=%d vol=%d "
                 "inst=%d t=%f) brute(obj=%d vol=%d inst=%d t=%f)",
                 i, hit.sourceObjectIndex, hit.volumeIndex,
                 hit.instanceIndex, double(hit.distance),
                 brute.sourceObjectIndex, brute.volumeIndex,
                 brute.instanceIndex, double(brute.distance));
      }
    }
    const qint64 sweepMs = timer.elapsed();
    std::sort(rayMs.begin(), rayMs.end());
    const double p50 = rayMs.isEmpty() ? -1.0 : rayMs[rayMs.size() / 2];
    const double p95 = rayMs.isEmpty()
                           ? -1.0
                           : rayMs[qMin(rayMs.size() - 1, rayMs.size() * 95 / 100)];
    modelReport[QStringLiteral("pick_sweep_ms")] = double(sweepMs);
    modelReport[QStringLiteral("pick_ray_p50_ms")] = p50;
    modelReport[QStringLiteral("pick_ray_p95_ms")] = p95;
    modelReport[QStringLiteral("pick_hits")] = hits;
    modelReport[QStringLiteral("pick_parity")] =
        parityMismatches == 0 ? 1.0 : 0.0;
    qInfo("[BENCH] %-24s %8.1f ms | p50=%6.3f p95=%6.3f hits=%d/%d "
          "parity=%s", "pick_sweep", double(sweepMs), p50, p95, hits,
          kRayCount, parityMismatches == 0 ? "ok" : "MISMATCH");

    // The sweep above evicts the tree with a brute-force walk before every
    // query. Measure the interactive path separately with the real shared
    // chunks, inverse transforms and exact volume-local hits, after warm-up.
    if (qEnvironmentVariableIntValue("PERF_BENCH_SCENE_PICK") == 1) {
      const auto snapshot = projectService.buildSceneSnapshot();
      QVERIFY(snapshot && !snapshot->isEmpty());
      for (const auto &batch : snapshot->batches)
        QVERIFY(batch.chunk && batch.chunk->localRaycaster()->isValid());

      constexpr int count = 16384;
      QVector<qint64> ns(count);
      QVector<ObjectPicking::Hit> results(count);
      for (int i = -128; i < count; ++i) {
        const float angle = (float(i) + 0.5f) * (2.f * float(M_PI) / count);
        const QVector3D origin = center + QVector3D(200.f * std::cos(angle),
            130.f * std::cos(3.f * angle), 200.f * std::sin(angle));
        const QVector3D direction = (center - origin).normalized();
        timer.start();
        const auto hit = snapshot->pick(origin, direction);
        const auto elapsed = timer.nsecsElapsed();
        if (i >= 0) {
          ns[i] = elapsed;
          results[i] = hit;
        }
      }
      QByteArray packed;
      QDataStream stream(&packed, QIODevice::WriteOnly);
      stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
      int sceneHits = 0;
      for (const auto &hit : std::as_const(results)) {
        sceneHits += hit.isValid();
        stream << hit.sourceObjectIndex << hit.volumeIndex << hit.instanceIndex
               << hit.position << hit.normal << hit.distance;
      }
      QCOMPARE(stream.status(), QDataStream::Ok);
      std::sort(ns.begin(), ns.end());
      modelReport[QStringLiteral("scene_pick_count")] = count;
      modelReport[QStringLiteral("scene_pick_hits")] = sceneHits;
      modelReport[QStringLiteral("scene_pick_p50_ns")] = ns[count / 2];
      modelReport[QStringLiteral("scene_pick_p95_ns")] = ns[count * 95 / 100];
      modelReport[QStringLiteral("scene_pick_sha256")] =
          QString::fromLatin1(QCryptographicHash::hash(packed, QCryptographicHash::Sha256).toHex());
    }
  }

  // ── Stage 5: slice + preview parse (400k tier only by default) ─────────
  if (includeSlice) {
    PresetService presetService;
    SliceService sliceService(&projectService);
    QHash<QString, QVariant> merged;
    // Same fairness pins as scripts/perf/run_owzx_bench.ps1: layer 0.2 with
    // auto line widths, matching the Orca default profile.
    merged.insert(QStringLiteral("layer_height"), 0.2);
    merged.insert(QStringLiteral("line_width"), 0);
    merged.insert(QStringLiteral("initial_layer_line_width"), 0);
    merged.insert(QStringLiteral("outer_wall_line_width"), 0);
    merged.insert(QStringLiteral("inner_wall_line_width"), 0);
    merged.insert(QStringLiteral("sparse_infill_line_width"), 0);
    merged.insert(QStringLiteral("top_surface_line_width"), 0);
    merged.insert(QStringLiteral("support_line_width"), 0);
    // P4 step-profile tier: the overhang tower exists to load the SUPPORT
    // steps (every level overhangs the previous one). enable_support is
    // false in the engine defaults (PrintConfig.cpp), so the tower tier
    // turns it on explicitly; the other tiers keep the stock config so the
    // timing-layer slice_ms stays comparable with the pre-P4 baselines.
    if (enableSupports)
      merged.insert(QStringLiteral("enable_support"), true);
    sliceService.setMergedPresetConfig(merged);

    timer.start();
    QSignalSpy finishedSpy(&sliceService, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&sliceService, &SliceService::sliceFailed);
    sliceService.startSlice(projectService.projectName());
    {
      QEventLoop loop;
      QTimer::singleShot(300000, &loop, &QEventLoop::quit);
      QObject::connect(&sliceService, &SliceService::sliceFinished, &loop,
                       &QEventLoop::quit);
      QObject::connect(&sliceService, &SliceService::sliceFailed, &loop,
                       &QEventLoop::quit);
      if (finishedSpy.isEmpty() && failedSpy.isEmpty())
        loop.exec();
    }
    const qint64 sliceMs = timer.elapsed();
    const double memAfterSlice = processMemoryMiB();
    modelReport[QStringLiteral("slice_ms")] = double(sliceMs);
    modelReport[QStringLiteral("mem_after_slice_mib")] = memAfterSlice;
    QVERIFY2(failedSpy.isEmpty() && !finishedSpy.isEmpty(),
             qPrintable(failedSpy.isEmpty()
                            ? QStringLiteral("slice did not finish")
                            : failedSpy.first().at(0).toString()));
    qInfo("[BENCH] %-24s %8.1f ms | mem=%8.1f MiB", "slice_total",
          double(sliceMs), memAfterSlice);

    const QString gcodePath = sliceService.outputPath();
    if (!gcodePath.isEmpty() && QFileInfo::exists(gcodePath)) {
      // Signals consumed by the slice regression gate (scripts/perf/run_slice_gate.ps1).
      modelReport[QStringLiteral("slice_gcode_bytes")] =
          double(QFileInfo(gcodePath).size());
      modelReport[QStringLiteral("slice_output_path")] = gcodePath;
    }

    // ── P4 step profile: per-step wall-clock timeline ──────────────────────
    // The worker recorded one SliceStepTiming per distinct step key (first
    // occurrence + count); step ms = adjacent firstAtMs deltas on the
    // worker's single clock. The trailing "done" sentinel is NOT reported:
    // it only anchors the last real step (gcode_export), whose duration
    // would otherwise be invisible (nothing follows it). The sum of the
    // reported steps therefore equals done.firstAtMs ≈ slice_ms (the bench
    // clock additionally covers worker scheduling + completion delivery).
    // Empty in mock builds -> the keys stay absent (consumer-side skip).
    const auto timeline = sliceService.sliceStepTimeline();
    if (!timeline.empty()) {
      QJsonObject stepsMs;
      QJsonObject stepsCounts;
      extractTimelineSteps(timeline, &stepsMs, &stepsCounts);
      double stepsSumMs = 0.0;
      for (auto it = stepsMs.begin(); it != stepsMs.end(); ++it)
        stepsSumMs += it.value().toDouble();
      modelReport[QStringLiteral("slice_steps_ms")] = stepsMs;
      modelReport[QStringLiteral("slice_step_counts")] = stepsCounts;
      qInfo("[BENCH] %-24s %8.1f ms | steps sum=%.1f (%zu keys)",
            "slice_steps", stepsSumMs, stepsSumMs,
            size_t(stepsMs.size()));
    }

    // Preview parse stage: the GUI-thread gcode re-parse after each slice.
    if (!gcodePath.isEmpty() && QFileInfo::exists(gcodePath)) {
      PreviewViewModel preview(&projectService, &sliceService);
      timer.start();
      const bool loaded = preview.loadGCodeForPreview(gcodePath);
      const qint64 parseMs = timer.elapsed();
      const double memAfterParse = processMemoryMiB();
      modelReport[QStringLiteral("preview_parse_ms")] = double(parseMs);
      modelReport[QStringLiteral("mem_after_preview_mib")] = memAfterParse;
      modelReport[QStringLiteral("preview_layer_count")] = double(preview.layerCount());
      qInfo("[BENCH] %-24s %8.1f ms | ok=%d layers=%d mem=%8.1f MiB", "preview_parse",
            double(parseMs), int(loaded), preview.layerCount(), memAfterParse);

      if (loaded) {
        if (preview.viewModeIndex() != 0)
          preview.setViewModeIndex(0);
        timer.start();
        preview.setViewModeIndex(1);
        preview.setViewModeIndex(2);
        preview.setViewModeIndex(0);
        const double recolorMs = double(timer.nsecsElapsed()) / 3.0e6;
        modelReport[QStringLiteral("preview_recolor_ms")] = recolorMs;
        qInfo("[BENCH] %-24s %8.2f ms | avg of 3 mode switches",
              "preview_recolor", recolorMs);
      }
    }

    if (qEnvironmentVariableIntValue("PERF_BENCH_SOURCE_INDEX") == 1) {
      const auto package = sliceService.cachedPreviewPackage(gcodePath).package;
      QVERIFY2(package && !package->directMoveLineIndex.isEmpty(),
               "source-index measurement requires a cached direct preview");
      timer.start();
      const auto index = OWzx::PreviewGeometryBuilder::buildSourceIndex(
          gcodePath, package->directMoveLineIndex);
      const auto elapsed = double(timer.nsecsElapsed()) / 1.0e6;
      QVERIFY(index && index->lineCount() > 0);
      // Hash the entire ordered source-to-move mapping outside the timer.
      QCryptographicHash hash(QCryptographicHash::Sha256);
      std::array<quint32, 2048> chunk;
      size_t used = 0;
      for (int i = 0; i < index->lineCount(); ++i) {
        chunk[used++] = qToBigEndian(quint32(index->lineNumberAt(i)));
        chunk[used++] = qToBigEndian(quint32(index->moveIndexAt(i)));
        if (used == chunk.size() || i + 1 == index->lineCount()) {
          hash.addData(QByteArrayView(reinterpret_cast<const char *>(chunk.data()),
                                      qsizetype(used * sizeof(quint32))));
          used = 0;
        }
      }
      modelReport[QStringLiteral("source_index_ms")] = elapsed;
      modelReport[QStringLiteral("source_index_rows")] = index->lineCount();
      modelReport[QStringLiteral("source_index_sha256")] = QString::fromLatin1(hash.result().toHex());
      qInfo("[BENCH] source_index %.3f ms | rows=%d", elapsed, index->lineCount());
    }

    // ── Slice cancel latency: request -> Cancelled state -> idle
    // (reentrant). Two attempts; the reported values are the second
    // (warm-worker) attempt. Signal enqueue alone never counts: the
    // Cancelled state and slicing()==false are the completion proofs.
    {
      double lastToCancelled = -1.0;
      double lastToIdle = -1.0;
      for (int attempt = 0; attempt < 2; ++attempt)
      {
        sliceService.startSlice(projectService.projectName());
        QTRY_VERIFY_WITH_TIMEOUT(sliceService.slicing(), 10000);
        // Let the worker get genuinely underway, then cancel mid-slice.
        QElapsedTimer warmTimer;
        warmTimer.start();
        while (sliceService.progress() <= 0 && warmTimer.elapsed() < 3000)
          QCoreApplication::processEvents();
        const qint64 cancelT0 = warmTimer.elapsed();
        sliceService.cancelSlice();
        QTRY_VERIFY_WITH_TIMEOUT(
            sliceService.sliceState() == SliceService::State::Cancelled, 30000);
        const qint64 toCancelled = warmTimer.elapsed() - cancelT0;
        QTRY_VERIFY_WITH_TIMEOUT(!sliceService.slicing(), 30000);
        const qint64 toIdle = warmTimer.elapsed() - cancelT0;
        lastToCancelled = double(toCancelled);
        lastToIdle = double(toIdle);
        qInfo("[BENCH] %-24s %8.1f ms | cancel->idle=%8.1f ms (attempt %d)",
              "slice_cancel", lastToCancelled, lastToIdle, attempt + 1);
      }
      modelReport[QStringLiteral("cancel_to_cancelled_ms")] = lastToCancelled;
      modelReport[QStringLiteral("cancel_to_idle_ms")] = lastToIdle;
    }
  }

  // ── Edit commit latency: VM request -> model/undo commit (no render;
  // signals emit synchronously inside the calls). Move drag (begin +
  // 2 deltas + end), add primitive, delete object; 5 iterations, median.
  {
    SliceService editSlice(&projectService);
    EditorViewModel editor(&projectService, &editSlice);
    UndoRedoManager undoManager;
    editor.setUndoRedoManager(&undoManager);
    const auto medianOf = [](QVector<double> v) {
      std::sort(v.begin(), v.end());
      return v.isEmpty() ? -1.0 : v.at(v.size() / 2);
    };
    QVector<double> moveMs, addMs, deleteMs;
    for (int iter = 0; iter < 5; ++iter)
    {
      editor.selectObject(0);
      timer.start();
      editor.beginGizmoMoveDrag();
      editor.applyGizmoMoveDelta(1.0f, 0.0f, 0.0f);
      editor.applyGizmoMoveDelta(1.0f, 0.0f, 0.0f);
      editor.endGizmoMoveDrag();
      moveMs.append(double(timer.elapsed()));
      editor.undo();
      QCoreApplication::processEvents();
    }
    for (int iter = 0; iter < 5; ++iter)
    {
      timer.start();
      const int addedIdx = projectService.addPrimitiveToPlate(1);
      addMs.append(double(timer.elapsed()));
      QVERIFY(addedIdx >= 0);
      timer.start();
      QVERIFY(projectService.deleteObject(addedIdx));
      deleteMs.append(double(timer.elapsed()));
      QCoreApplication::processEvents();
    }
    modelReport[QStringLiteral("edit_move_ms")] = medianOf(moveMs);
    modelReport[QStringLiteral("edit_add_ms")] = medianOf(addMs);
    modelReport[QStringLiteral("edit_delete_ms")] = medianOf(deleteMs);
    qInfo("[BENCH] %-24s %8.1f ms | add=%8.1f del=%8.1f (median of 5)",
          "edit_commit", medianOf(moveMs), medianOf(addMs), medianOf(deleteMs));
  }

  // ── Desktop arrange latency: EditorViewModel async path (request ->
  // worker compute -> GUI-thread apply -> idle), the same chain the
  // topbar/context-menu Arrange actions drive. Input is deterministic:
  // the loaded model plus five primitives all forced onto one spot, so
  // the packer always has real work (no single-object centering shortcut,
  // no already-arranged free pass). Each iteration undoes back to the
  // overlapped state; medians over 5 warm iterations, first iteration
  // reported separately as the cold sample. No render publish involved.
  {
    SliceService arrangeSlice(&projectService);
    EditorViewModel arrangeEditor(&projectService, &arrangeSlice);
    UndoRedoManager arrangeUndo;
    arrangeEditor.setUndoRedoManager(&arrangeUndo);
    const int baseCount = projectService.modelCount();
    for (int i = 0; i < 5; ++i)
      QVERIFY(arrangeEditor.addPrimitiveToPlate(1));
    const int objectCount = projectService.modelCount();
    QVERIFY(objectCount >= baseCount + 5);
    for (int i = 0; i < objectCount; ++i)
      QVERIFY(projectService.setObjectPosition(i, 0.0f, 0.0f, 0.0f));
    QCoreApplication::processEvents();

    QVector<double> dispatchMs, totalMs;
    double firstTotalMs = -1.0;
    for (int iter = 0; iter < 6; ++iter)
    {
      QElapsedTimer arrangeTimer;
      arrangeTimer.start();
      arrangeEditor.arrangeAllObjects();
      const double dispatchElapsed = double(arrangeTimer.elapsed());
      QVERIFY2(arrangeEditor.arranging(), "arrangeAllObjects must dispatch asynchronously");
      QTRY_VERIFY_WITH_TIMEOUT(!arrangeEditor.arranging(), 60000);
      const double totalElapsed = double(arrangeTimer.elapsed());
      // Writeback proof: at least one object actually moved off the stack.
      bool anyMoved = false;
      for (int i = 0; i < objectCount; ++i)
      {
        const QVector3D p = projectService.objectPosition(i);
        if (p.x() > 1.0f || p.y() > 1.0f || p.z() > 1.0f || p.x() < -1.0f || p.y() < -1.0f || p.z() < -1.0f)
          anyMoved = true;
      }
      QVERIFY2(anyMoved, "arrange must actually move overlapped objects");
      if (iter == 0)
        firstTotalMs = totalElapsed;
      else
      {
        dispatchMs.append(dispatchElapsed);
        totalMs.append(totalElapsed);
      }
      arrangeEditor.undo();
      QCoreApplication::processEvents();
    }
    const auto medianOf = [](QVector<double> v) {
      std::sort(v.begin(), v.end());
      return v.isEmpty() ? -1.0 : v.at(v.size() / 2);
    };
    modelReport[QStringLiteral("arrange_dispatch_ms")] = medianOf(dispatchMs);
    modelReport[QStringLiteral("arrange_total_ms")] = medianOf(totalMs);
    modelReport[QStringLiteral("arrange_first_total_ms")] = firstTotalMs;
    modelReport[QStringLiteral("arrange_object_count")] = double(objectCount);
    qInfo("[BENCH] %-24s %8.1f ms | dispatch=%8.1f first=%8.1f objects=%d",
          "arrange_async", medianOf(totalMs), medianOf(dispatchMs), firstTotalMs, objectCount);
  }

  if (qEnvironmentVariableIntValue("PERF_BENCH_HULL") == 1
      && QFileInfo(modelPath).suffix().compare(QLatin1String("stl"), Qt::CaseInsensitive) == 0) {
    auto *model = projectService.rawModel();
    QVERIFY(model && !model->objects.empty());
    auto *object = model->objects.front();
    QVERIFY(!object->instances.empty() && !object->volumes.empty());
    const auto *volume = object->volumes.front();

    const Slic3r::Transform3d footprintTransform(Eigen::AngleAxisd(
        0.437, Slic3r::Vec3d(1., 2., 3.).normalized()));
    timer.restart();
    const auto &footprint = volume->get_convex_hull_2d(footprintTransform);
    modelReport[QStringLiteral("first_footprint_ms")] = timer.nsecsElapsed() / 1e6;
    QVERIFY(footprint.is_valid());

    // Use a different orientation and go through the native nester so the
    // single-object centering shortcut does not hide the footprint cost.
    auto *instance = object->instances.front();
    instance->set_rotation(Slic3r::Vec3d(0.193, -0.287, 0.479));
    object->invalidate_bounding_box();
    object->ensure_on_bed();

    // The disjoint grid fixture can exceed a standard bed after rotation.
    // Keep the packing workload on one printable plate for every tier.
    const auto bounds = object->instance_bounding_box(0);
    const double width = std::max(220., std::ceil(bounds.size().x()) + 64.);
    const double depth = std::max(220., std::ceil(bounds.size().y()) + 64.);
    const Slic3r::BoundingBox bed(Slic3r::Point(0, 0),
                                  Slic3r::Point(coord_t(scale_(width)), coord_t(scale_(depth))));
    Slic3r::ArrangeParams params;
    params.min_obj_distance = coord_t(scale_(5.));
    params.allow_rotations = false;
    params.parallel = false;

    timer.restart();
    QVERIFY(Slic3r::arrange_objects(*model, bed, params));
    modelReport[QStringLiteral("first_arrange_ms")] = timer.nsecsElapsed() / 1e6;

    timer.restart();
    const auto &hull = volume->get_convex_hull();
    modelReport[QStringLiteral("first_3d_hull_ms")] = timer.nsecsElapsed() / 1e6;
    QVERIFY(!hull.empty());
    modelReport[QStringLiteral("hull_vertices")] = double(hull.its.vertices.size());

    timer.restart();
    QCOMPARE(&volume->get_convex_hull(), &hull);
    modelReport[QStringLiteral("cached_3d_hull_ms")] = timer.nsecsElapsed() / 1e6;
  }

  *reportOut = modelReport;
}

void PerfBench::benchMultiPlate(const QString &modelsDir,
                                const QString &orcaRealPath,
                                QJsonObject *reportOut)
{
  QJsonObject modelReport;
  qInfo("[BENCH] ==== multiplate (4-plate batch) ====");

  const QString p0 = QDir::cleanPath(modelsDir + QStringLiteral("/bench_sphere_400k.stl"));
  const QString p1 = QDir::cleanPath(modelsDir + QStringLiteral("/bench_overhang_tower.stl"));
  const QString p2 = QFileInfo::exists(orcaRealPath) ? orcaRealPath : p0;
  const QString p3 = QDir::cleanPath(modelsDir + QStringLiteral("/bench_grid_20x100k.stl"));
  QVERIFY2(QFileInfo::exists(p0) && QFileInfo::exists(p1) && QFileInfo::exists(p3),
           "Missing base benchmark STL models for multiplate tier");

  ProjectService project;
  QElapsedTimer timer;
  timer.start();
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY2(project.loadFile(p0), "multiplate: loadFile plate 0 failed");
  {
    QEventLoop loop;
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    QObject::connect(&project, &ProjectService::loadFinished, &loop, &QEventLoop::quit);
    if (loadSpy.isEmpty())
      loop.exec();
  }
  QVERIFY(project.addPlate());
  QVERIFY2(project.addFilesToPlate(1, {p1}), qPrintable(project.lastError()));
  QVERIFY(project.addPlate());
  QVERIFY2(project.addFilesToPlate(2, {p2}), qPrintable(project.lastError()));
  QVERIFY(project.addPlate());
  QVERIFY2(project.addFilesToPlate(3, {p3}), qPrintable(project.lastError()));
  const qint64 loadMs = timer.elapsed();
  modelReport[QStringLiteral("plate_count")] = 4;
  modelReport[QStringLiteral("load_ms")] = double(loadMs);
  modelReport[QStringLiteral("mem_after_load_mib")] = processMemoryMiB();

  // Save shared 4-plate .3mf fixture so OrcaSlicer/Bambu/Creality CLI can slice the exact same project
  const QString projectOut = QDir::cleanPath(modelsDir + QStringLiteral("/bench_multiplate_4x.3mf"));
  if (!QFileInfo::exists(projectOut))
    project.saveProject(projectOut);

  SliceService sliceService(&project);
  sliceService.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  QHash<QString, QVariant> merged;
  merged.insert(QStringLiteral("layer_height"), 0.2);
  merged.insert(QStringLiteral("line_width"), 0);
  merged.insert(QStringLiteral("initial_layer_line_width"), 0);
  merged.insert(QStringLiteral("outer_wall_line_width"), 0);
  merged.insert(QStringLiteral("inner_wall_line_width"), 0);
  merged.insert(QStringLiteral("sparse_infill_line_width"), 0);
  merged.insert(QStringLiteral("top_surface_line_width"), 0);
  merged.insert(QStringLiteral("support_line_width"), 0);
  merged.insert(QStringLiteral("enable_support"), true);
  sliceService.setMergedPresetConfig(merged);

  timer.start();
  QSignalSpy allDoneSpy(&sliceService, &SliceService::sliceAllCompleted);
  QSignalSpy failedSpy(&sliceService, &SliceService::sliceFailed);
  sliceService.startSliceAllPlates({0, 1, 2, 3});
  {
    QEventLoop loop;
    QTimer::singleShot(300000, &loop, &QEventLoop::quit);
    QObject::connect(&sliceService, &SliceService::sliceAllCompleted, &loop, &QEventLoop::quit);
    QObject::connect(&sliceService, &SliceService::sliceFailed, &loop, &QEventLoop::quit);
    if (allDoneSpy.isEmpty() && failedSpy.isEmpty())
      loop.exec();
  }
  const qint64 sliceMs = timer.elapsed();
  QVERIFY2(allDoneSpy.count() >= 1 && failedSpy.isEmpty(),
           qPrintable(failedSpy.isEmpty() ? QStringLiteral("multiplate did not complete")
                                          : failedSpy.first().at(0).toString()));
  modelReport[QStringLiteral("slice_ms")] = double(sliceMs);
  modelReport[QStringLiteral("mem_after_slice_mib")] = processMemoryMiB();

  double totalGcodeBytes = 0.0;
  QJsonObject stepsMs;
  QJsonObject stepsCounts;
  QElapsedTimer previewTimer;
  previewTimer.start();
  int totalLayers = 0;
  for (int p = 0; p < 4; ++p) {
    const QString gpath = sliceService.plateOutputPath(p);
    QVERIFY2(!gpath.isEmpty() && QFileInfo::exists(gpath),
             qPrintable(QStringLiteral("Missing G-code for plate %1").arg(p)));
    totalGcodeBytes += double(QFileInfo(gpath).size());
    extractTimelineSteps(sliceService.plateStepTimeline(p), &stepsMs, &stepsCounts);
    PreviewViewModel preview(&project, &sliceService);
    if (preview.loadGCodeForPreview(gpath))
      totalLayers += preview.layerCount();
  }
  const qint64 previewMs = previewTimer.elapsed();
  modelReport[QStringLiteral("slice_gcode_bytes")] = totalGcodeBytes;
  modelReport[QStringLiteral("slice_steps_ms")] = stepsMs;
  modelReport[QStringLiteral("slice_step_counts")] = stepsCounts;
  modelReport[QStringLiteral("preview_parse_ms")] = double(previewMs);
  modelReport[QStringLiteral("preview_layer_count")] = double(totalLayers);
  modelReport[QStringLiteral("mem_after_preview_mib")] = processMemoryMiB();
  qInfo("[BENCH] %-24s %8.1f ms | preview=%8.1f ms | gcode=%.2f MiB",
        "multiplate_batch", double(sliceMs), double(previewMs),
        totalGcodeBytes / 1048576.0);

  *reportOut = modelReport;
}

void PerfBench::stages()
{
  const QString modelsDir = qEnvironmentVariable("PERF_BENCH_MODELS_DIR",
                                                 QStringLiteral("build/perf_models"));
  const QString tiers = qEnvironmentVariable("PERF_BENCH_TIERS",
                                              QStringLiteral("400k,2m"));
  const bool includeSlice = qEnvironmentVariable("PERF_BENCH_SLICE", "1") != "0";

  struct Tier
  {
    QString name;
    QString file;
    bool slice;
    // P4 step-profile tier flags: supports=true turns enable_support on for
    // the slice (overhang tower: the support steps ARE the workload);
    // appDirRelative=true resolves relative to build/ (so ../tests or
    // ../third_party resolve stably to the repo checkout).
    bool supports = false;
    bool appDirRelative = false;
  };
  const QList<Tier> available = {
      {QStringLiteral("400k"), QStringLiteral("bench_sphere_400k.stl"), true},
      {QStringLiteral("2m"), QStringLiteral("bench_sphere_2m.stl"), false},
      {QStringLiteral("5m"), QStringLiteral("bench_sphere_5m.stl"), false},
      {QStringLiteral("grid"), QStringLiteral("bench_grid_20x100k.stl"), true},
      {QStringLiteral("tower"), QStringLiteral("bench_overhang_tower.stl"),
       true, true},
      {QStringLiteral("jumbo"), QStringLiteral("bench_jumbo_200mm.stl"), true},
      {QStringLiteral("orca_real"),
       QStringLiteral("../third_party/OrcaSlicer/resources/handy_models/OrcaSliced.3mf"),
       true, false, true},
      {QStringLiteral("block"), QStringLiteral("../tests/test_models/Block20XY.stl"),
       true, false, true},
  };

  QJsonObject models;
  bool ranAny = false;
  for (const Tier &tier : available) {
    if (!tiers.contains(tier.name, Qt::CaseInsensitive))
      continue;
    const QString path =
        tier.appDirRelative
            ? QDir::cleanPath(QCoreApplication::applicationDirPath()
                              + QLatin1Char('/') + tier.file)
            : QDir::cleanPath(modelsDir + QLatin1Char('/') + tier.file);
    if (!QFileInfo::exists(path)) {
      qInfo("[BENCH] SKIP %s (missing %s)", qPrintable(tier.name),
            qPrintable(path));
      continue;
    }
    QJsonObject modelReport;
    benchModel(path, includeSlice && tier.slice, tier.supports, &modelReport);
    models[tier.name] = modelReport;
    ranAny = true;
  }

  if (tiers.contains(QStringLiteral("multiplate"), Qt::CaseInsensitive)) {
    const QString orcaRealPath = QDir::cleanPath(
        QCoreApplication::applicationDirPath()
        + QStringLiteral("/../third_party/OrcaSlicer/resources/handy_models/OrcaSliced.3mf"));
    QJsonObject multiReport;
    benchMultiPlate(modelsDir, orcaRealPath, &multiReport);
    models[QStringLiteral("multiplate")] = multiReport;
    ranAny = true;
  }
  QVERIFY2(ranAny, "no benchmark models found — run "
                   "python scripts/perf/gen_benchmark_models.py first");

  m_root[QStringLiteral("models")] = models;

  // Machine-readable report next to the CLI bench outputs.
  const QString outPath = qEnvironmentVariable(
      "PERF_BENCH_REPORT", QStringLiteral("build/perf_out/stage_report.json"));
  QDir().mkpath(QFileInfo(outPath).absolutePath());
  QFile out(outPath);
  if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    out.write(QJsonDocument(m_root).toJson(QJsonDocument::Indented));
    out.close();
    qInfo("[BENCH] report written: %s", qPrintable(outPath));
  }
}

QTEST_MAIN(PerfBench)
#include "PerfBench.moc"
