#pragma once

#include <atomic>

#include "core/services/ProjectService.h"
#include "core/services/StepMeshPrompt.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMatrix4x4>
#include <QString>
#include <QTemporaryDir>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QVector3D>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/services/project/ArrangeJob.h"  // arrange capture helper types
#include <libslic3r/Format/3mf.hpp>
#include <libslic3r/Format/bbs_3mf.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Point.hpp>
#include <libslic3r/Preset.hpp>
#include <libslic3r/PrintConfig.hpp>

namespace OWzx {
class PartPlate;
class PartPlateList;
} // namespace OWzx

namespace OWzx::ProjectInternal {

std::vector<std::shared_ptr<const OWzx::MeshChunk>> prepareImportedChunks(
    const Slic3r::Model &model, const std::atomic_bool &cancelled);

bool volumeInsideExtruderExact(const Slic3r::BuildVolume &buildVolume, const Slic3r::ModelVolume *vol, const Slic3r::Transform3d &trafo, int extruder0Based);
struct OwzxPlateFilamentState
{
  int mode = int(OWzx::FilamentMapMode::fmmAutoForFlush);
  QList<int> maps;
  // Multi-nozzle batch A: per-filament nozzle/volume maps round-tripped
  // through the Qt6 sidecar (Metadata/owzx_plate_state.json). CP-DIALECT:
  // the upstream bbs_3mf model.config writer persists only
  // "filament_volume_maps" (engine channel, Hybrid-clamped on load); there
  // is NO upstream attr for filament_nozzle_map (the engine recomputes it at
  // slice time), so the Qt6 sidecar carries BOTH maps for a lossless reload
  // (a plate in fmmNozzleManual mode must not lose its user-authored nozzle
  // assignment across save->reload). Absent arrays = "not stored" and fall
  // back to the engine channel.
  QList<int> nozzleMap;
  QList<int> volumeMap;
  std::optional<bool> printable;
  std::shared_ptr<const Slic3r::DynamicPrintConfig> processOverrides;
};
using OwzxPlateFilamentStates = QHash<int, OwzxPlateFilamentState>;

struct MeshBatchIdentity
{
  int objectIndex = -1;
  int volumeIndex = -1;
  int instanceIndex = -1;
  int volumeType = 0;
  int extruderId = 1;
  bool printable = true;
};

struct ProjectSavePayload
{
  ProjectSavePayload() = default;
  ProjectSavePayload(const ProjectSavePayload &) = delete;
  ProjectSavePayload &operator=(const ProjectSavePayload &) = delete;
  ~ProjectSavePayload() { cleanup(); }

  Slic3r::StoreParams params;
  std::vector<Slic3r::ThumbnailData> plateThumbs;
  std::vector<Slic3r::ThumbnailData> noLightThumbs;
  std::vector<Slic3r::ThumbnailData> topThumbs;
  std::vector<Slic3r::ThumbnailData> pickThumbs;
  Slic3r::PlateDataPtrs plateData;
  Slic3r::DynamicPrintConfig overlayConfig;
  std::vector<Slic3r::Preset *> projectPresets;
  Slic3r::Model *modelCopy = nullptr;
  QByteArray sidecarBytes;
  QByteArray parametricCadBytes;

  void cleanup()
  {
    if (modelCopy) {
      delete modelCopy;
      modelCopy = nullptr;
    }
    for (Slic3r::Preset *preset : projectPresets)
      delete preset;
    projectPresets.clear();
    if (!plateData.empty()) {
      Slic3r::release_PlateData_list(plateData);
      plateData.clear();
    }
  }
};

using ScopedConfig = Slic3r::ModelConfig;

QString importStageToText(int stage);
int archiveReadProgress(int stage, int percent);
QString volumeTypeToLabel(const Slic3r::ModelVolume *volume);
std::unique_ptr<Slic3r::DynamicPrintConfig> defaultConfigForKey(const std::string &key);
int upstreamPrintSequenceForUiIndex(int uiIndex);
int uiPrintSequenceIndexForUpstream(int upstreamValue);
void syncPlatePrintSequenceConfig(Slic3r::DynamicPrintConfig &config, int uiIndex);
void writePlateLayerSequences(Slic3r::DynamicPrintConfig &config, const OWzx::PartPlate &plate);
void restorePlateLayerSequences(OWzx::PartPlate &plate, const QList<int> &first,
                                const QList<int> &other, int count);
const ScopedConfig *scopedConfigForRead(const Slic3r::Model *model, int objectIndex, int volumeIndex);
ScopedConfig *scopedConfigForWrite(Slic3r::Model *model, int objectIndex, int volumeIndex);
QString resolvedBedTempKey(const ScopedConfig *config);
QVariant readConfigValue(const ScopedConfig *config, const QString &key, const QVariant &fallbackValue);
/// Shared scoped-config value conversion (object + plate scopes share one
/// truth): reads any ConfigOption to QVariant preserving per-element
/// percent flags and nil markers (percent elements read as "N%" strings,
/// mirroring the global preset representation; nil reads as NaN), and
/// writes the same forms back. Unknown/unsupported types yield the
/// fallback (read) or false (write) instead of throwing.
QVariant configOptionToVariant(const QString &key, const Slic3r::ConfigOption *option,
                               const QVariant &fallback);
bool writeVariantToConfigOption(const QString &key, Slic3r::ConfigOption *target, const QVariant &value);
bool writeConfigValue(ScopedConfig *config, const QString &key, const QVariant &value);

bool hasRenderableTriangle(const Slic3r::ModelVolume *volume);
bool isStepModelPath(const QString &path);
Slic3r::Model readStepModel(const QString &path, Slic3r::LoadStrategy strategy,
                            const std::shared_ptr<StepMeshPrompt> &prompt,
                            bool *userCancelled,
                            const Slic3r::ImportStepProgressFn &progressFn = nullptr);
QList<MeshBatchIdentity> collectMeshBatchIdentities(const Slic3r::Model *model);
Slic3r::Transform3d axesRotSlic3rToGl();
QMatrix4x4 glWorldInstanceMatrix(const Slic3r::Transform3d &instanceMat,
                                 const QVector3D &plateShift);

// 3MF sidecar and archive helpers (defined in Project3mfSidecars.cpp / ProjectIOService.cpp)
QString read3mfGeneratorVersion(const QString &archivePath);
Slic3r::ThumbnailData qimageToThumbnailData(const QImage &img);
QImage extractPlateThumbnailFrom3mf(const QString &archivePath, int plateIndex);
bool extractBedGeometryFrom3mf(const QString &archivePath,
                               int &widthMm, int &depthMm);
QVariantMap readProjectPresetSelection(const QString &archivePath);
QHash<QString, QVariant> projectConfigForRestore(const Slic3r::DynamicPrintConfig &config,
                                               const QString &archivePath);
void applyOwzxPlateSettings(OWzx::PartPlate &plate, const OwzxPlateFilamentState &state);
OwzxPlateFilamentStates readOwzxPlateFilamentStates(const QString &archivePath);
QByteArray readOwzxParametricCadBytes(const QString &archivePath);
QVariantList readProjectEmbeddedPresets(const QString &archivePath);
Slic3r::PlateDataPtrs buildPlateDataList(const OWzx::PartPlateList *plateList);
QByteArray buildOwzxPlateFilamentStateBytes(const OWzx::PartPlateList *plateList);
bool buildProjectSavePayload(const Slic3r::Model *liveModel,
                             const OWzx::PartPlateList *plateList,
                             const QVariantMap &configOverlay,
                             const QVariantList &embeddedPresets,
                             const QString &filePath,
                             ProjectSavePayload &out);
bool runStoreBbs3mf(ProjectSavePayload &payload, QString &errText,
                     const std::atomic_bool *cancel = nullptr);


// ── Arrange worker capture helpers (PlateLayoutService.cpp, shared with the
//    FillBed lane in PlateFillBedService.cpp) ────────────────────────────────
QVector<OWzx::ArrangeSourceObject> captureArrangeSources(const Slic3r::Model &model);
QVector<OWzx::ArrangeInstancePlateInfo> captureArrangeInstancePlateInfo(
    const Slic3r::Model &model, const OWzx::PartPlateList *plateList);
/// Upstream PartPlateList::preprocess_exclude_areas: per-plate virtual
/// exclude-area polygons appended to the fixed set.
void appendArrangeExcludeAreas(const OWzx::PartPlateList *plateList,
                               Slic3r::arrangement::ArrangePolygons &unselected);
/// Wipe-tower bed footprint polygons appended to the fixed set.
void appendArrangeWipeTowers(const OWzx::PartPlateList *plateList,
                             const Slic3r::Model *model,
                             const QVariantMap &towerContext,
                             Slic3r::arrangement::ArrangePolygons &unselected);

/// Resolve the world-space placement center for a plate index, respecting
/// non-zero-origin / Delta bed printable areas.
Slic3r::Vec2d platePlacementCenter(const OWzx::PartPlateList *plates,
                                   int index, double width, double depth);

} // namespace OWzx::ProjectInternal
