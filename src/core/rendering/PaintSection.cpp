#include "PaintSection.h"
#include "PaintEngine.h"
#include "SceneRaycaster.h"
#include "SceneRenderStore.h"
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/Tesselate.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <QtConcurrentRun>

namespace OWzx {
namespace {
PaintSection::Scene isolate(const SceneSnapshot &source, int object, int instance)
{
  auto scene = std::make_shared<SceneSnapshot>();
  scene->revision = source.revision;
  scene->topologyRevision = source.topologyRevision;
  scene->transformRevision = source.transformRevision;
  scene->plateShift = source.plateShift;
  for (const auto &batch : source.batches) {
    if (batch.sourceObjectIndex != object || batch.instanceIndex != instance ||
        batch.volumeType != 0 || !batch.chunk)
      continue;
    scene->batches.append(batch);
    scene->batches.last().blobIndex = int(scene->batches.size()) - 1;
    const auto &b = batch.worldBounds;
    auto &bounds = scene->worldBounds;
    if (!scene->hasWorldBounds) {
      bounds = b;
      scene->hasWorldBounds = true;
    } else {
      bounds.minX = std::min(bounds.minX, b.minX);
      bounds.minY = std::min(bounds.minY, b.minY);
      bounds.minZ = std::min(bounds.minZ, b.minZ);
      bounds.maxX = std::max(bounds.maxX, b.maxX);
      bounds.maxY = std::max(bounds.maxY, b.maxY);
      bounds.maxZ = std::max(bounds.maxZ, b.maxZ);
    }
  }
  return scene;
}

// MeshUtils.cpp, MeshClipper::recalculate_triangles. Slice the original
// volume in its own coordinates, preserving holes and mirrored winding.
PaintSection::Fill buildFill(const SceneSnapshot &scene, const PaintClippingState &clip)
{
  auto vertices = std::make_shared<PaintSection::Vertices>();
  for (const auto &batch : scene.batches) {
    const auto &chunk = *batch.chunk;
    const auto &box = batch.worldBounds;
    const Slic3r::Vec3d lo(box.minX, box.minY, box.minZ), hi(box.maxX, box.maxY, box.maxZ);
    if (!chunk.sourceMesh || std::abs(clip.normalWorld.dot(lo + hi) - 2 * clip.offsetWorld)
        > clip.normalWorld.cwiseAbs().dot(hi - lo))
      continue;
    const Eigen::Map<const Eigen::Matrix4d> volume(chunk.volMatrix.data());
    const auto world = volumeWorldTransform(batch.worldTransform, Slic3r::Transform3d(volume));
    const double determinant = world.linear().determinant();
    if (determinant == 0.)
      continue;
    const auto local = clip.toVolumeLocal(world);
    const Slic3r::Vec3d normal = local.normal.cast<double>();
    const float height = float(local.offset / normal.norm());
    if (!std::isfinite(height))
      continue;
    Slic3r::MeshSlicingParams params;
    params.trafo.rotate(Eigen::Quaterniond::FromTwoVectors(normal.normalized(), Slic3r::Vec3d::UnitZ()));
    const auto islands = Slic3r::union_ex(Slic3r::slice_mesh(*chunk.sourceMesh, height, params));
    Slic3r::Transform3d transform = world * params.trafo.inverse();
    transform.pretranslate(0.001 * clip.normalWorld);
    for (const auto &island : islands) {
      for (const auto &p : Slic3r::triangulate_expolygon_2f(island, determinant < 0.)) {
        const Slic3r::Vec3d w = transform * Slic3r::Vec3d(p.x(), p.y(), height);
        vertices->push_back({float(w.x()), float(w.y()), float(w.z()), .25f, .25f, .25f, 1.f});
      }
    }
  }
  return vertices->empty() ? nullptr : vertices;
}
} // namespace

void PaintSection::refresh(const Scene &source, int object, int instance, double ratio,
                           const QVector4D &anchor, const QVector3D &forward)
{
  const bool changed = source != source_ || object != object_ || instance != instance_;
  if (changed) {
    source_ = source;
    object_ = object;
    instance_ = instance;
    scene_ = source ? isolate(*source, object, instance) : nullptr;
  }
  const auto clip = makePaintClippingState(scene_ ? ratio : 0.,
      {forward.x(), forward.y(), forward.z()}, {anchor.x(), anchor.y(), anchor.z()}, anchor.w());
  if (!changed && plane_ == clip.worldUniform())
    return;
  plane_ = clip.worldUniform();
  ++generation_;
  const bool hadFill = static_cast<bool>(fill_);
  fill_.reset();
  pending_ = clip.active ? std::make_shared<PaintClippingState>(clip) : nullptr;
  if (hadFill && !pending_)
    emit fillChanged();
  startPending();
}

void PaintSection::startPending()
{
  if (running_ || !pending_)
    return;
  running_ = true;
  (void)QtConcurrent::run([scene = scene_, clip = std::move(pending_)]() -> Fill {
    try {
      return buildFill(*scene, *clip);
    } catch (const std::exception &e) {
      qWarning() << "Paint section failed:" << e.what();
      return {};
    }
  }).then(this, [this, generation = generation_](Fill fill) {
    running_ = false;
    if (generation == generation_ && fill) {
      fill_ = std::move(fill);
      emit fillChanged();
    }
    startPending();
  });
}
} // namespace OWzx
