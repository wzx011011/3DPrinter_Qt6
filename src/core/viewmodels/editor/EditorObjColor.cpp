#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/project/ObjColorImport.h"

#include <QColor>
#include <QSet>
#include <utility>

namespace Obj = OWzx::ObjColor;

namespace {
constexpr int paintLimit = int(Slic3r::EnforcerBlockerType::ExtruderMax);
constexpr int newPhysical = -1;
constexpr int unpainted = 0;

struct Choices {
  QList<int> ids;
  QStringList names, colors, labels;
  QList<QStringList> recipes;
  int physical = 0;
  int total = 0;
  int capacity = 0;

  bool operator==(const Choices &rhs) const {
    return ids == rhs.ids && names == rhs.names && colors == rhs.colors
        && recipes == rhs.recipes && physical == rhs.physical && total == rhs.total
        && capacity == rhs.capacity;
  }
};

Choices choicesFor(const ConfigViewModel *config, const ProjectService *project)
{
  Choices options;
  const QStringList colors = config ? config->slotFilamentColours() : project->plateFilamentColours();
  options.total = config ? config->filamentSlotCount() : int(colors.size());
  options.physical = config ? config->physicalFilamentSlotCount() : options.total;
  const auto add = [&](int id, const QString &name, const QString &color = QString()) {
    options.ids.append(id);
    options.names.append(name);
    options.colors.append(color);
    options.labels.append(id > 0 ? QString::number(id) : QString());
  };
  add(unpainted, EditorViewModel::tr("保留未涂色"));
  if (config) {
    const auto state = config->filamentSlots();
    options.recipes = {state.mixedFlags, state.mixedComponents, state.mixedSublayerRatios,
                       state.mixedGradientFlags, state.mixedGradientRange,
                       state.mixedGradientCurve, state.mixedGradientPerPart, state.mixedSources};
    options.capacity = std::max(0, std::min(paintLimit - options.physical,
                                            int(MAXIMUM_EXTRUDER_NUMBER) - options.total));
    if (options.capacity)
      add(newPhysical, EditorViewModel::tr("新增同色实体耗材"));
  }
  for (int slot = 0; slot < std::min(options.total, paintLimit); ++slot) {
    const bool mixed = config && config->isMixedFilamentSlot(slot);
    if (mixed && config->mixedFilamentSlotBroken(slot))
      continue;
    const QString preset = config ? config->filamentPresetForSlot(slot) : QString();
    const auto name = mixed ? EditorViewModel::tr("%1 · 混色").arg(slot + 1)
                            : EditorViewModel::tr("%1 · %2").arg(slot + 1).arg(preset);
    const QColor color(colors.value(slot));
    add(slot + 1, name, color.isValid() ? color.name().toUpper() : QString());
  }
  return options;
}
} // namespace

struct EditorViewModel::ObjDraft {
  std::shared_ptr<const Obj::Import> source;
  Obj::Targets targets;
  int first = 0;
  Choices choices;
  QVariantList colors;
  QList<int> assigned;
  QSet<int> editedRows;
  QString error;
  std::shared_ptr<std::atomic_bool> cancel;
  bool committing = false;
  bool choicesChanged = false;
  QMetaObject::Connection slotsChanged;
  ~ObjDraft() { QObject::disconnect(slotsChanged); }

  bool valid() const {
    const auto extra = assigned.count(newPhysical);
    if (extra > choices.capacity || assigned.isEmpty() || assigned.count(unpainted) == assigned.size())
      return false;
    for (int id : assigned)
      if (!choices.ids.contains(id) || (id > choices.physical && id + extra > paintLimit))
        return false;
    return true;
  }
};

bool EditorViewModel::containsObjFile(const QStringList &paths)
{
  return std::any_of(paths.cbegin(), paths.cend(), [](const QString &path) {
    return path.endsWith(QStringLiteral(".obj"), Qt::CaseInsensitive);
  });
}

bool EditorViewModel::loadObjFiles(int plate, const QStringList &paths, bool grouped,
                                   bool singleObject, bool autoDrop)
{
  if (!projectService_->loadObjFilesForEditor(plate, paths, grouped, singleObject, autoDrop)) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  m_objBatchLoading = true;
  m_pendingLoadIsModelImport = true;
  m_preLoadModelCount = projectService_->modelCount();
  statusText_ = tr("正在加载...");
  emit stateChanged();
  return true;
}

void EditorViewModel::promptImportedUnits(int first)
{
  const auto names = projectService_->objectNames();
  for (int i = first; i < projectService_->modelCount(); ++i) {
    const int hint = projectService_->loadedObjectUnitHint(i);
    if (hint) {
      emit unitConversionPromptRequested(i, hint, names.value(i));
      break;
    }
  }
}

void EditorViewModel::beginObjColorMapping(int first)
{
  auto source = projectService_->takeImportedObjColors();
  if (!source || !projectService_->rawModel())
    return;
  auto targets = Obj::locate(*projectService_->rawModel(), first, *source);
  if (!Obj::current(*projectService_->rawModel(), targets, *source)) {
    statusText_ = tr("模型已更改，无法应用 OBJ 颜色。");
    return;
  }
  m_objDraft = std::make_shared<ObjDraft>();
  m_objDraft->source = std::move(source);
  m_objDraft->targets = std::move(targets);
  m_objDraft->first = first;
  resetObjColors();
  if (m_objDraft && configViewModel_) {
    // Remember intermediate removals even if a replacement later has the
    // same slot number, name and colour. Only syncObjRecipe can advance
    // the snapshot after a verified insertion without a fresh selection.
    m_objDraft->slotsChanged = connect(configViewModel_, &ConfigViewModel::sliceAffectingConfigChanged,
        this, [this, weak = std::weak_ptr<ObjDraft>(m_objDraft)] {
          const auto draft = weak.lock();
          if (!draft || draft != m_objDraft || draft->committing || draft->choicesChanged)
            return;
          draft->choicesChanged = !(draft->choices == choicesFor(configViewModel_, projectService_));
        });
  }
  if (m_objDraft)
    emit objColorMappingRequested(projectService_->objectNames().value(pendingObjObjectIndex()));
}

void EditorViewModel::discardStaleObjColors()
{
  if (m_objDraft && !m_objDraft->committing
      && (!projectService_->rawModel()
          || !Obj::current(*projectService_->rawModel(), m_objDraft->targets, *m_objDraft->source)))
    finishObjColorMapping(false);
}

void EditorViewModel::finishObjColorMapping(bool resume)
{
  auto draft = std::exchange(m_objDraft, {});
  if (!draft)
    return;
  if (draft->cancel)
    draft->cancel->store(true);
  emit pendingObjColorsChanged();
  emit objColorMappingChanged();
  if (resume) {
    promptImportedUnits(draft->first);
    if (m_archiveImportActive)
      startNextArchiveImport();
  } else if (m_archiveImportActive) {
    finishArchiveImportSequence();
  }
}

void EditorViewModel::dismissPendingObjColors()
{
  if (m_objDraft && !m_objDraft->committing)
    finishObjColorMapping(true);
}

QVariantList EditorViewModel::pendingObjColors() const
{
  return m_objDraft ? m_objDraft->colors : QVariantList{};
}

int EditorViewModel::pendingObjObjectIndex() const
{
  return m_objDraft ? m_objDraft->targets.front().object : -1;
}

// Keep the combo models stable as individual row selections change.
QVariantMap EditorViewModel::objColorChoices() const
{
  if (!m_objDraft)
    return {};
  const auto &choices = m_objDraft->choices;
  QVariantList ids;
  for (int id : choices.ids)
    ids.append(id);
  return {{QStringLiteral("ids"), ids}, {QStringLiteral("names"), choices.names},
          {QStringLiteral("colors"), choices.colors}, {QStringLiteral("labels"), choices.labels}};
}

QVariantMap EditorViewModel::objColorMapping() const
{
  if (!m_objDraft)
    return {};
  const auto &draft = *m_objDraft;
  QVariantList selected;
  for (int id : draft.assigned)
    selected.append(draft.choices.ids.indexOf(id));
  const auto extra = draft.assigned.count(newPhysical);
  QString error = draft.error;
  if (error.isEmpty() && extra > draft.choices.capacity)
    error = tr("最多还可新增 %1 个可涂色耗材。请重新分配颜色。").arg(draft.choices.capacity);
  else if (error.isEmpty() && !draft.valid() && draft.assigned.count(unpainted) != draft.assigned.size())
    error = tr("新增后混色槽将超出可涂色范围（1–%1）。").arg(paintLimit);
  return {{QStringLiteral("maximum"), int(draft.source->levels.size())},
          {QStringLiteral("parts"), int(draft.targets.size())},
          {QStringLiteral("uncolored"), draft.source->uncoloredFaces},
          {QStringLiteral("selected"), selected},
          {QStringLiteral("newCount"), extra},
          {QStringLiteral("busy"), bool(draft.cancel)},
          {QStringLiteral("canApply"), draft.valid() && !draft.cancel},
          {QStringLiteral("error"), error}};
}

bool EditorViewModel::assignObjColor(int row, int filamentId)
{
  if (!m_objDraft || m_objDraft->cancel || row < 0 || row >= m_objDraft->assigned.size()
      || !m_objDraft->choices.ids.contains(filamentId))
    return false;
  if (m_objDraft->choicesChanged) {
    m_objDraft->error = tr("耗材已更改。请重置后重新分配。");
    emit objColorMappingChanged();
    return false;
  }
  m_objDraft->assigned[row] = filamentId;
  m_objDraft->editedRows.insert(row);
  m_objDraft->error.clear();
  emit objColorMappingChanged();
  return true;
}

// Only a verified append or an insertion at the physical boundary may
// advance this draft. Never reinterpret a removed slot as its successor.
bool EditorViewModel::syncObjRecipe(int row, int assignedId, int inserted, bool appended)
{
  discardStaleObjColors();
  if (!m_objDraft || m_objDraft->cancel || row < 0 || row >= m_objDraft->assigned.size())
    return false;
  auto &draft = *m_objDraft;
  const auto &before = draft.choices;
  const auto after = choicesFor(configViewModel_, projectService_);
  const auto remap = [&](int id) { return id > before.physical ? id + inserted : id; };
  bool valid = inserted >= 0 && before.physical + inserted == after.physical
      && before.total + inserted + int(appended) == after.total;
  if (!inserted && !appended)
    valid &= !draft.choicesChanged && before == after;
  for (int i = 0; valid && i < before.ids.size(); ++i) {
    const int id = before.ids.at(i);
    if (id <= 0)
      continue;
    const int next = after.ids.indexOf(remap(id));
    valid = next >= 0 && before.colors.at(i) == after.colors.at(next);
    if (valid && id <= before.physical)
      valid = before.names.at(i) == after.names.at(next);
    if (valid && id > before.physical)
      for (int c = 0; c < before.recipes.size(); ++c)
        valid &= before.recipes[c].value(id - 1) == after.recipes[c].value(remap(id) - 1);
  }
  if (!valid || (assignedId > 0 && !after.ids.contains(assignedId))) {
    draft.error = tr("耗材已更改。请重置后重新分配。");
    emit objColorMappingChanged();
    return false;
  }
  if (inserted || appended) {
    for (int &id : draft.assigned)
      id = remap(id);
    draft.choices = after;
    draft.choicesChanged = false;
    emit pendingObjColorsChanged();
    emit objColorMappingChanged();
  }
  return assignedId < 0 || assignObjColor(row, assignedId);
}

bool EditorViewModel::setObjColorLimit(int count)
{
  if (!m_objDraft || m_objDraft->cancel || count < 1 || size_t(count) > m_objDraft->source->levels.size())
    return false;
  if (m_objDraft->choicesChanged) {
    m_objDraft->error = tr("耗材已更改。请重置后重新分配。");
    emit objColorMappingChanged();
    return false;
  }
  if (count != m_objDraft->colors.size())
    matchObjColors(count, false, true);
  return true;
}

void EditorViewModel::resetObjColors(bool nearestOnly)
{
  if (!m_objDraft || m_objDraft->cancel)
    return;
  matchObjColors(nearestOnly && !m_objDraft->colors.empty() ? int(m_objDraft->colors.size())
                                                           : int(m_objDraft->source->levels.size()), nearestOnly);
}

void EditorViewModel::matchObjColors(int count, bool nearestOnly, bool keepAssignments)
{
  auto &draft = *m_objDraft;
  const auto &level = draft.source->levels[count - 1];
  auto choices = choicesFor(configViewModel_, projectService_);
  QHash<QRgb, int> edited;
  if (keepAssignments && draft.choices == choices)
    for (const int row : std::as_const(draft.editedRows))
      edited.insert(QColor(draft.colors[row].toString()).rgb(), draft.assigned[row]);
  draft.colors.clear();
  draft.assigned.clear();
  draft.editedRows.clear();
  draft.error.clear();
  draft.choices = std::move(choices);
  draft.choicesChanged = false;
  int remaining = draft.choices.capacity;
  for (const auto rgb : level.colors)
    if (edited.value(rgb) == newPhysical)
      --remaining;
  for (const auto rgb : level.colors) {
    draft.colors.append(QColor(rgb).name().toUpper());
    if (edited.contains(rgb)) {
      draft.editedRows.insert(int(draft.assigned.size()));
      draft.assigned.append(edited.value(rgb));
      continue;
    }
    double best = std::numeric_limits<double>::infinity();
    int nearest = unpainted;
    for (int i = 0; i < draft.choices.ids.size(); ++i) {
      const QColor target(draft.choices.colors[i]);
      if (!target.isValid())
        continue;
      const double delta = Obj::distance(rgb, target);
      if (delta < best) {
        best = delta;
        nearest = draft.choices.ids[i];
      }
    }
    // TextureImportDialog proposes a new colour above CIEDE2000 5.
    if (!nearestOnly && best > 5 && remaining > 0) {
      --remaining;
      nearest = newPhysical;
    }
    draft.assigned.append(nearest);
  }
  emit pendingObjColorsChanged();
  emit objColorMappingChanged();
}

bool EditorViewModel::applyPendingObjColors()
{
  discardStaleObjColors();
  if (!m_objDraft || m_objDraft->cancel || !m_objDraft->valid() || projectService_->loading())
    return false;
  const auto draft = m_objDraft;
  const auto available = [this, draft] {
    if (projectService_->loading() || projectService_->isSaving()) {
      draft->error = tr("工程正在读写，请稍后重试。");
      return false;
    }
    if (draft->choicesChanged || !(draft->choices == choicesFor(configViewModel_, projectService_))) {
      draft->error = tr("耗材已更改。请重置后重新分配。");
      return false;
    }
    return true;
  };
  if (!available()) {
    emit objColorMappingChanged();
    return false;
  }

  const int first = draft->choices.physical;
  OWzx::FilamentSlotEdit edit{OWzx::FilamentSlotEdit::Insert, first};
  edit.insertCount = int(draft->assigned.count(newPhysical));
  QList<int> ids;
  QStringList additions;
  for (int i = 0; i < draft->assigned.size(); ++i) {
    const int id = draft->assigned[i];
    if (id == newPhysical) {
      additions.append(draft->colors[i].toString());
      ids.append(first + int(additions.size()));
    } else {
      ids.append(edit.remapId(id));
    }
  }

  draft->error.clear();
  draft->cancel = std::make_shared<std::atomic_bool>(false);
  emit objColorMappingChanged();
  using Result = std::shared_ptr<const Obj::Paint>;
  auto *watcher = new QFutureWatcher<Result>(this);
  const auto stop = connect(this, &QObject::destroyed, watcher, [cancel = draft->cancel] {
    if (cancel)
      cancel->store(true);
  });
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, draft, edit, additions, available, stop] {
    disconnect(stop);
    watcher->deleteLater();
    discardStaleObjColors();
    if (draft != m_objDraft)
      return;
    auto paint = watcher->result();
    bool success = false;
    if (paint && available()) {
      auto *project = projectService_;
      auto *config = configViewModel_;
      const auto targets = draft->targets;
      QList<quint64> origins;
      std::vector<size_t> facetCounts;
      origins.reserve(qsizetype(targets.size()));
      facetCounts.reserve(targets.size());
      for (const auto &target : targets)
        origins.append(project->undoObjectId(target.object));
      if (draft->source) {
        for (const auto &part : draft->source->parts)
          facetCounts.push_back(part.mesh ? part.mesh->facets_count() : 0);
      }
      auto valid = [project, targets, origins, facetCounts] {
        const auto *model = project ? project->rawModel() : nullptr;
        if (!model || targets.size() != facetCounts.size())
          return false;
        for (size_t i = 0; i < targets.size(); ++i) {
          const auto &target = targets[i];
          if (size_t(target.object) >= model->objects.size())
            return false;
          const auto *object = model->objects[target.object];
          if (!object || project->undoObjectId(target.object) != origins[qsizetype(i)]
              || size_t(target.volume) >= object->volumes.size())
            return false;
          const auto *volume = object->volumes[target.volume];
          if (!volume || volume->mesh().facets_count() != facetCounts[i])
            return false;
          // While the original live object instance remains, also reject
          // volume replacement/reordering on the same object.
          if (quint64(object->id().id) == target.objectId
              && quint64(volume->id().id) != target.volumeId)
            return false;
        }
        return true;
      };
      std::function<bool()> insert;
      if (edit.insertCount)
        insert = [config, edit, additions] {
          if (!config || !config->insertPhysicalFilamentSlots(edit.insertCount))
            return false;
          for (int i = 0; i < edit.insertCount; ++i)
            if (!config->setFilamentColourForSlot(edit.slot + i, additions[i]))
              return false;
          return true;
        };
      draft->committing = true;
      success = changeFilamentSlot(edit, tr("分配 OBJ 颜色"), insert,
          [this, project, targets, paint, global = !additions.isEmpty()](bool forward) {
            const auto changed = Obj::write(*project->rawModel(), targets, *paint, forward);
            if (!global) {
              QSet<int> plates;
              for (const int object : changed)
                for (const int plate : project->platesForObjectInstances(object))
                  plates.insert(plate);
              invalidateSliceResultsForPlates(plates.values());
            }
            if (auto *engine = cachedPaintEngineForKind(int(PaintKind::Mmu)))
              for (const auto &target : targets)
                engine->invalidateVolume(target.object, target.volume);
          }, valid);
      draft->committing = false;
    }
    if (draft != m_objDraft)
      return;
    if (success) {
      finishObjColorMapping(true);
    } else {
      draft->cancel.reset();
      if (draft->error.isEmpty())
        draft->error = tr("无法分配颜色。请检查涂装和耗材槽位后重试。");
      emit objColorMappingChanged();
    }
  }, Qt::QueuedConnection);
  watcher->setFuture(QtConcurrent::run([source = draft->source, cancel = draft->cancel, ids]() -> Result {
    try {
      return Obj::paint(*source, ids, *cancel);
    } catch (const std::exception &) {
      return {};
    }
  }));
  return true;
}
