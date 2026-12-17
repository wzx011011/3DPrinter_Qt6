#include "core/services/UndoCommands.h"
#include "core/services/ProjectService.h"

#include <libslic3r/Model.hpp>
#include <QPointer>

struct ModelImportCommand::State {
  QPointer<ProjectService> project;
  int first = 0;
  QList<quint64> ids;
  QString previousName, previousSource, importedName, importedSource;
  std::unique_ptr<OWzx::PartPlateList> initialLayout;
  std::unique_ptr<Slic3r::Model> detached;
  struct Membership { int plate, object, instance; };
  QList<Membership> members;
  QList<std::shared_ptr<const OWzx::MeshChunk>> chunks;

  void exchangeScene(ProjectService &p)
  {
    auto *other = detached.release();
    detached.reset(p.model_);
    p.model_ = other;
    p.m_plateList->swapLayout(*initialLayout);
    p.m_plateList->setModel(p.model_);
  }
};

ModelImportCommand::ModelImportCommand(ProjectService *p, bool replacesEmptyScene, const QString &label)
    : QUndoCommand(label), state_(std::make_unique<State>())
{
  auto &s = *state_;
  s.project = p;
  s.first = p->modelCount();
  s.previousName = p->projectName_;
  s.previousSource = p->sourceFilePath_;
  if (replacesEmptyScene) {
    // Only the pristine-document path resets and auto-arranges plates.
    s.initialLayout = std::make_unique<OWzx::PartPlateList>();
    p->m_plateList->swapLayout(*s.initialLayout);
  }
}

ModelImportCommand::~ModelImportCommand() = default;

bool ModelImportCommand::finish()
{
  auto &s = *state_;
  auto &p = *s.project;
  if (!s.initialLayout && !p.lastImportMergedIntoScene())
    return false;
  for (int i = s.first; i < p.modelCount(); ++i)
    s.ids.append(p.undoObjectId(i));
  s.importedName = p.projectName_;
  s.importedSource = p.sourceFilePath_;
  return !s.ids.isEmpty();
}

void ModelImportCommand::undo()
{
  auto &s = *state_;
  if (!s.project || s.detached)
    return;
  auto &p = *s.project;
  // Never delete a different object after a document replacement. A delete
  // followed by its undo may have recreated objects with fresh engine IDs.
  if (!p.model_ || p.modelCount() != s.first + s.ids.size())
    return;
  for (int i = 0; i < s.ids.size(); ++i)
    if (p.undoObjectId(s.first + i) != s.ids[i])
      return;

  s.detached = std::make_unique<Slic3r::Model>();
  for (int i = s.first; i < p.modelCount(); ++i) {
    const auto *object = p.model_->objects[size_t(i)];
    for (int j = 0; j < int(object->volumes.size()); ++j) {
      const auto *volume = object->volumes[size_t(j)];
      if (auto chunk = p.m_meshBufferPool.findReusable(
              volume->id().id, &volume->mesh().its, p.volumeLocalMatrix(i, j)))
        s.chunks.append(std::move(chunk));
    }
    if (!s.initialLayout) {
      // Model::add_object clones metadata and shares immutable meshes.
      s.detached->add_object(*object);
      for (int j = 0; j < int(object->instances.size()); ++j) {
        const int plate = p.m_plateList->findInstanceBelongs(i, j);
        if (plate >= 0)
          s.members.append({plate, i, j});
      }
    }
  }
  if (s.initialLayout) {
    s.exchangeScene(p);
  } else {
    for (const auto &member : s.members)
      p.m_plateList->plate(member.plate)->removeInstance(member.object, member.instance);
    while (int(p.model_->objects.size()) > s.first)
      p.model_->delete_object(p.model_->objects.size() - 1);
  }
  publish(false);
}

void ModelImportCommand::redo()
{
  auto &s = *state_;
  if (!s.project || !s.detached) // QUndoStack::push after successful adoption
    return;
  auto &p = *s.project;
  if (!p.model_ || p.modelCount() != s.first)
    return;
  if (s.initialLayout) {
    s.exchangeScene(p);
  } else {
    for (const auto &member : s.members)
      if (!p.m_plateList->plate(member.plate))
        return;
    for (const auto *object : s.detached->objects)
      p.model_->add_object(*object);
    for (const auto &member : s.members)
      p.m_plateList->plate(member.plate)->addInstance(member.object, member.instance);
    s.members.clear();
  }
  for (int i = 0; i < s.ids.size(); ++i) {
    const auto id = quint64(p.model_->objects[size_t(s.first + i)]->id().id);
    if (id != s.ids[i])
      p.restoredObjectOrigins_.insert(id, s.ids[i]);
  }
  for (const auto &chunk : s.chunks)
    p.m_meshBufferPool.store(chunk);
  s.chunks.clear();
  s.detached.reset();
  publish(true);
}

void ModelImportCommand::publish(bool restoring)
{
  auto &s = *state_;
  auto &p = *s.project;
  // A Save As performed after import owns the document path permanently.
  if (p.currentProjectPath_.isEmpty()
      && p.sourceFilePath_ == (restoring ? s.previousSource : s.importedSource)) {
    p.sourceFilePath_ = restoring ? s.importedSource : s.previousSource;
    p.projectName_ = restoring ? s.importedName : s.previousName;
  }
  p.syncObjectMetadataMirrors();
  emit p.projectChanged();
  emit p.plateDataLoaded(p.plateCount());
  emit p.plateSelectionChanged();
}
