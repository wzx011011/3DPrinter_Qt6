#include "core/viewmodels/editor/CadTimelinePreview.h"

#include "core/rendering/SceneRenderStore.h"
#include "core/services/CadParametricService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <libslic3r/Format/STL.hpp>

#include <algorithm>

namespace OWzx {
namespace {
using Chunk = std::shared_ptr<const MeshChunk>;

Chunk readStep(const QString &path, const std::array<double, 16> &volume,
               const Slic3r::Vec3d &finalCenter)
{
  try {
    Slic3r::Model step;
    if (path.isEmpty() || !Slic3r::load_stl(path.toStdString().c_str(), &step))
      return {};
    auto *part = step.objects.front()->volumes.front();
    // STL import centers each mesh independently. Keep the authored origin
    // across steps, including features offset from the center of the result.
    Slic3r::Transform3d transform;
    std::copy(volume.begin(), volume.end(), transform.matrix().data());
    transform.translate(part->mesh().get_init_shift() - finalCenter);
    part->set_transformation(transform);
    const std::atomic_bool cancelled{false};
    const auto chunks = ProjectInternal::prepareImportedChunks(step, cancelled);
    return chunks.empty() ? Chunk{} : chunks.front();
  } catch (const std::exception &) {
    return {};
  }
}

// Use the latest transform channel, including edits made while loading the
// step. Only batches sharing this exact chunk (all its instances) change.
void substitute(SceneRenderStore &store, const Chunk &from, const Chunk &to)
{
  const auto scene = store.sceneSnapshot();
  if (!scene || !from || !to || from == to)
    return;
  auto next = std::make_shared<SceneSnapshot>(*scene);
  bool changed = false;
  Slic3r::BoundingBoxf3 bounds;
  for (auto &batch : next->batches) {
    if (batch.chunk == from) {
      batch.chunk = to;
      batch.worldBounds = SceneSnapshot::transformBounds(to->localBounds, batch.worldTransform);
      changed = true;
    }
    if (batch.chunk) {
      const auto &b = batch.worldBounds;
      bounds.merge(Slic3r::Vec3d(b.minX, b.minY, b.minZ));
      bounds.merge(Slic3r::Vec3d(b.maxX, b.maxY, b.maxZ));
    }
  }
  if (!changed)
    return;
  next->worldBounds = {float(bounds.min.x()), float(bounds.min.y()), float(bounds.min.z()),
                       float(bounds.max.x()), float(bounds.max.y()), float(bounds.max.z())};
  store.publishSceneSnapshot(std::move(next));
}
} // namespace

CadTimelinePreview::CadTimelinePreview(EditorViewModel &editor, CadParametricService &cad)
    : QObject(&editor), editor_(editor), cad_(&cad)
{
  connect(&cad, &CadParametricService::timelineChanged, this, &CadTimelinePreview::sync);
  connect(&editor, &EditorViewModel::sceneTopologyChanged, this, &CadTimelinePreview::sync);
  connect(&cad, &QObject::destroyed, this, &CadTimelinePreview::clear);
  sync();
}

void CadTimelinePreview::clear()
{
  ++generation_;
  step_ = -1;
  recordSerial_ = 0;
  auto original = std::move(original_);
  auto displayed = std::move(displayed_);
  if (store_ && displayed)
    substitute(*store_, displayed, original);
}

void CadTimelinePreview::sync()
{
  if (!cad_ || !cad_->timelineVisible() || cad_->activeTimelineStep() < 0
      || cad_->activeTimelineStep() + 1 >= cad_->activeTimelineStepCount()
      || cad_->projectService() != editor_.projectService()) {
    if (original_)
      clear();
    return;
  }
  const auto record = cad_->recordByCadId(cad_->activeTimelineCadId());
  const int index = record ? cad_->resolveObjectIndex(*record) : -1;
  auto *store = editor_.sceneRenderStore();
  const auto scene = store ? store->sceneSnapshot() : nullptr;
  if (index < 0 || !scene) {
    clear();
    return;
  }
  Chunk current;
  for (const auto &batch : scene->batches) {
    if (batch.sourceObjectIndex == index && batch.volumeIndex == 0) {
      current = batch.chunk;
      break;
    }
  }
  const auto mesh = editor_.projectService()->volumeMeshTriangleMesh(index, 0);
  const auto final = current && current == displayed_ ? original_ : current;
  if (!mesh || !final || final->sourceMesh.get() != &mesh->its) {
    clear();
    return;
  }
  const int step = cad_->activeTimelineStep();
  if (store == store_ && final == original_ && recordSerial_ == record->editSerial
      && step_ == step && current == (displayed_ ? displayed_ : original_))
    return;
  if (store != store_ || current != displayed_)
    clear();

  store_ = store;
  original_ = final;
  recordSerial_ = record->editSerial;
  step_ = step;
  const auto generation = ++generation_;
  auto *watcher = new QFutureWatcher<Chunk>(this);
  connect(watcher, &QFutureWatcher<Chunk>::finished, this,
          [this, watcher, generation, valid = cad_->editGuard(*record)] {
    watcher->deleteLater();
    if (generation != generation_ || !store_ || !valid())
      return;
    const auto next = watcher->result();
    if (!next) {
      // A missing step cannot leave the playhead claiming an unavailable
      // preview. Closing restores the original chunk synchronously.
      cad_->closeTimeline(false);
      return;
    }
    const auto previous = displayed_ ? displayed_ : original_;
    displayed_ = next;
    substitute(*store_, previous, next);
  }, Qt::QueuedConnection);
  watcher->setFuture(QtConcurrent::run(
      [path = record->buildSteps.at(step).stlPath, volume = final->volMatrix,
       center = mesh->get_init_shift(), artifacts = cad_->retainArtifacts()] {
        Q_UNUSED(artifacts);
        return readStep(path, volume, center);
      }));
}
} // namespace OWzx
