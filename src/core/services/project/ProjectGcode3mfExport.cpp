// ProjectGcode3mfExport — ProjectService sliced-file (.gcode.3mf) export.
//
// Split out of Project3mfPersistence.cpp (PHASE-E-SIZE, multi-nozzle batch A):
// the sliced-file export domain (payload assembly + sync/async writer runs +
// cancel) is a separate concern from project save/load. Source truth:
// upstream Plater::export_gcode_3mf + PartPlateList::store_to_3mf_structure
// (Plater.cpp:11499-11573, PartPlate.cpp:8466-8510) feeding the engine
// store_bbs_3mf writer.

// libslic3r headers BEFORE Qt (the emit-macro ordering contract, see
// Project3mfPersistence.cpp:1-9).
#include <libslic3r/PrintConfig.hpp>

#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/SliceArtifactExtractor.h"  // PlateSliceExportInfo fill
#include "core/services/GCodePostProcessor.h"

#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>
#include <QtConcurrent/QtConcurrentRun>

#include <memory>
#include <stdexcept>
#include <utility>

using namespace OWzx::ProjectInternal;

// Builds the export payload on the GUI thread: shared writer snapshot plus
// the upstream sliced-file strategy (Silence|SplitModel|WithGcode|
// SkipModel, Plater::export_gcode_3mf) and per-plate gcode assignments.
// plateIndex -2 (PLATE_ALL_IDX, PartPlate.hpp:57) exports every ready plate
// present in gcodeByPlate; a single index exports exactly that plate.
// Mirrors upstream readiness: a plate contributes gcode only when its
// sliced file exists (the engine then also emits plate_N.gcode.md5).
// Batch 4A (slice_info): sliceInfoByPlate carries the per-plate slice
// metadata captured in the slice worker (SliceService::plateSliceInfos);
// it populates PlateData exactly like upstream PartPlateList::
// store_to_3mf_structure (PartPlate.cpp:8466-8510) + Plater::export_3mf's
// type/color fill (Plater.cpp:20640-20655) before store_bbs_3mf runs.
bool ProjectService::prepareGcode3mfPayload(int plateIndex,
                            const QMap<int, QString> &gcodeByPlate, const QString &destPath,
                            const std::shared_ptr<std::atomic_bool> &cancel,
                            std::shared_ptr<OWzx::ProjectInternal::ProjectSavePayload> &out, QString &error,
                            const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  if (!model_)
  {
    error = tr("No model to export");
    return false;
  }
  if (destPath.isEmpty())
  {
    error = tr("Export path is empty");
    return false;
  }
  // Never publish a sliced archive over one of its cached inputs.
  const QFileInfo destination(destPath);
  for (const QString &source : gcodeByPlate) {
    const QFileInfo input(source);
    if (input.exists() && input == destination) {
      error = QObject::tr("Choose a different G-code export path");
      return false;
    }
  }
  const auto plateReadyWithGcode = [&](int idx) {
    const OWzx::PartPlate *plate = m_plateList ? m_plateList->plate(idx) : nullptr;
    if (!plate || !plate->isSliceResultReadyForExport())
      return false;
    const QString src = gcodeByPlate.value(idx);
    QFileInfo fi(src);
    return !src.isEmpty() && fi.exists() && fi.size() > 0;
  };
  QSet<int> exportedPlates;
  if (plateIndex >= 0)
  {
    if (!plateReadyWithGcode(plateIndex))
    {
      error = tr("Plate %1 has no export-ready sliced result").arg(plateIndex + 1);
      return false;
    }
    exportedPlates.insert(plateIndex);
  }
  else
  {
    const int count = m_plateList ? m_plateList->plateCount() : 0;
    for (int i = 0; i < count; ++i)
      if (plateReadyWithGcode(i))
        exportedPlates.insert(i);
    if (exportedPlates.isEmpty())
    {
      error = tr("No export-ready sliced plate");
      return false;
    }
  }

  out = std::make_shared<ProjectSavePayload>();
  if (!capture3mfPayload(destPath, *out, false))
  {
    error = tr("Unable to prepare the sliced-file archive");
    return false;
  }
  // The slice-info writer dereferences these keys unconditionally
  // (bbs_3mf.cpp _add_slice_info_config_file_to_archive); a bare overlay
  // (no ConfigViewModel merged preset) would null-deref. Fill defaults, and
  // TYPE-REPAIR keys that exist with a non-def type: the overlay conversion
  // (buildProjectSavePayload) stores scalars as ConfigOptionString and lists
  // as ConfigOptionStrings, but the writer reads typed options
  // (dynamic_cast<const ConfigOptionFloats*> for nozzle_diameter,
  // option<ConfigOptionEnumsGeneric> for extruder_type / nozzle_volume_type),
  // which THROWS ConfigOptionTypeNotFoundException on a wrong type and emits
  // empty per-nozzle diameters on a null cast. Rebuild each key through a
  // def-typed option deserialized from the current value; a value the def
  // rejects (e.g. numeric enum tokens) falls back to a numeric int-vector
  // parse into the def-typed enum option, so the writer always finds the
  // exact engine types upstream store_bbs_3mf passes (the full print config).
  {
    for (const char *key : {"extruder_type", "nozzle_volume_type", "filament_map",
                            "filament_volume_map", "filament_nozzle_map",
                            "extruder_max_nozzle_count", "gcode_flavor",
                            "timelapse_type", "nozzle_diameter"})
    {
      const Slic3r::ConfigOptionDef *def = Slic3r::print_config_def.get(key);
      if (!def)
        continue;
      std::unique_ptr<Slic3r::ConfigOption> typed(def->create_default_option());
      Slic3r::ConfigOption *existing = out->overlayConfig.option(key);
      // A ConfigOptionStrings source serializes ';'-separated
      // (escape_strings_cstyle) while numeric deserialization splits on ','
      // — rejoin the raw values with ',' so a QStringList overlay entry
      // ("0.4", "0.6") restores as a 2-wide typed vector instead of a
      // single-value front() fallback in the slice_info writer.
      std::string raw;
      if (const auto *strings = dynamic_cast<const Slic3r::ConfigOptionStrings *>(existing))
      {
        for (size_t i = 0; i < strings->values.size(); ++i)
        {
          if (i > 0)
            raw.push_back(',');
          raw += strings->values[i];
        }
      }
      else
      {
        raw = existing ? existing->serialize() : def->default_value->serialize();
      }
      bool ok = false;
      try
      {
        ok = typed->deserialize(raw, false);
      }
      catch (...)
      {
        ok = false;
      }
      if (!ok)
      {
        // Numeric fallback (enum options deserialize NAMES only, while the
        // QML-config overlay carries raw enum ints). Parse the same value as
        // a comma-separated int vector into the def-typed enum option.
        std::unique_ptr<Slic3r::ConfigOption> numeric(def->create_default_option());
        if (auto *ints = dynamic_cast<Slic3r::ConfigOptionInts *>(numeric.get()))
        {
          const QStringList tokens =
              QString::fromStdString(raw).split(QLatin1Char(','), Qt::SkipEmptyParts);
          ok = !tokens.isEmpty();
          for (const QString &token : tokens)
          {
            bool parsed = false;
            const int v = token.trimmed().toInt(&parsed);
            if (!parsed)
            {
              ok = false;
              break;
            }
            ints->values.push_back(v);
          }
        }
        if (!ok)
          continue;  // unusable value: keep whatever was there
        typed = std::move(numeric);
      }
      // An empty parse ("", a lost QVariantList->ConfigOptionString
      // conversion) deserializes "successfully" into a zero-width vector the
      // writer then indexes empty. Vector options must never shrink past the
      // def default width, so an empty result falls back to the typed default.
      if (auto *vector = dynamic_cast<Slic3r::ConfigOptionVectorBase *>(typed.get());
          vector && vector->size() == 0)
      {
        typed.reset(def->create_default_option());
      }
      out->overlayConfig.set_key_value(key, typed.release());
    }
  }
  out->params.strategy = static_cast<Slic3r::SaveStrategy>(
      static_cast<unsigned int>(Slic3r::SaveStrategy::Silence)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SplitModel)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::WithGcode)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SkipModel));
  out->params.export_plate_idx = plateIndex;
  // printer_model_id: upstream Plater::export_3mf takes the preset bundle's
  // printer type (Plater.cpp:20644); CP-DIALECT: our printer_model config
  // value already carries the CP model id, and it wins over the slice-time
  // capture when the overlay was edited after slicing.
  QString overlayPrinterModel;
  if (const Slic3r::ConfigOption *opt = out->overlayConfig.option("printer_model"))
    overlayPrinterModel = QString::fromStdString(opt->serialize());
  for (Slic3r::PlateData *pd : out->plateData)
  {
    if (!pd || !exportedPlates.contains(pd->plate_index))
      continue;
    pd->gcode_file = gcodeByPlate.value(pd->plate_index).toStdString();
    pd->is_sliced_valid = true;
    // ── slice_info.config metadata (upstream store_to_3mf_structure) ──
    const auto infoIt = sliceInfoByPlate.constFind(pd->plate_index);
    if (infoIt != sliceInfoByPlate.constEnd() && infoIt->valid)
    {
      const OWzx::PlateSliceExportInfo &info = infoIt.value();
      // prediction / weight / first_layer_time (upstream writes the plain
      // numbers; the writer formats weight "%.2f" at the XML level through
      // get_gcode_weight_str which returns the stored string, so the "%.2f"
      // format here mirrors upstream PartPlate.cpp:8488).
      pd->gcode_prediction = std::to_string(int(info.predictionSeconds));
      pd->gcode_weight = QString::number(info.weightGrams, 'f', 2).toStdString();
      pd->first_layer_time = std::to_string(int(info.firstLayerTimeSeconds));
      pd->is_support_used = info.supportUsed;
      pd->is_label_object_enabled = info.labelObjectEnabled;
      pd->toolpath_outside = info.toolpathOutside;
      pd->printer_model_id = (overlayPrinterModel.isEmpty()
                                  ? info.printerModelId
                                  : overlayPrinterModel)
                                 .toStdString();
      // <filament/> rows: every actually-used extruder slot (upstream
      // parse_filament_info + Plater::export_3mf type/color fill).
      pd->slice_filaments_info.clear();
      pd->slice_filaments_info.reserve(size_t(info.filaments.size()));
      for (const OWzx::SliceFilamentUsage &usage : info.filaments)
      {
        Slic3r::FilamentInfo fi;
        fi.id = usage.id;
        fi.type = usage.type.toStdString();
        fi.color = usage.color.toStdString();
        fi.filament_id = usage.filamentId.toStdString();
        fi.used_m = float(usage.usedM);
        fi.used_g = float(usage.usedG);
        fi.used_for_object = usage.usedForObject;
        fi.used_for_support = usage.usedForSupport;
        // Multi-nozzle batch A: per-filament nozzle attributes (upstream
        // parse_filament_info bbs_3mf.cpp:746-776 fills these from the
        // grouping result before store_bbs_3mf; the writer emits them as the
        // <filament group_id=/nozzle_diameter=/volume_type=> attrs).
        fi.group_id.reserve(size_t(usage.groupIds.size()));
        for (int group : usage.groupIds)
          fi.group_id.push_back(group);
        fi.nozzle_diameter = usage.nozzleDiameter;
        fi.nozzle_volume_type = usage.nozzleVolumeType.toStdString();
        pd->slice_filaments_info.push_back(std::move(fi));
      }
      // Multi-nozzle batch A: the layer-aware grouping result (upstream
      // parse_filament_info bbs_3mf.cpp:780-784) so the writer emits the
      // <nozzle/> tags + enable_filament_dynamic_map from the grouping
      // result instead of the single-nozzle compatibility fallback.
      if (info.nozzleGroupResult)
        pd->nozzle_group_result = info.nozzleGroupResult;
      // Authoritative post-slice filament maps (upstream store_to_3mf_structure
      // PartPlate.cpp:8527); the slice_info writer reads this member FIRST for
      // the per-filament group-id derivation.
      pd->filament_maps.assign(info.filamentMaps.cbegin(), info.filamentMaps.cend());
      // warnings (upstream parse_filament_info copies result->warnings).
      pd->warnings.clear();
      for (const OWzx::SliceExportWarning &warning : info.warnings)
      {
        Slic3r::GCodeProcessorResult::SliceWarning sw;
        sw.msg = warning.msg.toStdString();
        sw.level = warning.level;
        sw.error_code = warning.errorCode.toStdString();
        pd->warnings.push_back(std::move(sw));
      }
      // layer_filaments -> <layer_filament_lists/> (writer sorts nothing,
      // we captured a stable order in the extractor).
      pd->layer_filaments.clear();
      for (const auto &entry : info.layerFilaments)
      {
        std::vector<unsigned int> sequence;
        sequence.reserve(size_t(entry.first.size()));
        for (int id : entry.first)
          sequence.push_back(unsigned(id));
        std::vector<std::pair<int, int>> ranges;
        ranges.reserve(size_t(entry.second.size()));
        for (const auto &range : entry.second)
          ranges.emplace_back(range.first, range.second);
        pd->layer_filaments.emplace(std::move(sequence), std::move(ranges));
      }
    }
  }
  if (cancel)
  {
    out->params.proFn = [cancel](int /*stage*/, int /*current*/, int /*total*/, bool &cbCancel) {
      if (cancel->load())
        cbCancel = true;
    };
  }
  return true;
}

// The writer computes the checksum and reads each plate from gcode_file.
// Keep scripted copies in the payload's private directory until packing ends.
static bool storeGcode3mf(ProjectSavePayload &payload,
                          const QMap<int, OWzx::PlateSliceExportInfo> &infos,
                          QString &error, const std::atomic_bool *cancel = nullptr)
{
  for (auto *plate : payload.plateData) {
    if (cancel && cancel->load())
      return false;
    if (!plate || !plate->is_sliced_valid || plate->gcode_file.empty())
      continue;
    const auto info = infos.constFind(plate->plate_index);
    if (info == infos.cend() || !info->valid || info->postProcessScripts.isEmpty())
      continue;
    if (!payload.embedDir.isValid()) {
      error = payload.embedDir.errorString();
      return false;
    }
    QFile source(QString::fromStdString(plate->gcode_file));
    const QString copy = payload.embedDir.filePath(
        QStringLiteral("plate_%1.gcode").arg(plate->plate_index + 1));
    if (!source.copy(copy)) {
      error = source.errorString();
      return false;
    }
    if (cancel && cancel->load())
      return false;
    const auto outcome = OWzx::GCodePostProcessor::runScripts(
        info->postProcessScripts, copy, info->postProcessEnv,
        QStringLiteral("File"), QFileInfo(source).fileName());
    if (!outcome.ok) {
      error = outcome.error;
      return false;
    }
    const QFileInfo processed(copy);
    if (!processed.isFile() || processed.isSymLink() || processed.size() <= 0) {
      error = QObject::tr("G-code export verification failed");
      return false;
    }
    plate->gcode_file = copy.toStdString();
  }
  if (cancel && cancel->load())
    return false;
  return runStoreBbs3mf(payload, error, cancel);
}

bool ProjectService::exportGcode3mf(int plateIndex, const QString &destPath,
                                    const QString &gcodeSourcePath,
                                    const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  QMap<int, QString> byPlate;
  byPlate.insert(plateIndex, gcodeSourcePath);
  auto payload = std::make_shared<ProjectSavePayload>();
  QString error;
  if (!prepareGcode3mfPayload(plateIndex, byPlate, destPath,
                              nullptr, payload, error, sliceInfoByPlate))
  {
    lastError_ = error;
    return false;
  }
  QString errText;
  bool ok = false;
  try
  {
    ok = storeGcode3mf(*payload, sliceInfoByPlate, errText);
  }
  catch (const std::exception &ex)
  {
    errText = tr("3MF 保存异常: %1").arg(QString::fromLatin1(ex.what()));
  }
  catch (...)
  {
    errText = tr("3MF 保存异常");
  }
  if (!ok)
  {
    lastError_ = errText.isEmpty() ? tr("Unable to assemble the sliced-file archive") : errText;
    return false;
  }
  lastError_.clear();
  return true;
}

bool ProjectService::exportGcode3mfAsync(int plateIndex, const QString &destPath,
                                         const QMap<int, QString> &gcodeByPlate,
                                         const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  return exportGcode3mfAsync(plateIndex, destPath, gcodeByPlate, sliceInfoByPlate, {});
}

bool ProjectService::exportGcode3mfAsync(int plateIndex, const QString &destPath,
                                         const QMap<int, QString> &gcodeByPlate,
                                         const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate,
                                         std::vector<std::shared_ptr<const OWzx::SliceOutput>> outputs)
{
  if (m_exportingGcode3mf || m_exportingProject3mf)
  {
    lastError_ = tr("3MF export already in progress");
    return false;
  }
  auto payload = std::make_shared<ProjectSavePayload>();
  auto cancel = std::make_shared<std::atomic_bool>(false);
  QString error;
  if (!prepareGcode3mfPayload(plateIndex, gcodeByPlate, destPath,
                              cancel, payload, error, sliceInfoByPlate))
  {
    lastError_ = error;
    return false;
  }
  m_gcode3mfCancel = cancel;
  m_exportingGcode3mf = true;
  emit gcode3mfExportingChanged();

  const QPointer<ProjectService> receiver(this);
  (void)QtConcurrent::run([receiver, payload, destPath, cancel, sliceInfoByPlate,
                           outputs = std::move(outputs)]() mutable {
    QString errText;
    bool ok = false;
    try
    {
      ok = storeGcode3mf(*payload, sliceInfoByPlate, errText, cancel.get());
    }
    catch (const std::exception &ex)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常: %1").arg(QString::fromLatin1(ex.what()));
    }
    catch (...)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常");
    }
    // The packer and any post-processing copies are finished with the inputs.
    outputs.clear();
    if (!ok && cancel->load())
    {
      errText = ProjectService::tr("Sliced-file export cancelled");
    }
    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, ok, destPath, errText]() {
      if (!receiver)
        return;
      receiver->m_exportingGcode3mf = false;
      receiver->m_gcode3mfCancel.reset();
      emit receiver->gcode3mfExportingChanged();
      if (!ok)
        receiver->lastError_ = errText;
      else
        receiver->lastError_.clear();
      emit receiver->gcode3mfExportFinished(ok, destPath, errText);
    }, Qt::QueuedConnection);
  });
  return true;
}

void ProjectService::cancelGcode3mfExport()
{
  if (m_gcode3mfCancel)
    m_gcode3mfCancel->store(true);
}
