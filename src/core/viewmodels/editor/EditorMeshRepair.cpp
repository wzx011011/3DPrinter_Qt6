#include "core/viewmodels/EditorViewModel.h"
#include "core/services/ProjectService.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/project/MeshRepairTransaction.h"
#include "core/util/UiSettings.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {
using Repair = OWzx::MeshRepairTransaction;

class MeshRepairCommand final : public QUndoCommand
{
public:
  MeshRepairCommand(ProjectService *project, std::shared_ptr<Repair> repair, const QString &text)
      : QUndoCommand(text), project_(project), repair_(std::move(repair)) {}

  void undo() override { exchange(); }
  void redo() override
  {
    if (initial_)
      initial_ = false;
    else
      exchange();
  }
private:
  void exchange()
  {
    if (!project_ || !project_->applyMeshRepair(*repair_))
      setObsolete(true);
  }
  QPointer<ProjectService> project_;
  std::shared_ptr<Repair> repair_;
  bool initial_ = true;
};
} // namespace

bool EditorViewModel::isMeshRepair(const QUndoCommand *command)
{
  return dynamic_cast<const MeshRepairCommand *>(command) != nullptr;
}

Repair::Targets EditorViewModel::meshRepairTargets(int singleObject) const
{
  Repair::Targets targets;
  if (!projectService_)
    return targets;
  if (singleObject < 0 && hasSelectedVolume()) {
    for (int part : m_selectedVolumeIndices)
      targets.append({m_selectedVolumeObjectSourceIndex, part});
  } else {
    // FixModelByCgal.cpp repairs all volumes for an object selection,
    // including modifiers. A part selection above never expands to siblings.
    const auto objects = singleObject < 0 ? m_selectedSourceIndices.values() : QList<int>{singleObject};
    for (int obj : objects) {
      const int count = projectService_->objectVolumeCount(obj);
      if (count == 0)
        return {};
      for (int part = 0; part < count; ++part)
        targets.append({obj, part});
    }
  }
  std::sort(targets.begin(), targets.end());
  return targets;
}

void EditorViewModel::requestMeshRepair(bool cutResults)
{
  runMeshRepair(cutResults ? m_pendingNonManifoldVolumes : meshRepairTargets(), cutResults, true);
}

void EditorViewModel::cancelMeshRepair()
{
  if (m_meshRepair)
    m_meshRepair->cancel();
}

bool EditorViewModel::runMeshRepair(const Repair::Targets &targets, bool cutResults, bool background)
{
  if (m_meshRepair)
    return false;
  if (!projectService_ || targets.isEmpty()) {
    emit objectRepairFinished(false, 0, 0, tr("请先选择一个对象"));
    return false;
  }
  if (cutResults) {
    for (qsizetype i = 0; i < targets.size(); ++i) {
      const auto [obj, part] = targets[i];
      if (!m_pendingCutVolumeIds.value(i)
          || m_pendingCutVolumeIds.value(i) != projectService_->volumeStableId(obj, part)) {
        emit objectRepairFinished(false, 0, 0, ProjectService::tr("The repair target has changed."));
        return false;
      }
    }
  }
  const bool keep = OWzx::uiSettings().value(QStringLiteral("keep_painting"), false).toBool();
  auto job = std::make_shared<Repair>(*projectService_, targets, keep);
  if (!background) {
    job->compute();
    return finishMeshRepair(job, cutResults);
  }

  // Only the immutable inputs enter the worker. A queued result cannot
  // publish over a changed selection, another cut, or an edited volume.
  m_meshRepair = job;
  auto *watcher = new QFutureWatcher<void>(this);
  const auto stop = connect(this, &QObject::destroyed, watcher, [job] { job->cancel(); });
  connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher, job, targets, cutResults, stop] {
    disconnect(stop);
    watcher->deleteLater();
    if (m_meshRepair != job)
      return;
    if (!job->cancelled()) {
      if (targets != (cutResults ? m_pendingNonManifoldVolumes : meshRepairTargets()))
        emit objectRepairFinished(false, job->openEdgesBefore(), job->openEdgesBefore(),
                                  ProjectService::tr("The repair target has changed."));
      else
        finishMeshRepair(job, cutResults);
    }
    m_meshRepair.reset();
    emit meshRepairBusyChanged();
  }, Qt::QueuedConnection);
  emit meshRepairBusyChanged();
  watcher->setFuture(QtConcurrent::run([job] { job->compute(); }));
  return true;
}

bool EditorViewModel::finishMeshRepair(const std::shared_ptr<Repair> &job, bool cutResults)
{
  const int before = job->openEdgesBefore();
  const bool ok = projectService_->applyMeshRepair(*job);
  if (ok && job->modified() && m_undoManager)
    m_undoManager->push(new MeshRepairCommand(projectService_, job,
        cutResults ? tr("Repair non-manifold cut edges") : tr("Fix model")));
  if (ok && cutResults)
    dismissPendingNonManifoldCutResults();

  if (!ok)
    statusText_ = projectService_->lastError();
  else if (!job->modified())
    statusText_ = tr("模型已是完整流形，无需修复");
  else {
    statusText_ = before > 0 ? tr("模型已修复：已修复 %1 条开放边").arg(before) : tr("模型已修复");
    if (job->paintingRemoved())
      statusText_ += QLatin1Char('\n') + tr("Some painting was removed during repair.");
  }
  emit workspaceStatusChanged();
  emit objectRepairFinished(ok, before, ok ? 0 : before, statusText_);
  return ok;
}
