// EditorMultiNozzleSurface.cpp — the EditorViewModel multi-nozzle / IDEX-IQEX
// user-facing surface (multi-nozzle batch B), split from EditorPlateCoordinator
// (PHASE-E-SIZE: per-TU <= 2000 lines).
//
// Contents:
//  - the plate mapping UI boundary (per-filament extruder/nozzle/volume slot
//    writes, badges, nozzle-selector descriptor),
//  - the IDEX/IQEX parallel surface (mode roster + effective mode + zone
//    layout via Slic3r::compute_imex_zone_layout + the LeftSidebar badge
//    refresh cluster),
//  - the undo/redo manager wiring (the history cursor drives the badge
//    surface).
//
// Source truth: third_party/OrcaSlicer IMEXZones.cpp / PartPlate.cpp
// (get_effective_imex_mode / set_imex_mode / render_imex_zones) +
// MultiNozzleService contracts — see docs/源码对照迁移任务追踪.md 批次 B.

#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/TextureDisplacementService.h" // B5-A: setUndoRedoManager forward to the lazy service

using namespace OWzx::EditorInternal;


// ── Undo/Redo wiring (moved from EditorViewModel.cpp, PHASE-E-SIZE) ─────────
// The undo/redo manager drives the plate-map commands (multi-nozzle batch A/B
// push PlateFilamentMapCommand here); undo/redo replays them through the
// service directly (bypassing the viewmodel write paths), so the nozzle badge
// / parallel-zone surface must follow the history cursor.
void EditorViewModel::setUndoRedoManager(UndoRedoManager *manager)
{
  if (m_undoManager == manager)
    return;
  // Disconnect from old manager
  if (m_undoManager)
    disconnect(m_undoManager, nullptr, this, nullptr);
  m_undoManager = manager;
  if (m_undoManager)
  {
    connect(m_undoManager, &UndoRedoManager::stateChanged, this, &EditorViewModel::historyAndClipboardChanged);
    connect(m_undoManager, &UndoRedoManager::stateChanged, this,
            [this]() { refreshImexParallelZones(); });
  }
  // B5-A: the texture-displacement service (when already created) pushes its
  // layer-stack and bake commands through the same history cursor.
  if (m_textureDisplacementService)
    m_textureDisplacementService->setUndoRedoManager(manager);
}


// ── Multi-nozzle batch B: plate mapping UI boundary ─────────────────────────

QList<int> EditorViewModel::plateFilamentMaps(int plateIndex) const
{
  return projectService_ ? projectService_->plateFilamentMaps(plateIndex)
                         : QList<int>();
}

bool EditorViewModel::setPlateFilamentExtruderForSlot(int plateIndex, int slotIndex,
                                                      int extruderId)
{
  if (!projectService_)
    return false;
  if (slotIndex < 0 || extruderId < 1)
    return false;
  // Rewrite the whole map with only this slot changed (upstream manual map
  // edits replace the full filament_maps array, PartPlate::set_filament_maps).
  // The clamp keeps the 1-based id inside the physical extruder count.
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  const int extruderCount = std::max(1, int(profile.extruders.size()));
  QList<int> maps = projectService_->plateFilamentMaps(plateIndex);
  const int filamentCount = configViewModel_ ? configViewModel_->filamentSlotCount() : 0;
  if (maps.isEmpty() && filamentCount > 0)
  {
    // Upstream PartPlate default when no explicit map exists: slot i ->
    // extruder min(i+1, extruderCount) (MultiNozzleService::clampExtruderMap
    // default seeding, PrintConfig.cpp semantics).
    maps.reserve(filamentCount);
    for (int i = 0; i < filamentCount; ++i)
      maps.append(std::min(i + 1, extruderCount));
  }
  if (slotIndex >= maps.size())
    return false;
  maps[slotIndex] = std::clamp(extruderId, 1, extruderCount);
  // Keep the plate's current mode; only the map changes (same semantics as
  // the auto-assign write above). The write itself is undoable: the before-map
  // restores verbatim (upstream manual map edits are user actions on the
  // plater and enter the undo stack).
  const int currentMode = projectService_->plateFilamentMapMode(plateIndex);
  const QList<int> before = projectService_->plateFilamentMaps(plateIndex);
  if (!projectService_->setPlateFilamentMap(plateIndex, currentMode, maps))
    return false;
  if (m_undoManager && before != maps)
  {
    const QPointer<ProjectService> project(projectService_);
    m_undoManager->push(new PlateFilamentMapCommand(
        QObject::tr("修改耗材喷头映射"),
        [project, plateIndex, currentMode, before, maps](bool forward) {
          if (!project)
            return;
          project->setPlateFilamentMap(plateIndex, currentMode, forward ? maps : before);
        }));
  }
  // The LeftSidebar badges mirror the plate's extruder assignment.
  refreshImexParallelZones();
  emit stateChanged();
  return true;
}

bool EditorViewModel::setPlateFilamentNozzleForSlot(int plateIndex, int slotIndex,
                                                    int nozzleGroup)
{
  if (!projectService_)
    return false;
  if (slotIndex < 0 || nozzleGroup < 0)
    return false;
  QList<int> maps = projectService_->plateFilamentNozzleMap(plateIndex);
  const int filamentCount = configViewModel_ ? configViewModel_->filamentSlotCount() : 0;
  if (maps.isEmpty() && filamentCount > 0)
    maps = projectService_->plateFilamentMaps(plateIndex);  // nozzle map seeds from the extruder map
  if (slotIndex >= maps.size())
    return false;
  maps[slotIndex] = nozzleGroup;
  const bool ok = setPlateFilamentNozzleMap(plateIndex, maps);
  if (ok)
    refreshImexParallelZones();
  return ok;
}

bool EditorViewModel::setPlateFilamentVolumeForSlot(int plateIndex, int slotIndex,
                                                    int volumeType)
{
  if (!projectService_)
    return false;
  if (slotIndex < 0 || volumeType < 0)
    return false;
  QList<int> maps = projectService_->plateFilamentVolumeMap(plateIndex);
  const int filamentCount = configViewModel_ ? configViewModel_->filamentSlotCount() : 0;
  if (maps.isEmpty() && filamentCount > 0)
    maps = projectService_->plateFilamentMaps(plateIndex);  // volume map seeds from the extruder map
  if (slotIndex >= maps.size())
    return false;
  maps[slotIndex] = volumeType;
  const bool ok = setPlateFilamentVolumeMap(plateIndex, maps);
  if (ok)
    refreshImexParallelZones();
  return ok;
}

QStringList EditorViewModel::plateFilamentNozzleBadges(int plateIndex) const
{
  QStringList badges;
  if (!projectService_ || !configViewModel_)
    return badges;
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  const int filamentCount = configViewModel_->filamentSlotCount();
  if (filamentCount <= 0)
    return badges;
  // A single-Standard-extruder printer has no per-slot nozzle information to
  // convey (upstream shows nothing per filament row either) — empty badges
  // keep the LeftSidebar rows clean.
  if (!profile.multiNozzle)
  {
    for (int i = 0; i < filamentCount; ++i)
      badges.append(QString());
    return badges;
  }

  // Resolve each slot's physical extruder: the explicit plate map when set,
  // else the upstream default seeding (slot i -> extruder min(i+1, N)).
  QList<int> extruderMap = projectService_->plateFilamentMaps(plateIndex);
  const int extruderCount = std::max(1, int(profile.extruders.size()));
  if (int(extruderMap.size()) < filamentCount)
  {
    QList<int> seeded = extruderMap;
    seeded.reserve(filamentCount);
    for (int i = int(extruderMap.size()); i < filamentCount; ++i)
      seeded.append(std::min(i + 1, extruderCount));
    extruderMap = seeded;
  }

  // Per-extruder nozzle summary: diameter + volume-type suffix. The Hybrid
  // marker (nvtHybrid) has no single per-filament flow — print as plain
  // "E<n> · <diameter>" (upstream shows the volume type per nozzle, not per
  // filament slot, for Hybrid extruders).
  auto volumeSuffix = [](int volumeType) -> QString {
    switch (Slic3r::NozzleVolumeType(volumeType))
    {
    case Slic3r::NozzleVolumeType::nvtHighFlow:
      return QStringLiteral("HF");
    case Slic3r::NozzleVolumeType::nvtExtraHighFlow:
      return QStringLiteral("EHF");
    case Slic3r::NozzleVolumeType::nvtStandard:
    default:
      return {};
    }
  };

  badges.reserve(filamentCount);
  for (int i = 0; i < filamentCount; ++i)
  {
    const int extruderId = extruderMap.value(i, 1);
    const int index = std::clamp(extruderId, 1, extruderCount) - 1;
    if (index >= int(profile.extruders.size()))
    {
      badges.append(QString());
      continue;
    }
    const OWzx::NozzleCapability &cap = profile.extruders[size_t(index)];
    QString text = QStringLiteral("E%1 · %2").arg(cap.extruderId).arg(cap.diameter, 0, 'f', 1);
    if (const QString suffix = volumeSuffix(cap.volumeType); !suffix.isEmpty())
      text += QStringLiteral(" (%1)").arg(suffix);
    badges.append(text);
  }
  return badges;
}

// ── IDEX/IQEX parallel printing (multi-nozzle batch B) ──────────────────────

bool EditorViewModel::imexParallelAvailable() const
{
  return m_imexParallelAvailable;
}

QStringList EditorViewModel::imexParallelModes() const
{
  return m_imexParallelModes;
}

QString EditorViewModel::effectiveImexParallelMode() const
{
  return m_imexParallelMode;
}

QString EditorViewModel::imexVizTheme() const
{
  if (!configViewModel_)
    return QStringLiteral("standard");
  return configViewModel_->mergedConfigValues()
      .value(QStringLiteral("imex_viz_theme"), QStringLiteral("standard"))
      .toString();
}

bool EditorViewModel::setPlateImexMode(int plateIndex, const QString &mode)
{
  if (!projectService_)
    return false;
  // Only a configured roster entry (or the reserved primary) is accepted;
  // an unknown mode string would silently slice as primary upstream.
  if (mode != QStringLiteral("primary") && !m_imexParallelModes.contains(mode))
    return false;
  const bool ok = projectService_->setPlateImexMode(plateIndex, mode);
  if (ok)
  {
    refreshImexParallelZones();
    emit stateChanged();
  }
  return ok;
}

QString EditorViewModel::plateImexMode(int plateIndex) const
{
  return projectService_ ? projectService_->plateImexMode(plateIndex)
                         : QStringLiteral("primary");
}

QString EditorViewModel::plateImexHeadFilamentMap(int plateIndex) const
{
  return projectService_ ? projectService_->plateImexHeadFilamentMap(plateIndex)
                         : QString();
}

bool EditorViewModel::setPlateImexHeadFilamentMap(int plateIndex, const QString &map)
{
  if (!projectService_)
    return false;
  const bool ok = projectService_->setPlateImexHeadFilamentMap(plateIndex, map);
  if (ok)
    emit stateChanged();
  return ok;
}

void EditorViewModel::refreshImexParallelZones()
{
  QVariantList zones;
  bool available = false;
  QStringList modes;
  QString effectiveMode = QStringLiteral("primary");
  QStringList badges;
  const int plateIndex = currentPlateIndex();

  if (configViewModel_)
  {
    try
    {
      const Slic3r::DynamicPrintConfig *plateCfg =
          projectService_ ? projectService_->plateDynamicConfig(plateIndex) : nullptr;
      const Slic3r::DynamicPrintConfig resolved =
          OWzx::SliceConfigBuilder::makeResolvedPlateConfig(
              configViewModel_->mergedConfigValues(), plateCfg);

      const auto *isImex = resolved.option<Slic3r::ConfigOptionBool>("is_imex");
      const bool imex = isImex && isImex->value;
      QStringList roster;
      if (const auto *names = resolved.option<Slic3r::ConfigOptionStrings>("imex_mode_names"))
      {
        for (const std::string &name : names->values)
        {
          const QString mode = QString::fromStdString(name).trimmed();
          if (!mode.isEmpty())
            roster.append(mode);
        }
      }
      const auto *parallelHeads = resolved.option<Slic3r::ConfigOptionBool>(
          "support_parallel_printheads");
      // Upstream gates the parallel surface on is_imex (Tab.cpp:6889-6898);
      // the selector additionally lists the configured mode roster. A
      // parallel-printheads printer without modes keeps the selector on
      // primary-only (the roster is what one-click switching switches).
      if (imex)
      {
        available = !roster.isEmpty() || (parallelHeads && parallelHeads->value);
        modes.append(QStringLiteral("primary"));
        modes.append(roster);
      }

      // LeftSidebar per-slot nozzle badges — the same resolved snapshot drives
      // them, so one refresh publishes the whole multi-nozzle surface.
      badges = plateFilamentNozzleBadges(plateIndex);

      // Effective plate mode (PartPlate::get_effective_imex_mode,
      // PartPlate.cpp:469-483): the plate's own mode wins unless primary,
      // else the process preset's imex_parallel_mode, else primary.
      QString plateMode = QStringLiteral("primary");
      if (projectService_)
        plateMode = projectService_->plateImexMode(plateIndex);
      if (plateMode != QStringLiteral("primary") && !plateMode.isEmpty())
      {
        effectiveMode = plateMode;
      }
      else if (const QVariant presetMode =
                   configViewModel_->mergedConfigValues().value(QStringLiteral("imex_parallel_mode"));
               !presetMode.toString().isEmpty())
      {
        effectiveMode = presetMode.toString();
      }

      // Zone layout: the engine computation upstream PartPlate::update_imex_zones
      // (PartPlate.cpp:685-706) runs for every plate; zones are bed-local rects
      // the renderer offsets per plate like the exclude fills. Empty layout for
      // primary / non-IMEX / a mode the printer does not define — zero visual
      // impact for single-carriage beds (ImexZoneLayout contract).
      if (imex)
      {
        Slic3r::BoundingBoxf bedExtents;
        if (const QList<float> coords = owzx::flatPointCoords(
                configViewModel_->mergedConfigValues().value(QStringLiteral("printable_area")));
            coords.size() >= 8 && (coords.size() % 2) == 0)
        {
          for (int i = 0; i + 1 < coords.size(); i += 2)
            bedExtents.merge(Slic3r::Vec2d(double(coords[i]), double(coords[i + 1])));
        }
        const std::string processMode =
            configViewModel_->mergedConfigValues()
                .value(QStringLiteral("imex_parallel_mode"))
                .toString()
                .toStdString();
        const Slic3r::ImexZoneLayout layout = Slic3r::compute_imex_zone_layout(
            resolved, plateMode.toStdString(), processMode, bedExtents);
        auto appendRect = [&zones](const Slic3r::BoundingBoxf &box, const char *kind) {
          QVariantMap entry;
          entry.insert(QStringLiteral("x0"), box.min.x());
          entry.insert(QStringLiteral("y0"), box.min.y());
          entry.insert(QStringLiteral("x1"), box.max.x());
          entry.insert(QStringLiteral("y1"), box.max.y());
          entry.insert(QStringLiteral("kind"), QString::fromLatin1(kind));
          zones.append(entry);
        };
        for (const Slic3r::BoundingBoxf &box : layout.copy_zones)
          appendRect(box, "copy");
        for (const Slic3r::BoundingBoxf &box : layout.mirror_zones)
          appendRect(box, "mirror");
        for (const Slic3r::BoundingBoxf3 &box : layout.collision_zones)
          appendRect(Slic3r::BoundingBoxf(Slic3r::Vec2d(box.min.x(), box.min.y()),
                                          Slic3r::Vec2d(box.max.x(), box.max.y())),
                     "collision");
        for (const Slic3r::BoundingBoxf &box : layout.margin_bands)
          appendRect(box, "margin");
      }
    }
    catch (...)
    {
      // Unresolvable config: keep the previous surfaces untouched below.
    }
  }

  if (m_imexParallelAvailable != available || m_imexParallelModes != modes
      || m_imexParallelMode != effectiveMode || m_imexParallelZones != zones
      || m_filamentNozzleBadges != badges)
  {
    m_imexParallelAvailable = available;
    m_imexParallelModes = modes;
    m_imexParallelMode = effectiveMode;
    m_imexParallelZones = zones;
    m_filamentNozzleBadges = badges;
    emit imexZonesChanged();
  }
}



QVariantList EditorViewModel::multiNozzleExtruderCapabilities() const
{
  QVariantList out;
  if (!configViewModel_)
    return out;
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  out.reserve(int(profile.extruders.size()));
  for (const OWzx::NozzleCapability &cap : profile.extruders)
  {
    QVariantMap entry;
    entry.insert(QStringLiteral("extruderId"), cap.extruderId);
    entry.insert(QStringLiteral("diameter"), cap.diameter);
    entry.insert(QStringLiteral("volumeType"), cap.volumeType);
    // Pre-rendered volume-type chip label (PrintConfig.hpp:620-630: Standard=0,
    // HighFlow=1, Hybrid=2, ExtraHighFlow=6). QML renders it verbatim.
    entry.insert(QStringLiteral("volumeTypeLabel"), nozzleVolumeTypeLabel(cap.volumeType));
    entry.insert(QStringLiteral("maxNozzleCount"), cap.maxNozzleCount);
    entry.insert(QStringLiteral("printableHeight"), cap.printableHeight);
    entry.insert(QStringLiteral("hasPrintableArea"), cap.hasPrintableArea);
    out.append(entry);
  }
  return out;
}

QString EditorViewModel::nozzleVolumeTypeLabel(int volumeType) const
{
  switch (Slic3r::NozzleVolumeType(volumeType))
  {
  case Slic3r::NozzleVolumeType::nvtHighFlow:
    return QStringLiteral("HF");
  case Slic3r::NozzleVolumeType::nvtExtraHighFlow:
    return QStringLiteral("EHF");
  case Slic3r::NozzleVolumeType::nvtHybrid:
    return tr("混合");
  case Slic3r::NozzleVolumeType::nvtStandard:
  default:
    return QStringLiteral("SF");
  }
}

QVariantMap EditorViewModel::plateNozzleSelectorModel() const
{
  // Mapping-table nozzle/volume selector descriptor: which selector the
  // printer's nozzle fleet needs and its options. All capability logic stays
  // here so QML is pure presentation (the volume map stores NozzleVolumeType
  // values with Hybrid resolved to Standard per filament — upstream
  // PartPlate::on_filament_added, PartPlate.cpp:5950-5956).
  //   mode "volume": a Hybrid extruder (holds SF+HF sub-nozzles) or a fleet
  //     with differing concrete volume types — options are the concrete types
  //     present (Hybrid itself is never selectable per filament).
  //   mode "group": a nozzle-cluster fleet (maxNozzleCount > 1) with a single
  //     concrete volume type — options are the 0-based nozzle-group indices.
  //   mode "none": a single-Standard fleet — the selector stays hidden.
  QVariantMap descriptor;
  descriptor.insert(QStringLiteral("mode"), QStringLiteral("none"));
  QVariantList options;
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  if (profile.extruders.empty())
  {
    descriptor.insert(QStringLiteral("options"), options);
    return descriptor;
  }
  bool hasHybrid = false;
  bool hasCluster = false;
  std::set<int> concreteTypes;
  for (const OWzx::NozzleCapability &cap : profile.extruders)
  {
    hasCluster = hasCluster || cap.maxNozzleCount > 1;
    if (cap.volumeType == int(Slic3r::NozzleVolumeType::nvtHybrid))
      hasHybrid = true;
    else
      concreteTypes.insert(cap.volumeType);
  }
  if (hasHybrid || concreteTypes.size() > 1)
  {
    descriptor.insert(QStringLiteral("mode"), QStringLiteral("volume"));
    for (int type : concreteTypes)
    {
      QVariantMap option;
      option.insert(QStringLiteral("value"), type);
      option.insert(QStringLiteral("label"),
                    volumeSelectorOptionLabel(type));
      options.append(option);
    }
  }
  else if (hasCluster)
  {
    descriptor.insert(QStringLiteral("mode"), QStringLiteral("group"));
    int maxNozzles = 1;
    for (const OWzx::NozzleCapability &cap : profile.extruders)
      maxNozzles = std::max(maxNozzles, cap.maxNozzleCount);
    for (int group = 0; group < maxNozzles; ++group)
    {
      QVariantMap option;
      option.insert(QStringLiteral("value"), group);
      option.insert(QStringLiteral("label"), tr("喷头组 %1").arg(group));
      options.append(option);
    }
  }
  descriptor.insert(QStringLiteral("options"), options);
  return descriptor;
}

QString EditorViewModel::volumeSelectorOptionLabel(int volumeType) const
{
  switch (Slic3r::NozzleVolumeType(volumeType))
  {
  case Slic3r::NozzleVolumeType::nvtHighFlow:
    return tr("高流量 HF");
  case Slic3r::NozzleVolumeType::nvtExtraHighFlow:
    return tr("超高流量 EHF");
  case Slic3r::NozzleVolumeType::nvtStandard:
  default:
    return tr("标准 SF");
  }
}

