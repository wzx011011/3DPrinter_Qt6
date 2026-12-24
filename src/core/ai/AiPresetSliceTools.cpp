// AiPresetSliceTools — AppToolRegistry preset/slicing-domain tool
// registrations: config discovery and writes, preset management, scoped
// per-object overrides, filament slots, slice jobs and G-code export, G-code
// preview (P3), device/print-host control (P4), calibration, user preferences
// and Creality Cloud account tools. Split out of AppToolRegistry.cpp; see
// AppToolRegistry.h for the design contract. Every register* method below
// covers one contiguous run of the historical buildTools() sequence so tools_
// order (the MCP tools/list order) is preserved exactly. Every tool wraps an
// existing ViewModel/Service API — nothing here re-implements business logic.

#include "AppToolRegistry.h"

#include "AiToolHelpers.h"

#include <QDebug>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QMetaObject>
#include <QMetaProperty>

#include "core/model/ConfigOptionModel.h"
#include "core/services/CadParametricService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/doctor/SliceDoctorController.h"
#include <libslic3r/PrintConfig.hpp>
#include "core/util/LocalPath.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"

namespace OWzx {
using namespace AiTools;  // schema/JSON helpers (AiToolHelpers.h)

void AppToolRegistry::registerSliceStatusTool() {
  tools_.push_back(AppTool{
      QStringLiteral("get_slice_status"),
      QStringLiteral("Slice job status: state, progress percent, status label "
                     "and per-plate results (estimated time / weight / layers). "
                     "Poll this after slice_plate or slice_all_plates."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject st;
        const bool exporting = slice_->exportBusy() || project_->isExportingGcode3mf();
        st.insert(QStringLiteral("state"), exporting ? QStringLiteral("exporting")
            : sliceStateName(slice_->sliceState()));
        st.insert(QStringLiteral("progressPercent"), slice_->progress());
        st.insert(QStringLiteral("busy"), slice_->slicing() || exporting);
        st.insert(QStringLiteral("statusLabel"), slice_->statusLabel());
        st.insert(QStringLiteral("resultPlateIndex"), slice_->resultPlateIndex());
        QJsonArray results;
        const int plateCount = project_->plateCount();
        for (int i = 0; i < plateCount; ++i) {
          if (!slice_->hasPlateResult(i))
            continue;
          QJsonObject r;
          r.insert(QStringLiteral("plateIndex"), i);
          r.insert(QStringLiteral("estimatedTime"), slice_->plateEstimatedTime(i));
          r.insert(QStringLiteral("weight"), slice_->plateWeight(i));
          r.insert(QStringLiteral("layers"), slice_->plateLayerCount(i));
          r.insert(QStringLiteral("outputPath"), slice_->plateOutputPath(i));
          results.append(r);
        }
        st.insert(QStringLiteral("plateResults"), results);
        QJsonArray stale;
        for (const QVariant &v : editor_->stalePlateIndices())
          stale.append(v.toInt());
        st.insert(QStringLiteral("stalePlateIndices"), stale);
        return AppToolResult::success(st);
      }});
}

void AppToolRegistry::registerConfigQueryTool() {
  tools_.push_back(AppTool{
      QStringLiteral("list_config_keys"),
      QStringLiteral("Discover writable configuration keys with labels, types, "
                     "current values, units, ranges and enum options across the "
                     "printer/filament/print tiers. ALWAYS call this before "
                     "set_config_value to learn exact key names and value "
                     "formats."),
      objSchema({
          {QStringLiteral("filter"),
           stringProp(QStringLiteral("Case-insensitive substring matched against key and label"))},
          {QStringLiteral("tier"),
           prop(QStringLiteral("string"),
                QStringLiteral("Restrict to one tier: printer | filament | print"))},
          {QStringLiteral("limit"),
           intProp(QStringLiteral("Max entries to return (default 200)"))},
      }),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString filter = args.value(QStringLiteral("filter")).toString();
        const QString tierArg = args.value(QStringLiteral("tier")).toString();
        const int limit = args.value(QStringLiteral("limit")).toInt(200);

        struct TierInfo {
          const char *name;
          QObject *object;
        };
        const TierInfo tiers[] = {
            {"printer", config_->machineOptions()},
            {"filament", config_->filamentOptions()},
            {"print", config_->printOptions()},
        };

        QJsonArray keys;
        bool truncated = false;
        int emitted = 0;
        for (const TierInfo &tier : tiers) {
          if (!tierArg.isEmpty() && QString::fromLatin1(tier.name) != tierArg)
            continue;
          auto *model = qobject_cast<ConfigOptionModel *>(tier.object);
          if (!model)
            continue;
          if (qEnvironmentVariableIsSet("OWZX_TOOL_TRACE"))
            qDebug() << "[TOOL-TRACE] tier" << tier.name << "rows" << model->rowCount()
                     << "model ptr" << (void*)model
                     << "has_wall_loops_row"
                     << [&]{ for (int i=0;i<model->rowCount();++i) if (model->optKey(i)==QLatin1String("wall_loops")) return true; return false; }();
          const int rows = model->rowCount();
          for (int row = 0; row < rows; ++row) {
            const QString key = model->optKey(row);
            const QString label = model->optLabel(row);
            if (qEnvironmentVariableIsSet("OWZX_TOOL_TRACE"))
              qDebug() << "[TOOL-TRACE] row" << row << "key" << key << "label" << label.left(20);
            if (!filter.isEmpty() &&
                !key.contains(filter, Qt::CaseInsensitive) &&
                !label.contains(filter, Qt::CaseInsensitive))
              continue;
            if (emitted >= limit) {
              truncated = true;
              break;
            }
            QJsonObject e;
            e.insert(QStringLiteral("tier"), QString::fromLatin1(tier.name));
            e.insert(QStringLiteral("key"), key);
            e.insert(QStringLiteral("label"), label);
            e.insert(QStringLiteral("type"), model->optType(row));
            e.insert(QStringLiteral("currentValue"),
                     QJsonValue::fromVariant(model->optValue(row)));
            e.insert(QStringLiteral("category"), model->optCategory(row));
            const QString unit = model->optUnit(row);
            if (!unit.isEmpty())
              e.insert(QStringLiteral("unit"), unit);
            const bool ro = model->optReadonly(row);
            if (ro)
              e.insert(QStringLiteral("readonly"), true);
            const QStringList enums = model->optEnumLabelsList(row);
            if (!enums.isEmpty()) {
              QJsonArray ev;
              for (const QString &s : enums) ev.append(s);
              e.insert(QStringLiteral("enumValues"), ev);
            }
            const double mn = model->optMin(row);
            const double mx = model->optMax(row);
            if (mn != 0.0 || mx != 0.0) {
              e.insert(QStringLiteral("min"), mn);
              e.insert(QStringLiteral("max"), mx);
            }
            keys.append(e);
            ++emitted;
          }
          if (truncated)
            break;
        }
        QJsonObject d;
        d.insert(QStringLiteral("keys"), keys);
        d.insert(QStringLiteral("count"), emitted);
        d.insert(QStringLiteral("truncated"), truncated);
        return AppToolResult::success(d);
      }});
}

namespace {
const QJsonObject &sliceRecommendationTable()
{
  static const auto table = [] {
    QFile file(QStringLiteral(":/ai/slice_recommendations.json"));
    if (!file.open(QIODevice::ReadOnly))
      return QJsonObject{};
    return QJsonDocument::fromJson(file.readAll()).object();
  }();
  return table;
}
}

void AppToolRegistry::registerConfigTools() {
  auto goal = stringProp(QStringLiteral("speed, appearance, strength or overhang"));
  goal.insert(QStringLiteral("enum"), QJsonArray{"speed", "appearance", "strength", "overhang"});
  tools_.push_back(AppTool{
      QStringLiteral("recommend_slice_parameters"),
      QStringLiteral("Read-only offline slicing parameter recommendation for the active plate. "
                     "Select the user's goal only. The app reads the active printer, material, "
                     "plate and geometry. Pilot coverage: Creality K1C 0.4 mm, Textured PEI, "
                     "Generic PLA, PETG, ABS and TPU K1C presets. Null risk means unknown. "
                     "Settings are suggestions and have not been applied or physically printed."),
      objSchema({{QStringLiteral("goal"), goal}}, {QStringLiteral("goal")}),
      false,
      [](const QJsonObject &) {
        return AppToolResult::failure(QStringLiteral("This tool requires asynchronous execution."));
      },
      [this](const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard) {
        const QString goal = args.value(QStringLiteral("goal")).toString();
        if (args.size() != 1 || !QStringList{"speed", "appearance", "strength", "overhang"}.contains(goal)) {
          done(AppToolResult::failure(QStringLiteral("Choose speed, appearance, strength or overhang.")));
          return;
        }
        const auto unavailable = [&done](const QString &reason) {
          done(AppToolResult::success({{"status", "unsupported"}, {"reason", reason}}));
        };
        if (!project_ || !config_ || project_->loadInFlight()) {
          unavailable(QStringLiteral("The active project is unavailable."));
          return;
        }
        const int plate = project_->currentPlateIndex();
        const auto printer = config_->currentPrinterPreset();
        const auto filamentPresets = config_->slotFilamentPresetNames();
        const auto settings = config_->mergedConfigValues();
        const auto resolved = SliceService::makeResolvedPlateConfig(settings, project_->plateDynamicConfig(plate));
        const auto *nozzles = resolved.option<Slic3r::ConfigOptionFloats>("nozzle_diameter");
        const auto *bed = resolved.option("curr_bed_type");
        const auto *defaultBed = resolved.option("default_bed_type");
        const std::string bedType = bed ? bed->serialize() : (defaultBed ? defaultBed->serialize() : "");
        if (plate < 0 || printer != QStringLiteral("Creality K1C 0.4 nozzle")
            || !nozzles || nozzles->values.size() != 1 || qAbs(nozzles->values.front() - 0.4) > 1e-6
            || filamentPresets.size() != 1 || bedType != "Textured PEI Plate") {
          unavailable(QStringLiteral("This pilot covers one filament slot on Creality K1C 0.4 mm with Textured PEI Plate."));
          return;
        }
        const auto &table = sliceRecommendationTable();
        QJsonObject row;
        for (const auto &item : table.value(QStringLiteral("rows")).toArray()) {
          const auto entry = item.toObject();
          const auto material = entry.value(QStringLiteral("profile")).toObject()
              .value(QStringLiteral("filament_settings_id")).toArray();
          if (entry.value(QStringLiteral("goal")).toString() == goal &&
              !material.isEmpty() && material.first().toString() == filamentPresets.first()) {
            row = entry;
            break;
          }
        }
        if (row.isEmpty()) {
          unavailable(table.isEmpty() ? QStringLiteral("The built-in recommendation data is unavailable.")
              : QStringLiteral("The active filament preset is outside the verified pilot."));
          return;
        }
        const int printIndex = project_->platePrintIndex(plate);
        const auto geometry = project_->plateGeometrySignature(plate);
        const auto source = table.value(QStringLiteral("source"));
        SliceDoctorController::assessRecommendationGeometry(*project_, resolved, plate, this,
            [this, done = std::move(done), row, source, plate, printIndex, geometry, settings](QVariantMap evidence) {
          if (project_->loadInFlight() || project_->currentPlateIndex() != plate
              || project_->platePrintIndex(plate) != printIndex
              || project_->plateGeometrySignature(plate) != geometry
              || config_->mergedConfigValues() != settings) {
            done(AppToolResult::failure(QStringLiteral("The active plate or settings changed. Request the recommendation again.")));
            return;
          }
          auto proposed = row.value(QStringLiteral("process")).toObject();
          auto risks = QJsonObject::fromVariantMap(evidence);
          for (const auto &key : {QStringLiteral("overhang_risk"), QStringLiteral("contact_insufficient")})
            if (!risks.contains(key))
              risks.insert(key, QJsonValue::Null);
          const auto conditions = row.value(QStringLiteral("conditional")).toObject();
          for (auto it = conditions.begin(); it != conditions.end(); ++it) {
            const auto condition = it.value().toObject();
            if (!risks.value(condition.value(QStringLiteral("feature")).toString()).toBool())
              continue;
            const auto overlay = condition.value(QStringLiteral("overlay")).toObject();
            for (auto change = overlay.begin(); change != overlay.end(); ++change)
              proposed.insert(change.key(), change.value());
          }
          done(AppToolResult::success({{"status", "recommendation"}, {"goal", row.value("goal")},
              {"material", row.value("material")}, {"plate", plate + 1}, {"geometry", risks},
              {"referenceProfile", row.value("profile")}, {"processSettings", proposed},
              {"source", source}, {"applied", false}, {"physicallyValidated", false}}));
        });
      }});

  // ── Config actions ────────────────────────────────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("set_config_value"),
      QStringLiteral("Set one configuration value on the active tier (same "
                     "pipeline as editing it in the settings UI). Call "
                     "list_config_keys first for exact key names and value "
                     "formats (percents are strings like \"15%\"). Returns the "
                     "applied value."),
      objSchema(
          {{QStringLiteral("key"), stringProp(QStringLiteral("Config key, e.g. wall_loops / sparse_infill_density / nozzle_temp"))},
           {QStringLiteral("value"), prop(QStringLiteral("string"),
                                          QStringLiteral("New value as a string (\"4\", \"true\", \"15%\", \"0.2mm\"); format must match list_config_keys currentValue"))}},
          {QStringLiteral("key"), QStringLiteral("value")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString key = args.value(QStringLiteral("key")).toString();
        if (key.isEmpty())
          return AppToolResult::failure(QStringLiteral("key is required"));
        const QJsonValue raw = args.value(QStringLiteral("value"));
        const QVariant value = raw.toVariant();

        // Numeric values may need string coercion for string-typed options
        // (percents, enums by label) and vice versa — try the ladder.
        if (config_->setValue(key, value))
          return AppToolResult::success(
              QJsonObject{{QStringLiteral("key"), key},
                          {QStringLiteral("appliedValue"), raw}});
        if (raw.isDouble()) {
          const QString asString = QString::number(raw.toDouble());
          if (config_->setValue(key, asString))
            return AppToolResult::success(
                QJsonObject{{QStringLiteral("key"), key},
                            {QStringLiteral("appliedValue"), asString}});
        } else if (raw.isString()) {
          bool numOk = false;
          const double asDouble = raw.toString().toDouble(&numOk);
          if (numOk && config_->setValue(key, asDouble))
            return AppToolResult::success(
                QJsonObject{{QStringLiteral("key"), key},
                            {QStringLiteral("appliedValue"), asDouble}});
        }
        return AppToolResult::failure(
            QStringLiteral("setValue failed for key '%1' (unknown key or bad value type); "
                           "check list_config_keys")
                .arg(key));
      }});

  tools_.push_back(AppTool{
      QStringLiteral("select_preset"),
      QStringLiteral("Switch the active printer, filament or print preset by "
                     "name. Use get_presets to discover available names."),
      objSchema(
          {{QStringLiteral("kind"), prop(QStringLiteral("string"), QStringLiteral("printer | filament | print"))},
           {QStringLiteral("name"), stringProp(QStringLiteral("Preset name"))}},
          {QStringLiteral("kind"), QStringLiteral("name")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString kind = args.value(QStringLiteral("kind")).toString();
        const QString name = args.value(QStringLiteral("name")).toString();
        if (kind == QStringLiteral("printer")) {
          config_->setCurrentPrinterPreset(name);
          if (config_->currentPrinterPreset() != name)
            return AppToolResult::failure(QStringLiteral("preset not applied"));
        } else if (kind == QStringLiteral("filament")) {
          config_->setCurrentFilamentPreset(name);
          if (config_->currentFilamentPreset() != name)
            return AppToolResult::failure(QStringLiteral("preset not applied"));
        } else if (kind == QStringLiteral("print")) {
          config_->setCurrentPrintPreset(name);
          if (config_->currentPrintPreset() != name)
            return AppToolResult::failure(QStringLiteral("preset not applied"));
        } else {
          return AppToolResult::failure(
              QStringLiteral("kind must be printer|filament|print, got '%1'").arg(kind));
        }
        QJsonObject d;
        d.insert(QStringLiteral("kind"), kind);
        d.insert(QStringLiteral("name"), name);
        return AppToolResult::success(d);
      }});
}

void AppToolRegistry::registerSliceJobTools() {
  // ── Slicing actions (async; poll get_slice_status) ───────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("slice_plate"),
      QStringLiteral("Start slicing one plate (async). Returns immediately; "
                     "poll get_slice_status until state is completed/error."),
      objSchema({
          {QStringLiteral("plateIndex"), intProp(QStringLiteral("Plate to slice (default: current)"))},
      }),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const auto requested = args.value(QStringLiteral("plateIndex"));
        const int plate = requested.isUndefined() ? project_->currentPlateIndex() : requested.toInt(-1);
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        if (!editor_->requestPlateSlice(plate, true))
          return AppToolResult::failure(QStringLiteral("Plate %1 is not ready or another job is busy").arg(plate));
        QJsonObject d;
        d.insert(QStringLiteral("started"), true);
        d.insert(QStringLiteral("plateIndex"), plate);
        d.insert(QStringLiteral("poll"), QStringLiteral("get_slice_status"));
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("slice_all_plates"),
      QStringLiteral("Slice every printable, ready plate in sequence (async). "
                     "Poll get_slice_status."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->requestSliceAll())
          return AppToolResult::failure(QStringLiteral("No ready plates or another job is busy"));
        return AppToolResult::success(
            QJsonObject{{QStringLiteral("started"), slice_->slicing()},
                        {QStringLiteral("reused"), !slice_->slicing()},
                        {QStringLiteral("poll"), QStringLiteral("get_slice_status")}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("cancel_slice"),
      QStringLiteral("Cancel the in-flight slice or export job."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (slice_->exportBusy())
          slice_->cancelExport();
        else if (project_->isExportingGcode3mf())
          project_->cancelGcode3mfExport();
        else if (slice_->slicing())
          slice_->cancelSlice();
        else
          return AppToolResult::failure(QStringLiteral("No slice or G-code export is running"));
        return AppToolResult::success();
      }});

  const auto exportNew = [this](const QJsonObject &args, std::function<void(AppToolResult)> done,
                                 ToolCallGuard guard) -> AppToolResult {
    const auto input = args.value(QStringLiteral("path")).toString();
    if (input.contains(QStringLiteral("://")) && !QUrl(input).isLocalFile())
      return AppToolResult::failure(QStringLiteral("A local G-code path is required"));
    const auto path = urlToLocalPath(input);
    if (path.trimmed().isEmpty())
      return AppToolResult::failure(QStringLiteral("path is required"));
    const QFileInfo destInfo(path);
    if (!destInfo.isAbsolute() || destInfo.isSymLink()
        || !path.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive))
      return AppToolResult::failure(QStringLiteral("An absolute, non-symlink .gcode destination path is required"));
    const auto index = args.value(QStringLiteral("plateIndex"));
    const int plate = index.isUndefined() ? slice_->resultPlateIndex() : index.toInt(-1);
    if (plate < 0 || !slice_->hasPlateResult(plate))
      return AppToolResult::failure(QStringLiteral("Plate %1 has no slice result; slice it first").arg(plate));
    const auto reason = slice_->exportBlockReason(plate);
    if (!reason.isEmpty())
      return AppToolResult::failure(reason);

    SliceService::ExportCompletion completion;
    if (done) {
      completion = [done = std::move(done), plate](bool ok, const QString &value) {
        if (!ok)
          return done(AppToolResult::failure(value));
        done(AppToolResult::success({{QStringLiteral("exported"), true},
                                     {QStringLiteral("plateIndex"), plate},
                                     {QStringLiteral("path"), value}}));
      };
    }
    if (!slice_->exportNewPlateGCodeToPath(plate, path, std::move(guard), std::move(completion)))
      return AppToolResult::failure(slice_->statusLabel());
    return AppToolResult::success({{QStringLiteral("accepted"), true}, {QStringLiteral("started"), true},
                                   {QStringLiteral("pending"), true}, {QStringLiteral("exported"), false},
                                   {QStringLiteral("plateIndex"), plate}, {QStringLiteral("path"), path}});
  };
  tools_.push_back(AppTool{
      QStringLiteral("export_gcode"),
      QStringLiteral("Export a sliced plate to a new G-code file. Existing destinations are refused."),
      objSchema(
          {{QStringLiteral("path"), stringProp(QStringLiteral("Destination .gcode file path"))},
           {QStringLiteral("plateIndex"), intProp(QStringLiteral("Plate to export (default: last result plate)"))}},
          {QStringLiteral("path")}),
      true,
      [exportNew](const QJsonObject &args) { return exportNew(args, {}, {}); },
      [exportNew](const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        const auto dispatch = exportNew(args, done, std::move(guard));
        if (!dispatch.ok)
          done(dispatch);
      }});
}

void AppToolRegistry::registerPresetManageTools() {
  // ── WYSIWYG P2: scoped options, preset & plate-parameter management ──────

  tools_.push_back(AppTool{
      QStringLiteral("get_presets"),
      QStringLiteral("List available preset names per tier: printer, "
                     "filament and print (user-editable presets)."),
      objSchema({}),
      false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject d;
        // PresetService::Category: Print=0, Filament=1, Printer=2.
        d.insert(QStringLiteral("printer"),
                 QJsonArray::fromStringList(
                     config_->userPresetNamesForCategory(2)));
        d.insert(QStringLiteral("filament"),
                 QJsonArray::fromStringList(
                     config_->userPresetNamesForCategory(1)));
        d.insert(QStringLiteral("print"),
                 QJsonArray::fromStringList(
                     config_->userPresetNamesForCategory(0)));
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_current_presets"),
      QStringLiteral("Read the active preset combination: printer, "
                     "filament (per slot) and print preset names."),
      objSchema({}),
      false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject d;
        d.insert(QStringLiteral("printer"), config_->currentPrinterPreset());
        d.insert(QStringLiteral("filament"), config_->currentFilamentPreset());
        d.insert(QStringLiteral("print"), config_->currentPrintPreset());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("save_preset"),
      QStringLiteral("Save the current (possibly modified) preset values "
                     "into the active preset."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!config_->saveCurrentPreset())
          return AppToolResult::failure(
              QStringLiteral("saveCurrentPreset failed"));
        return AppToolResult::success({{QStringLiteral("saved"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("create_preset"),
      QStringLiteral("Create a new user preset under one tier "
                     "(kind: printer|filament|print), inheriting the "
                     "tier's defaults."),
      objSchema({{QStringLiteral("kind"),
                  prop(QStringLiteral("string"),
                       QStringLiteral("printer | filament | print"))},
                 {QStringLiteral("name"), stringProp(QStringLiteral("New preset name"))}},
                {QStringLiteral("kind"), QStringLiteral("name")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString kind = args.value(QStringLiteral("kind")).toString();
        // PresetService::Category: Print=0, Filament=1, Printer=2.
        int category = -1;
        if (kind == QStringLiteral("printer")) category = 2;
        else if (kind == QStringLiteral("filament")) category = 1;
        else if (kind == QStringLiteral("print")) category = 0;
        else return AppToolResult::failure(
            QStringLiteral("kind must be printer|filament|print"));
        if (!config_->createCustomPreset(
                category, args.value(QStringLiteral("name")).toString()))
          return AppToolResult::failure(
              QStringLiteral("createCustomPreset failed (name taken?)"));
        return AppToolResult::success({{QStringLiteral("created"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("delete_preset"),
      QStringLiteral("Delete a user preset permanently."),
      objSchema({{QStringLiteral("kind"),
                  prop(QStringLiteral("string"),
                       QStringLiteral("printer | filament | print"))},
                 {QStringLiteral("name"), stringProp(QStringLiteral("Preset name"))}},
                {QStringLiteral("kind"), QStringLiteral("name")}),
      true,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString kind = args.value(QStringLiteral("kind")).toString();
        int category = -1;
        if (kind == QStringLiteral("printer")) category = 2;
        else if (kind == QStringLiteral("filament")) category = 1;
        else if (kind == QStringLiteral("print")) category = 0;
        else return AppToolResult::failure(
            QStringLiteral("kind must be printer|filament|print"));
        if (!config_->deletePreset(
                category, args.value(QStringLiteral("name")).toString()))
          return AppToolResult::failure(
              QStringLiteral("deletePreset failed (builtin presets "
                             "cannot be deleted)"));
        return AppToolResult::success({{QStringLiteral("deleted"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("rename_preset"),
      QStringLiteral("Rename a user preset."),
      objSchema({{QStringLiteral("kind"),
                  prop(QStringLiteral("string"),
                       QStringLiteral("printer | filament | print"))},
                 {QStringLiteral("oldName"), stringProp(QStringLiteral("Current name"))},
                 {QStringLiteral("newName"), stringProp(QStringLiteral("New name"))}},
                {QStringLiteral("kind"), QStringLiteral("oldName"),
                 QStringLiteral("newName")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString kind = args.value(QStringLiteral("kind")).toString();
        int category = -1;
        if (kind == QStringLiteral("printer")) category = 2;
        else if (kind == QStringLiteral("filament")) category = 1;
        else if (kind == QStringLiteral("print")) category = 0;
        else return AppToolResult::failure(
            QStringLiteral("kind must be printer|filament|print"));
        if (!config_->renamePreset(
                category, args.value(QStringLiteral("oldName")).toString(),
                args.value(QStringLiteral("newName")).toString()))
          return AppToolResult::failure(
              QStringLiteral("renamePreset failed"));
        return AppToolResult::success({{QStringLiteral("renamed"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("compare_presets"),
      QStringLiteral("Compare two presets of the same tier; returns the "
                     "keys whose values differ."),
      objSchema({{QStringLiteral("presetA"), stringProp(QStringLiteral("First preset name"))},
                 {QStringLiteral("presetB"),
                  stringProp(QStringLiteral("Second preset name"))}},
                {QStringLiteral("presetA"), QStringLiteral("presetB")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QStringList diff = config_->comparePresets(
            args.value(QStringLiteral("presetA")).toString(),
            args.value(QStringLiteral("presetB")).toString());
        QJsonObject d;
        d.insert(QStringLiteral("differingKeys"),
                 QJsonArray::fromStringList(diff));
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_scoped_option"),
      QStringLiteral("Set a per-object or per-volume configuration "
                     "override (like the object-process-settings dialog). "
                     "volumeIndex=-1 sets the whole object."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object index"))},
                 {QStringLiteral("volumeIndex"),
                  intProp(QStringLiteral("Volume index or -1 for whole "
                                          "object"))},
                 {QStringLiteral("key"), stringProp(QStringLiteral("Config key, e.g. layer_height"))},
                 {QStringLiteral("value"),
                  prop(QStringLiteral("string"),
                       QStringLiteral("Value (string form; numbers are "
                                      "coerced)"))}},
                {QStringLiteral("objectIndex"), QStringLiteral("key"),
                 QStringLiteral("value")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int obj = args.value(QStringLiteral("objectIndex")).toInt(-1);
        const int vol = args.value(QStringLiteral("volumeIndex")).toInt(-1);
        const QString key = args.value(QStringLiteral("key")).toString();
        if (obj < 0 || obj >= project_->modelCount())
          return AppToolResult::failure(
              QStringLiteral("objectIndex out of range"));
        if (!editor_->setScopedOptionValue(
                obj, vol, key,
                args.value(QStringLiteral("value")).toVariant()))
          return AppToolResult::failure(
              QStringLiteral("setScopedOptionValue failed for %1")
                  .arg(key));
        return AppToolResult::success(
            {{QStringLiteral("set"), true},
             {QStringLiteral("overrideCount"), config_->scopeOverrideCount()}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_scoped_option"),
      QStringLiteral("Read a per-object/volume override value and the "
                     "inheritance summary. volumeIndex=-1 reads the whole "
                     "object."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object index"))},
                 {QStringLiteral("volumeIndex"),
                  intProp(QStringLiteral("Volume index or -1"))},
                 {QStringLiteral("key"), stringProp(QStringLiteral("Config key"))}},
                {QStringLiteral("objectIndex"), QStringLiteral("key")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int obj = args.value(QStringLiteral("objectIndex")).toInt(-1);
        const int vol = args.value(QStringLiteral("volumeIndex")).toInt(-1);
        const QString key = args.value(QStringLiteral("key")).toString();
        if (obj < 0 || obj >= project_->modelCount())
          return AppToolResult::failure(
              QStringLiteral("objectIndex out of range"));
        QJsonObject d;
        d.insert(QStringLiteral("key"), key);
        d.insert(QStringLiteral("value"),
                 QJsonValue::fromVariant(
                     editor_->scopedOptionValue(obj, vol, key)));
        d.insert(QStringLiteral("diffSummary"),
                 config_->scopeDiffSummary(key));
        d.insert(QStringLiteral("overrideCount"), config_->scopeOverrideCount());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("reset_scoped_option"),
      QStringLiteral("Remove a per-object/volume override so the value "
                     "inherits from the global preset again."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object index"))},
                 {QStringLiteral("volumeIndex"),
                  intProp(QStringLiteral("Volume index or -1"))},
                 {QStringLiteral("key"), stringProp(QStringLiteral("Config key"))}},
                {QStringLiteral("objectIndex"), QStringLiteral("key")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!editor_->resetScopedOptionValue(
                args.value(QStringLiteral("objectIndex")).toInt(-1),
                args.value(QStringLiteral("volumeIndex")).toInt(-1),
                args.value(QStringLiteral("key")).toString()))
          return AppToolResult::failure(
              QStringLiteral("resetScopedOptionValue failed (no "
                             "override present?)"));
        return AppToolResult::success({{QStringLiteral("reset"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_extruder_count"),
      QStringLiteral("Set the number of filament slots (extruders) for the "
                     "current printer profile. Shrinking remaps object and "
                     "volume assignments through the unified undoable "
                     "delete path (one step per removed slot)."),
      objSchema({{QStringLiteral("count"),
                  intProp(QStringLiteral("Filament slot count, 1..64"))}},
                {QStringLiteral("count")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int count = qBound(1, args.value(QStringLiteral("count")).toInt(1), 64);
        // Each added or removed slot follows the sidebar's undoable edit.
        int current = config_->filamentSlotCount();
        while (current > count)
        {
          if (!editor_->deleteFilamentSlot(current - 1))
            return AppToolResult::failure(
                QStringLiteral("deleteFilamentSlot failed while shrinking"));
          current = config_->filamentSlotCount();
        }
        while (current < count)
        {
          if (!editor_->addFilamentSlot())
            return AppToolResult::failure(
                QStringLiteral("addFilamentSlot failed while growing"));
          current = config_->filamentSlotCount();
        }
        return AppToolResult::success({{QStringLiteral("set"), true},
                                       {QStringLiteral("slots"), current}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_filament_color"),
      QStringLiteral("Set the colour (hex like #RRGGBB) of one filament "
                     "slot."),
      objSchema({{QStringLiteral("slot"),
                  intProp(QStringLiteral("1-based filament slot"))},
                 {QStringLiteral("colour"),
                  stringProp(QStringLiteral("Hex colour like #RRGGBB"))}},
                {QStringLiteral("slot"), QStringLiteral("colour")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!config_->setFilamentColourForSlot(
                args.value(QStringLiteral("slot")).toInt(1),
                args.value(QStringLiteral("colour")).toString()))
          return AppToolResult::failure(
              QStringLiteral("setFilamentColourForSlot failed"));
        return AppToolResult::success({{QStringLiteral("set"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_plate_settings"),
      QStringLiteral("Set per-plate print parameters: bed type "
                     "(0=default/PC, 1=PC, 2=EPHG, 3=PEI, 4=PTFE...), "
                     "print sequence (0=by object, 1=by layer) and "
                     "spiral vase mode (0/1). Omitted fields are kept."),
      objSchema({{QStringLiteral("plateIndex"),
                  intProp(QStringLiteral("Plate (default: current)"))},
                 {QStringLiteral("bedType"), intProp(QStringLiteral("Bed type enum"))},
                 {QStringLiteral("printSequence"),
                  intProp(QStringLiteral("0=by object, 1=by layer"))},
                 {QStringLiteral("spiralMode"),
                  intProp(QStringLiteral("0=off, 1=on"))}},
                {}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (cad_)
          cad_->ensureFinalGeometryActive();
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(
            project_->currentPlateIndex());
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        bool any = false;
        if (args.contains(QStringLiteral("bedType"))) {
          if (!editor_->setPlateBedType(
                  plate, args.value(QStringLiteral("bedType")).toInt(0)))
            return AppToolResult::failure(QStringLiteral("setPlateBedType failed"));
          any = true;
        }
        if (args.contains(QStringLiteral("printSequence"))) {
          if (!editor_->setPlatePrintSequence(
                  plate, args.value(QStringLiteral("printSequence")).toInt(0)))
            return AppToolResult::failure(
                QStringLiteral("setPlatePrintSequence failed"));
          any = true;
        }
        if (args.contains(QStringLiteral("spiralMode"))) {
          if (!editor_->setPlateSpiralMode(
                  plate, args.value(QStringLiteral("spiralMode")).toInt(0)))
            return AppToolResult::failure(
                QStringLiteral("setPlateSpiralMode failed"));
          any = true;
        }
        if (!any)
          return AppToolResult::failure(
              QStringLiteral("no settings given"));
        return AppToolResult::success({{QStringLiteral("plateIndex"), plate}});
      }});
}

void AppToolRegistry::registerPreviewTools() {
  // ── WYSIWYG P3: G-code preview, project files, model export ──────────────

  if (preview_) {
    tools_.push_back(AppTool{
        QStringLiteral("get_preview_state"),
        QStringLiteral("Read the G-code preview state: view mode index, layer "
                       "count, current layer range, playback state and "
                       "filament usage. Only meaningful after a slice."),
        objSchema({}),
        false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonObject d;
          d.insert(QStringLiteral("externalReadOnly"), preview_->externalGcodeReadOnly());
          d.insert(QStringLiteral("viewModeIndex"), preview_->viewModeIndex());
          d.insert(QStringLiteral("layerCount"), preview_->layerCount());
          d.insert(QStringLiteral("currentLayerMin"),
                   preview_->currentLayerMin());
          d.insert(QStringLiteral("currentLayerMax"),
                   preview_->currentLayerMax());
          d.insert(QStringLiteral("playing"), preview_->isPlaying());
          d.insert(QStringLiteral("currentLayerLabel"),
                   preview_->currentLayerLabel());
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_preview_mode"),
        QStringLiteral("Switch the G-code preview color view mode by index "
                       "(0=feature type, then per-filament/ speed/ height/ "
                       "width/ flow/ layer time/ fan/ temperature/ ...; "
                       "16 modes total, mirrors the preview combo box)."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("View mode index 0..15"))}},
                  {QStringLiteral("index")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const int idx = args.value(QStringLiteral("index")).toInt(-1);
          if (idx < 0 || idx > 15)
            return AppToolResult::failure(QStringLiteral("index must be 0..15"));
          preview_->setViewModeIndex(idx);
          return AppToolResult::success({{QStringLiteral("viewModeIndex"), idx}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_layer_range"),
        QStringLiteral("Limit the G-code preview to a layer range "
                       "(1-based, inclusive)."),
        objSchema({{QStringLiteral("minLayer"), intProp(QStringLiteral("First layer, 1-based"))},
                   {QStringLiteral("maxLayer"), intProp(QStringLiteral("Last layer, 1-based"))}},
                  {QStringLiteral("minLayer"), QStringLiteral("maxLayer")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->setLayerRange(
              args.value(QStringLiteral("minLayer")).toInt(1),
              args.value(QStringLiteral("maxLayer")).toInt(1));
          return AppToolResult::success({{QStringLiteral("set"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("jump_to_layer"),
        QStringLiteral("Jump the preview to one layer (1-based)."),
        objSchema({{QStringLiteral("layer"), intProp(QStringLiteral("1-based layer number"))}},
                  {QStringLiteral("layer")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->jumpToLayer(args.value(QStringLiteral("layer")).toInt(1));
          return AppToolResult::success({{QStringLiteral("jumped"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("play_preview"),
        QStringLiteral("Toggle G-code print-path playback (play/pause)."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          preview_->togglePlayPause();
          return AppToolResult::success(
              {{QStringLiteral("playing"), preview_->isPlaying()}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("preview_step"),
        QStringLiteral("Step the print-path playback by delta moves "
                       "(negative = backwards)."),
        objSchema({{QStringLiteral("delta"), intProp(QStringLiteral("Signed move count"))}},
                  {QStringLiteral("delta")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->stepCurrentMove(
              args.value(QStringLiteral("delta")).toInt(1));
          return AppToolResult::success({{QStringLiteral("stepped"), true}});
        }});

    // Tool layers are 1-based. The rail and model conversion use zero-based
    // ticks. Reject no-ops and read-only edits before claiming success.
    const auto tickLayer = [this](const QJsonObject &args, bool remove) {
      const int number = args.value(QStringLiteral("layer")).toInt();
      if (!preview_->canEditLayerInstructions() || number < 1 || number > preview_->layerCount())
        return -1;
      const int index = number - 1;
      return preview_->tickAtLayer(index).isEmpty() == remove ? -1 : index;
    };
    tools_.push_back(AppTool{
        QStringLiteral("add_color_change"),
        QStringLiteral("Insert a filament (color) change tick at a layer: "
                       "switches to the given 1-based extruder with the "
                       "given hex colour from that layer on."),
        objSchema({{QStringLiteral("layer"), intProp(QStringLiteral("1-based layer"))},
                   {QStringLiteral("extruder"), intProp(QStringLiteral("1-based extruder"))},
                   {QStringLiteral("color"), stringProp(QStringLiteral("Hex colour #RRGGBB"))}},
                  {QStringLiteral("layer"), QStringLiteral("extruder"),
                   QStringLiteral("color")}),
        false,
        [this, tickLayer](const QJsonObject &args) -> AppToolResult {
          const int layer = tickLayer(args, false);
          if (layer < 0)
            return AppToolResult::failure(QStringLiteral("Layer instruction unavailable or invalid"));
          preview_->addColorChangeAtLayer(layer,
              qMax(0, args.value(QStringLiteral("extruder")).toInt(1) - 1),
              args.value(QStringLiteral("color")).toString());
          return AppToolResult::success({{QStringLiteral("added"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("add_pause_tick"),
        QStringLiteral("Insert a print pause at a layer."),
        objSchema({{QStringLiteral("layer"), intProp(QStringLiteral("1-based layer"))}},
                  {QStringLiteral("layer")}),
        false,
        [this, tickLayer](const QJsonObject &args) -> AppToolResult {
          const int layer = tickLayer(args, false);
          if (layer < 0)
            return AppToolResult::failure(QStringLiteral("Layer instruction unavailable or invalid"));
          preview_->addPauseAtLayer(layer);
          return AppToolResult::success({{QStringLiteral("added"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("remove_tick"),
        QStringLiteral("Remove the color-change/pause/custom-G-code tick at "
                       "a layer."),
        objSchema({{QStringLiteral("layer"), intProp(QStringLiteral("1-based layer"))}},
                  {QStringLiteral("layer")}),
        false,
        [this, tickLayer](const QJsonObject &args) -> AppToolResult {
          const int layer = tickLayer(args, true);
          if (layer < 0)
            return AppToolResult::failure(QStringLiteral("Layer instruction unavailable or invalid"));
          preview_->removeTickAtLayer(layer);
          return AppToolResult::success({{QStringLiteral("removed"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("toggle_preview_visibility"),
        QStringLiteral("Toggle G-code preview visibility: role "
                       "(kindIndex in the legend role list) or extruder "
                       "(1-based extruderId)."),
        objSchema({{QStringLiteral("target"),
                    prop(QStringLiteral("string"), QStringLiteral("\"role\" or \"extruder\""))},
                   {QStringLiteral("index"), intProp(QStringLiteral("roleIndex or extruderId"))}},
                  {QStringLiteral("target"), QStringLiteral("index")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const int idx = args.value(QStringLiteral("index")).toInt(-1);
          if (args.value(QStringLiteral("target")).toString() ==
              QStringLiteral("extruder"))
            preview_->toggleExtruderVisibility(idx);
          else
            preview_->toggleRoleVisibility(idx);
          return AppToolResult::success({{QStringLiteral("toggled"), true}});
        }});
  }
}

void AppToolRegistry::registerExternalGcodeTool() {
  tools_.push_back(AppTool{
      QStringLiteral("open_gcode_preview"),
      QStringLiteral("Open a local .gcode as a new read-only preview document. "
                     "Replaces the current workspace after confirmation."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Absolute local .gcode path"))}},
                {QStringLiteral("path")}),
      true,
      [](const QJsonObject &) {
        return AppToolResult::failure(QStringLiteral("Opening G-code requires asynchronous UI confirmation"));
      },
      [ui = ui_](const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        const QString input = args.value(QStringLiteral("path")).toString();
        const QString path = urlToLocalPath(input);
        if (!ui || !guard || !guard() || args.size() != 1 || path.contains(QChar::Null)
            || (input.contains(QStringLiteral("://")) && !QUrl(input).isLocalFile())
            || !QFileInfo(path).isAbsolute()) {
          done(AppToolResult::failure(QStringLiteral("Preview unavailable or invalid local path")));
          return;
        }
        ui->openGcodePreview(path, [done = std::move(done)](bool ok, const QString &committed) {
          if (ok)
            done(AppToolResult::success({{QStringLiteral("loaded"), true}, {QStringLiteral("path"), committed}}));
          else
            done(AppToolResult::failure(QStringLiteral("Opening G-code was rejected, cancelled or failed")));
        }, std::move(guard));
      }});
}

void AppToolRegistry::registerMonitorTools() {
  // ── WYSIWYG P4: devices, printing, calibration ───────────────────────────
  // Async device actions return "requested" and the agent polls the matching
  // get_* tool (same pattern as slice_plate / get_slice_status). With no
  // MonitorViewModel (headless) or no devices, tools fail with a clear
  // error instead of pretending success.

  if (monitor_) {
    tools_.push_back(AppTool{
        QStringLiteral("get_devices"),
        QStringLiteral("List discovered printers with name, model, ip, "
                       "online state and connection status."),
        objSchema({}),
        false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonObject d;
          d.insert(QStringLiteral("devices"),
                   QJsonArray::fromVariantList(
                       monitor_->discoveredPrinters()));
          d.insert(QStringLiteral("selectedDeviceIndex"),
                   monitor_->selectedDeviceIndex());
          d.insert(QStringLiteral("selectedDeviceName"),
                   monitor_->selectedDeviceName());
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("scan_devices"),
        QStringLiteral("Start a network device scan (async). Poll "
                       "get_devices afterwards."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          monitor_->scanDevices();
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"), QStringLiteral("get_devices")}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("select_device"),
        QStringLiteral("Select one discovered printer by index from "
                       "get_devices output."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("Device index"))}},
                  {QStringLiteral("index")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          monitor_->selectDevice(args.value(QStringLiteral("index")).toInt(-1));
          QJsonObject d;
          d.insert(QStringLiteral("selected"), true);
          d.insert(QStringLiteral("name"), monitor_->selectedDeviceName());
          d.insert(QStringLiteral("online"), monitor_->selectedDeviceOnline());
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("connect_device"),
        QStringLiteral("Connect to a discovered printer (async). Poll "
                       "get_device_status until connected."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("Device index (default: selected)"))}},
                  {}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const int idx = args.contains(QStringLiteral("index"))
                              ? args.value(QStringLiteral("index")).toInt(-1)
                              : monitor_->selectedDeviceIndex();
          if (idx < 0)
            return AppToolResult::failure(
                QStringLiteral("no device selected; pass index"));
          monitor_->connectDevice(idx);
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"),
                QStringLiteral("get_device_status")}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("disconnect_device"),
        QStringLiteral("Disconnect from a printer."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("Device index (default: selected)"))}},
                  {}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const int idx = args.contains(QStringLiteral("index"))
                              ? args.value(QStringLiteral("index")).toInt(-1)
                              : monitor_->selectedDeviceIndex();
          if (idx < 0)
            return AppToolResult::failure(
                QStringLiteral("no device selected; pass index"));
          monitor_->disconnectDevice(idx);
          return AppToolResult::success({{QStringLiteral("done"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("add_device_manual"),
        QStringLiteral("Add a printer manually by name and ip address."),
        objSchema({{QStringLiteral("name"), stringProp(QStringLiteral("Display name"))},
                   {QStringLiteral("ip"), stringProp(QStringLiteral("IP address"))},
                   {QStringLiteral("accessCode"),
                    stringProp(QStringLiteral("LAN access code (empty for "
                                              "open devices)"))}},
                  {QStringLiteral("name"), QStringLiteral("ip")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          if (!monitor_->addManualDevice(
                  args.value(QStringLiteral("name")).toString(),
                  args.value(QStringLiteral("ip")).toString(),
                  args.value(QStringLiteral("accessCode")).toString()))
            return AppToolResult::failure(
                QStringLiteral("addManualDevice failed"));
          return AppToolResult::success({{QStringLiteral("added"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("get_device_status"),
        QStringLiteral("Read the selected printer's live status: online, "
                       "connection, temperatures, progress, current task, "
                       "layer, remaining time, lights, camera flags."),
        objSchema({}),
        false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonObject d;
          d.insert(QStringLiteral("name"), monitor_->selectedDeviceName());
          d.insert(QStringLiteral("model"), monitor_->selectedDeviceModel());
          d.insert(QStringLiteral("ip"), monitor_->selectedDeviceIp());
          d.insert(QStringLiteral("online"), monitor_->selectedDeviceOnline());
          d.insert(QStringLiteral("mqttConnected"), monitor_->mqttConnected());
          d.insert(QStringLiteral("status"), monitor_->selectedDeviceStatus());
          d.insert(QStringLiteral("errorText"),
                   monitor_->selectedDeviceErrorText());
          d.insert(QStringLiteral("stage"), monitor_->selectedPrintStage());
          d.insert(QStringLiteral("progress"),
                   monitor_->selectedDeviceProgress());
          d.insert(QStringLiteral("taskName"),
                   monitor_->selectedDeviceTaskName());
          d.insert(QStringLiteral("currentLayer"),
                   monitor_->selectedDeviceCurrentLayerNum());
          d.insert(QStringLiteral("totalLayer"),
                   monitor_->selectedDeviceTotalLayerNum());
          d.insert(QStringLiteral("remainingTime"),
                   monitor_->selectedDeviceRemainingTime());
          d.insert(QStringLiteral("nozzleTemp"),
                   monitor_->selectedDeviceTemperature());
          d.insert(QStringLiteral("nozzleTargetTemp"),
                   monitor_->selectedDeviceNozzleTargetTemp());
          d.insert(QStringLiteral("bedTemp"),
                   monitor_->selectedDeviceBedTemperature());
          d.insert(QStringLiteral("bedTargetTemp"),
                   monitor_->selectedDeviceBedTargetTemp());
          d.insert(QStringLiteral("chamberLightOn"),
                   monitor_->selectedDeviceChamberLightOn());
          d.insert(QStringLiteral("workLightOn"),
                   monitor_->selectedDeviceWorkLightOn());
          d.insert(QStringLiteral("cameraRecording"),
                   monitor_->selectedDeviceCameraRecording());
          d.insert(QStringLiteral("cameraTimelapse"),
                   monitor_->selectedDeviceCameraTimelapse());
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_device_light"),
        QStringLiteral("Control the printer's chamber light or work light "
                       "(on/off)."),
        objSchema({{QStringLiteral("which"),
                    prop(QStringLiteral("string"),
                         QStringLiteral("\"chamber\" or \"work\""))},
                   {QStringLiteral("on"), boolProp(QStringLiteral("On/off"))}},
                  {QStringLiteral("which"), QStringLiteral("on")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const bool on = args.value(QStringLiteral("on")).toBool(true);
          if (args.value(QStringLiteral("which")).toString() ==
              QStringLiteral("work"))
            monitor_->setWorkLight(on);
          else
            monitor_->setChamberLight(on);
          return AppToolResult::success({{QStringLiteral("set"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_print_speed_mode"),
        QStringLiteral("Set the print speed mode of the active print job "
                       "(1=silent, 2=standard, 3=sport, 4=ludicrous)."),
        objSchema({{QStringLiteral("mode"), intProp(QStringLiteral("1..4"))}},
                  {QStringLiteral("mode")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          monitor_->setPrintSpeedMode(
              args.value(QStringLiteral("mode")).toInt(2));
          return AppToolResult::success({{QStringLiteral("set"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("device_lan_control"),
        QStringLiteral("Direct LAN printer controls: home all axes, move one "
                       "axis by mm (axis \"x\"|\"y\"|\"z\"), set nozzle "
                       "target temperature, set fan speed percent."),
        objSchema({{QStringLiteral("action"),
                    prop(QStringLiteral("string"),
                         QStringLiteral("home | move | nozzle_temp | fan"))},
                   {QStringLiteral("axis"),
                    stringProp(QStringLiteral("x | y | z (move only)"))},
                   {QStringLiteral("value"),
                    numberProp(QStringLiteral("mm / celsius / percent"))}},
                  {QStringLiteral("action")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const QString action =
              args.value(QStringLiteral("action")).toString();
          if (action == QStringLiteral("home")) {
            monitor_->homeLanAxes();
          } else if (action == QStringLiteral("move")) {
            monitor_->moveLanAxis(
                args.value(QStringLiteral("axis")).toString(),
                args.value(QStringLiteral("value")).toInt());
          } else if (action == QStringLiteral("nozzle_temp")) {
            monitor_->setNozzleTemp(
                args.value(QStringLiteral("value")).toInt());
          } else if (action == QStringLiteral("fan")) {
            monitor_->setLanFanSpeed(
                args.value(QStringLiteral("value")).toInt());
          } else {
            return AppToolResult::failure(
                QStringLiteral("action must be home|move|nozzle_temp|fan"));
          }
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("send_print"),
        QStringLiteral("Send a sliced G-code file to the selected printer "
                       "and start printing it."),
        objSchema({{QStringLiteral("gcodePath"),
                    stringProp(QStringLiteral("Local .gcode file path"))}},
                  {QStringLiteral("gcodePath")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          const int idx = monitor_->selectedDeviceIndex();
          if (idx < 0)
            return AppToolResult::failure(
                QStringLiteral("no device selected; use select_device"));
          monitor_->startPrint(
              idx, args.value(QStringLiteral("gcodePath")).toString());
          QJsonObject d;
          d.insert(QStringLiteral("requested"), true);
          d.insert(QStringLiteral("device"), monitor_->selectedDeviceName());
          d.insert(QStringLiteral("poll"),
                   QStringLiteral("get_device_status"));
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("print_control"),
        QStringLiteral("Control the active print job: action=pause|resume|"
                       "stop (stop cancels the print — destructive)."),
        objSchema({{QStringLiteral("action"),
                    prop(QStringLiteral("string"),
                         QStringLiteral("pause | resume | stop"))}},
                  {QStringLiteral("action")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString action =
            args.value(QStringLiteral("action")).toString();
        const int idx = monitor_->selectedDeviceIndex();
        if (idx < 0)
          return AppToolResult::failure(
              QStringLiteral("no device selected; use select_device"));
        if (action == QStringLiteral("pause"))
          monitor_->pausePrint(idx);
        else if (action == QStringLiteral("resume"))
          monitor_->resumePrint(idx);
        else if (action == QStringLiteral("stop"))
          monitor_->stopPrint(idx);
        else
          return AppToolResult::failure(
              QStringLiteral("action must be pause|resume|stop"));
        return AppToolResult::success({{QStringLiteral("requested"), true}});
      }});

    tools_.push_back(AppTool{
        QStringLiteral("get_device_files"),
        QStringLiteral("Request the printer's storage file list (async; the "
                       "result arrives through the device file model). "
                       "Returns the storage layout right away when cached."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          monitor_->requestDeviceFiles();
          QJsonObject d;
          d.insert(QStringLiteral("requested"), true);
          d.insert(QStringLiteral("storages"),
                   QJsonArray::fromVariantList(
                       monitor_->selectedDeviceStorages()));
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("print_device_file"),
        QStringLiteral("Start printing a file already stored on the "
                       "printer."),
        objSchema({{QStringLiteral("fileName"),
                    stringProp(QStringLiteral("File name on the device"))}},
                  {QStringLiteral("fileName")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          monitor_->printDeviceFile(
              args.value(QStringLiteral("fileName")).toString());
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"),
                QStringLiteral("get_device_status")}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("delete_device_file"),
        QStringLiteral("Delete a file stored on the printer."),
        objSchema({{QStringLiteral("fileName"),
                    stringProp(QStringLiteral("File name on the device"))}},
                  {QStringLiteral("fileName")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          monitor_->deleteDeviceFile(
              args.value(QStringLiteral("fileName")).toString());
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("camera_control"),
        QStringLiteral("Control the printer camera: start|stop stream, "
                       "toggle recording or timelapse, take a screenshot."),
        objSchema({{QStringLiteral("action"),
                    prop(QStringLiteral("string"),
                         QStringLiteral("start | stop | record | timelapse "
                                        "| screenshot"))}},
                  {QStringLiteral("action")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const QString action =
              args.value(QStringLiteral("action")).toString();
          if (action == QStringLiteral("start"))
            monitor_->startCameraStream();
          else if (action == QStringLiteral("stop"))
            monitor_->stopCameraStream();
          else if (action == QStringLiteral("record"))
            monitor_->toggleCameraRecording();
          else if (action == QStringLiteral("timelapse"))
            monitor_->toggleCameraTimelapse();
          else if (action == QStringLiteral("screenshot"))
            monitor_->takeCameraScreenshot();
          else
            return AppToolResult::failure(
                QStringLiteral("action must be start|stop|record|timelapse|"
                               "screenshot"));
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("ams_set_active_slot"),
        QStringLiteral("Activate one AMS slot (material tray) on the "
                       "selected printer."),
        objSchema({{QStringLiteral("slotIndex"), intProp(QStringLiteral("AMS slot index"))}},
                  {QStringLiteral("slotIndex")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          monitor_->setActiveAmsSlot(
              args.value(QStringLiteral("slotIndex")).toInt(0));
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});
  }
}

void AppToolRegistry::registerCalibrationTools() {
  if (calibration_) {
    tools_.push_back(AppTool{
        QStringLiteral("get_calibration_items"),
        QStringLiteral("List calibration items with id, name, description, "
                       "category and startability."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonArray items;
          for (int i = 0; i < calibration_->calibItemCount(); ++i) {
            QJsonObject it;
            it.insert(QStringLiteral("id"), calibration_->calibItemId(i));
            it.insert(QStringLiteral("name"), calibration_->calibItemName(i));
            it.insert(QStringLiteral("description"),
                     calibration_->calibItemDesc(i));
            it.insert(QStringLiteral("category"),
                     calibration_->calibItemCategory(i));
            it.insert(QStringLiteral("startable"),
                      calibration_->calibItemStartable(i));
            if (!calibration_->calibItemStartable(i))
              it.insert(QStringLiteral("unavailableReason"),
                        calibration_->calibItemUnavailableReason(i));
            items.append(it);
          }
          return AppToolResult::success({{QStringLiteral("items"), items}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("select_calibration_item"),
        QStringLiteral("Select a calibration item by id (from "
                       "get_calibration_items) on the calibration page."),
        objSchema({{QStringLiteral("id"), stringProp(QStringLiteral("Calibration item id"))}},
                  {QStringLiteral("id")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          if (!calibration_->selectItemById(
                  args.value(QStringLiteral("id")).toString()))
            return AppToolResult::failure(
                QStringLiteral("selectItemById failed"));
          return AppToolResult::success({{QStringLiteral("selected"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("start_calibration"),
        QStringLiteral("Start the fine calibration flow for the selected "
                       "calibration item (async)."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          calibration_->startFineCalibration();
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("get_calibration_history"),
        QStringLiteral("List saved calibration history entries (name, "
                       "filament). Use index for load/delete."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonArray entries;
          for (int i = 0; i < calibration_->historyCount(); ++i) {
            QJsonObject e;
            e.insert(QStringLiteral("index"), i);
            e.insert(QStringLiteral("name"), calibration_->historyName(i));
            e.insert(QStringLiteral("filament"),
                     calibration_->historyFilamentName(i));
            entries.append(e);
          }
          return AppToolResult::success({{QStringLiteral("entries"), entries}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("load_calibration_entry"),
        QStringLiteral("Load one calibration history entry into the current "
                       "parameter fields."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("History entry index"))}},
                  {QStringLiteral("index")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const int index = args.value(QStringLiteral("index")).toInt(-1);
          if (index < 0 || !calibration_->loadHistoryEntry(index))
            return AppToolResult::failure(QStringLiteral("loadHistoryEntry failed"));
          return AppToolResult::success({{QStringLiteral("loaded"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("delete_calibration_entry"),
        QStringLiteral("Delete one calibration history entry."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("History entry index"))}},
                  {QStringLiteral("index")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          const int index = args.value(QStringLiteral("index")).toInt(-1);
          if (index < 0 || !calibration_->deleteHistoryEntry(index))
            return AppToolResult::failure(QStringLiteral("deleteHistoryEntry failed"));
          return AppToolResult::success({{QStringLiteral("deleted"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("save_calibration_result"),
        QStringLiteral("Save the current calibration result (K value / flow "
                       "rate) to history."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          if (!calibration_->saveCalibrationResult())
            return AppToolResult::failure(QStringLiteral("saveCalibrationResult failed"));
          return AppToolResult::success({{QStringLiteral("saved"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("save_calibration_to_preset"),
        QStringLiteral("Save the current calibration result into the "
                       "filament preset."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          if (!calibration_->saveCalibrationResultToPreset())
            return AppToolResult::failure(
                QStringLiteral("saveCalibrationResultToPreset failed"));
          return AppToolResult::success({{QStringLiteral("saved"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_calibration_params"),
        QStringLiteral("Set calibration parameter fields: kValue, flowRate, "
                       "nValue (floats)."),
        objSchema({{QStringLiteral("kValue"), numberProp(QStringLiteral("K value"))},
                   {QStringLiteral("flowRate"), numberProp(QStringLiteral("Flow ratio"))},
                   {QStringLiteral("nValue"), numberProp(QStringLiteral("Nozzle N value"))}},
                  {}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          if (args.contains(QStringLiteral("kValue")))
            calibration_->setCurrentKValue(static_cast<float>(
                args.value(QStringLiteral("kValue")).toDouble()));
          if (args.contains(QStringLiteral("flowRate")))
            calibration_->setCurrentFlowRate(static_cast<float>(
                args.value(QStringLiteral("flowRate")).toDouble()));
          if (args.contains(QStringLiteral("nValue")))
            calibration_->setCurrentNValue(static_cast<float>(
                args.value(QStringLiteral("nValue")).toDouble()));
          return AppToolResult::success({{QStringLiteral("set"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("reset_calibration_params"),
        QStringLiteral("Reset calibration-derived parameters back to "
                       "defaults."),
        objSchema({}), true,
        [this](const QJsonObject &) -> AppToolResult {
          calibration_->resetParameters();
          return AppToolResult::success({{QStringLiteral("reset"), true}});
        }});
  }
}

namespace {

// The public surface is deliberately smaller than the settings dialog.
// A missing default marks a read-only value. Never reflect a caller's bytes,
// including embedded NULs, against an instance or a dynamic meta-object.
struct Preference {
  const char *name;
  QVariant defaultValue;
  double minimum = 0;
  double maximum = 1;

  QMetaProperty property() const {
    const auto &meta = SettingsViewModel::staticMetaObject;
    return meta.property(meta.indexOfProperty(name));
  }

  QVariant parse(const QJsonValue &input) const {
    if (!defaultValue.isValid())
      return {};
    const auto type = defaultValue.typeId();
    if (type == QMetaType::Bool) {
      if (input.isBool())
        return input.toBool();
      const auto text = input.toString();
      if (text == QLatin1String("true") || text == QLatin1String("false"))
        return text == QLatin1String("true");
      return {};
    }
    // The model schema uses strings for compatibility with strict providers.
    // Also accept native JSON numbers without QVariant's lossy coercions.
    bool valid = input.isDouble();
    const double number = input.isString() ? input.toString().toDouble(&valid) : input.toDouble();
    if (!valid || !qIsFinite(number) || number < minimum || number > maximum)
      return {};
    if (type == QMetaType::Int)
      return int(number) == number ? QVariant(int(number)) : QVariant();
    return number;
  }
};

const Preference preferences[] = {
    {"language", {}}, {"themeIndex", 1}, {"fontSize", 12, 10, 16},
    {"uiScaleIndex", 0, 0, 4}, {"languageIndex", 0, 0, 5},
    {"showHomePage", true}, {"defaultPage", 1}, {"units", 0},
    // The backup timer consumes a positive signed millisecond interval.
    {"autoSave", true}, {"autoSaveInterval", 10, 1, std::numeric_limits<int>::max() / 60000},
    {"undoLimit", 100, 1, 200}, {"defaultNozzleIndex", 1, 0, 3},
    {"defaultBedShape", 0}, {"cameraOrbitMultiplier", 1.0, 0.05, 2.0},
    {"leftMouseDragAction", 2, 0, 2}, {"middleMouseDragAction", 1, 0, 2},
    {"rightMouseDragAction", 1, 0, 2}, {"cameraNavStyle", 0},
    {"zoomToMouse", true}, {"freeCamera", false}, {"reverseZoom", false},
    {"show3DNavigator", true}, {"previewDimPreviousLayers", false},
    {"notificationsEnabled", true}, {"hintsEnabled", true},
    {"autoDismissSec", 5, 3, 15}, {"showProgressNotifications", true},
    {"stepMeshDialogEnabled", true}, {"stepLinearDeflection", 0.003, 0.001, 0.1},
    {"stepAngleDeflection", 0.5, 0.01, 1.0}, {"stepSplitCompound", false}};

const Preference *preferenceFor(const QString &name) {
  for (const auto &entry : preferences)
    if (name == QLatin1String(entry.name))
      return &entry;
  return nullptr;
}

QJsonObject preferenceInput(const QJsonObject &args, bool write) {
  const auto name = args.value(QStringLiteral("name")).toString();
  const auto *entry = preferenceFor(name);
  if (!entry || args.size() != (write ? 2 : 1))
    return {};
  QJsonObject allowed{{QStringLiteral("name"), name}};
  if (write) {
    const auto typed = entry->parse(args.value(QStringLiteral("value")));
    if (!typed.isValid())
      return {};
    allowed.insert(QStringLiteral("value"), QJsonValue::fromVariant(typed));
  }
  return allowed;
}

} // namespace

QJsonObject AppToolRegistry::publicInput(const QString &name, const QJsonObject &args) {
  // Legacy prefixed names are display aliases, not executable registry keys.
  if (name.startsWith(QLatin1String("mcp__owzx__")))
    return {};
  if (name == QLatin1String("get_preference") || name == QLatin1String("set_preference"))
    return preferenceInput(args, name == QLatin1String("set_preference"));
  if (name == QLatin1String("reset_preferences") || name == QLatin1String("cloud_login")
      || name == QLatin1String("bind_cloud_device") || name == QLatin1String("add_device_manual"))
    return {};
  return args;
}

void AppToolRegistry::registerPreferenceTools() {
  if (!settings_)
    return;

  const QPointer<SettingsViewModel> settings(settings_);
  for (const bool write : {false, true}) {
    QStringList names;
    for (const auto &entry : preferences) {
      if (!write || entry.defaultValue.isValid())
        names.append(QString::fromLatin1(entry.name));
    }
    QJsonObject properties{{QStringLiteral("name"), enumProp(QStringLiteral("Preference"), names)}};
    QJsonArray required{QStringLiteral("name")};
    if (write) {
      properties.insert(QStringLiteral("value"), stringProp(
          QStringLiteral("Boolean (true or false), integer or decimal as text")));
      required.append(QStringLiteral("value"));
    }
    auto schema = objSchema(properties, required);
    schema.insert(QStringLiteral("additionalProperties"), false);
    tools_.push_back(AppTool{
        write ? QStringLiteral("set_preference") : QStringLiteral("get_preference"),
        write ? QStringLiteral("Change one allowed local preference in the live settings draft.")
              : QStringLiteral("Read one allowed local preference."),
        schema, false,
        [settings, write](const QJsonObject &args) -> AppToolResult {
          const auto input = preferenceInput(args, write);
          const auto name = input.value(QStringLiteral("name")).toString();
          const auto *entry = preferenceFor(name);
          if (!settings || !entry)
            return AppToolResult::failure(QStringLiteral("Preference or value not allowed"));
          const auto property = entry->property();
          if (!property.isReadable() || (write && (!property.isWritable()
              || property.typeId() != entry->defaultValue.typeId()
              || !property.write(settings, input.value(QStringLiteral("value")).toVariant()))))
            return AppToolResult::failure(QStringLiteral("Preference unavailable"));
          if (!settings)
            return AppToolResult::failure(QStringLiteral("Preference unavailable"));
          return AppToolResult::success({{QStringLiteral("name"), name},
                                        {QStringLiteral("value"), QJsonValue::fromVariant(property.read(settings))}});
        }});
  }

  auto resetSchema = objSchema({});
  resetSchema.insert(QStringLiteral("additionalProperties"), false);
  tools_.push_back(AppTool{
      QStringLiteral("reset_preferences"),
      QStringLiteral("Reset only preferences listed by set_preference to factory defaults."),
      resetSchema, true,
      [settings](const QJsonObject &args) -> AppToolResult {
        if (!args.isEmpty())
          return AppToolResult::failure(QStringLiteral("Unexpected arguments"));
        // The full UI reset also changes AI endpoints, logging and backends.
        for (const auto &entry : preferences)
          if (entry.defaultValue.isValid() && (!settings || !entry.property().write(settings, entry.defaultValue)))
            return AppToolResult::failure(QStringLiteral("Preference unavailable"));
        return AppToolResult::success({{QStringLiteral("reset"), true}});
      }});
}

void AppToolRegistry::registerCloudTools() {
  if (home_) {
    tools_.push_back(AppTool{
        QStringLiteral("get_cloud_state"),
        QStringLiteral("Read the Creality Cloud account state: logged in "
                       "user, bound devices, last preset sync."),
        objSchema({}),
        false,
        [this](const QJsonObject &) -> AppToolResult {
          QJsonObject d;
          d.insert(QStringLiteral("loggedIn"), home_->cloudLoggedIn());
          d.insert(QStringLiteral("user"), home_->cloudUserName());
          d.insert(QStringLiteral("email"), home_->cloudUserEmail());
          d.insert(QStringLiteral("syncing"), home_->cloudSyncing());
          d.insert(QStringLiteral("lastSyncTime"),
                   home_->cloudLastSyncTime());
          QJsonArray devices;
          for (int i = 0; i < home_->cloudBoundDeviceCount(); ++i)
            devices.append(QJsonValue::fromVariant(
                home_->cloudBoundDeviceAt(i)));
          d.insert(QStringLiteral("boundDevices"), devices);
          return AppToolResult::success(d);
        }});

    tools_.push_back(AppTool{
        QStringLiteral("cloud_login"),
        QStringLiteral("Log into Creality Cloud (async; poll "
                       "get_cloud_state)."),
        objSchema({{QStringLiteral("user"), stringProp(QStringLiteral("Account name"))},
                   {QStringLiteral("password"),
                    stringProp(QStringLiteral("Password"))}},
                  {QStringLiteral("user"), QStringLiteral("password")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          home_->cloudLogin(args.value(QStringLiteral("user")).toString(),
                            args.value(QStringLiteral("password"))
                                .toString());
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"), QStringLiteral("get_cloud_state")}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("cloud_logout"),
        QStringLiteral("Log out of Creality Cloud."),
        objSchema({}), true,
        [this](const QJsonObject &) -> AppToolResult {
          home_->cloudLogout();
          return AppToolResult::success({{QStringLiteral("done"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("bind_cloud_device"),
        QStringLiteral("Bind a printer to the cloud account by name and "
                       "pin code."),
        objSchema({{QStringLiteral("name"), stringProp(QStringLiteral("Device name"))},
                   {QStringLiteral("pin"), stringProp(QStringLiteral("Binding pin code"))}},
                  {QStringLiteral("name"), QStringLiteral("pin")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          home_->cloudBindDevice(
              args.value(QStringLiteral("name")).toString(),
              args.value(QStringLiteral("pin")).toString());
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"), QStringLiteral("get_cloud_state")}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("unbind_cloud_device"),
        QStringLiteral("Unbind one cloud device by index."),
        objSchema({{QStringLiteral("index"), intProp(QStringLiteral("Bound device index"))}},
                  {QStringLiteral("index")}),
        true,
        [this](const QJsonObject &args) -> AppToolResult {
          home_->cloudUnbindDevice(
              args.value(QStringLiteral("index")).toInt(-1));
          return AppToolResult::success({{QStringLiteral("requested"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("sync_cloud_presets"),
        QStringLiteral("Sync presets from Creality Cloud (async)."),
        objSchema({}), false,
        [this](const QJsonObject &) -> AppToolResult {
          home_->cloudSyncPresets();
          return AppToolResult::success(
              {{QStringLiteral("requested"), true},
               {QStringLiteral("poll"), QStringLiteral("get_cloud_state")}});
        }});
  }
}

}  // namespace OWzx
