// AppToolRegistry implementation — OWzx-only AI control surface.
// See AppToolRegistry.h for the design contract. Every tool below wraps an
// existing ViewModel/Service API; nothing here re-implements business logic.

#include "AppToolRegistry.h"

#include <QFileInfo>
#include <QMetaObject>
#include <QMetaProperty>
#include <QVector3D>

#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/util/LocalPath.h"
#include "core/util/PrintableArea.h" // owzx::flatPointCoordsString (XxY preset 
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/model/ConfigOptionModel.h"

namespace OWzx {
namespace {

// ── JSON Schema helpers (MCP-compatible "object" schemas) ──────────────────
QJsonObject objSchema(QJsonObject props, QJsonArray required = {}) {
  QJsonObject s;
  s.insert(QStringLiteral("type"), QStringLiteral("object"));
  s.insert(QStringLiteral("properties"), props);
  if (!required.isEmpty())
    s.insert(QStringLiteral("required"), required);
  return s;
}

QJsonObject prop(const QString &type, const QString &description) {
  QJsonObject p;
  p.insert(QStringLiteral("type"), type);
  p.insert(QStringLiteral("description"), description);
  return p;
}

QJsonObject numberProp(const QString &description) {
  return prop(QStringLiteral("number"), description);
}

QJsonObject intProp(const QString &description) {
  return prop(QStringLiteral("integer"), description);
}

QJsonObject stringProp(const QString &description) {
  return prop(QStringLiteral("string"), description);
}

QJsonObject enumProp(const QString &description, const QStringList &values) {
  QJsonObject p = prop(QStringLiteral("string"), description);
  QJsonArray arr;
  for (const QString &v : values)
    arr.append(v);
  p.insert(QStringLiteral("enum"), arr);
  return p;
}

QJsonObject boolProp(const QString &description) {
  return prop(QStringLiteral("boolean"), description);
}

QJsonObject dictProp(const QString &description) {
  QJsonObject p = prop(QStringLiteral("object"), description);
  p.insert(QStringLiteral("properties"), QJsonObject{});
  return p;
}

QJsonObject vec3Prop(const QString &description) {
  QJsonObject xyz;
  xyz.insert(QStringLiteral("x"), numberProp(QStringLiteral("X component")));
  xyz.insert(QStringLiteral("y"), numberProp(QStringLiteral("Y component")));
  xyz.insert(QStringLiteral("z"), numberProp(QStringLiteral("Z component")));
  QJsonObject p = prop(QStringLiteral("object"), description);
  p.insert(QStringLiteral("properties"), xyz);
  return p;
}

QString sliceStateName(SliceService::State state) {
  switch (state) {
    case SliceService::State::Idle: return QStringLiteral("idle");
    case SliceService::State::Slicing: return QStringLiteral("slicing");
    case SliceService::State::Exporting: return QStringLiteral("exporting");
    case SliceService::State::Completed: return QStringLiteral("completed");
    case SliceService::State::Cancelled: return QStringLiteral("cancelled");
    case SliceService::State::Error: return QStringLiteral("error");
  }
  return QStringLiteral("unknown");
}

QJsonObject vec3ToJson(const QVector3D &v) {
  QJsonObject o;
  o.insert(QStringLiteral("x"), v.x());
  o.insert(QStringLiteral("y"), v.y());
  o.insert(QStringLiteral("z"), v.z());
  return o;
}

QJsonArray intListToJson(const QList<int> &list) {
  QJsonArray a;
  for (int v : list) a.append(v);
  return a;
}

QString normalizePrintableArea(const QVariant &value) {
  // Preset points serialize as "0x0,300x0,..." (QVariantList or flat string)
  // while arrangeObjects consumes flat coordinate pairs separated by commas
  // — shared normalization in core/util/PrintableArea.h.
  return owzx::flatPointCoordsString(value);
}

}  // namespace

AppToolRegistry::AppToolRegistry(ProjectService *project, SliceService *slice,
                                 ConfigViewModel *config, EditorViewModel *editor,
                                 AppToolUiProvider *ui,
                                 MonitorViewModel *monitor,
                                 PreviewViewModel *preview,
                                 SettingsViewModel *settings,
                                 ProjectViewModel *projectVm,
                                 CalibrationViewModel *calibration,
                                 HomeViewModel *home,
                                 AmsMaterialsViewModel *ams,
                                 CadParametricService *cad)
    : project_(project), slice_(slice), config_(config), editor_(editor), ui_(ui),
      monitor_(monitor), preview_(preview), settings_(settings),
      projectVm_(projectVm), calibration_(calibration), home_(home), ams_(ams),
      cad_(cad) {
  buildTools();
}

QJsonArray AppToolRegistry::toolDefinitions() const {
  QJsonArray defs;
  for (const AppTool &tool : tools_) {
    QJsonObject d;
    d.insert(QStringLiteral("name"), tool.name);
    d.insert(QStringLiteral("description"), tool.description);
    d.insert(QStringLiteral("inputSchema"), tool.inputSchema);
    // MCP-standard annotations: the sidecar auto-allows read-only tools and
    // only routes destructive ones to the user confirmation card.
    QJsonObject annotations;
    annotations.insert(QStringLiteral("readOnlyHint"), !tool.destructive);
    annotations.insert(QStringLiteral("destructiveHint"), tool.destructive);
    d.insert(QStringLiteral("annotations"), annotations);
    defs.append(d);
  }
  return defs;
}

AppToolResult AppToolRegistry::execute(const QString &name, const QJsonObject &args) {
  for (const AppTool &tool : tools_) {
    if (tool.name == name)
      return tool.execute(args);
  }
  return AppToolResult::failure(
      QStringLiteral("Unknown tool: %1").arg(name));
}

bool AppToolRegistry::hasTool(const QString &name) const {
  for (const AppTool &tool : tools_) {
    if (tool.name == name)
      return true;
  }
  return false;
}

void AppToolRegistry::buildTools() {
  // ── Query tools ───────────────────────────────────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("get_app_state"),
      QStringLiteral("Overall application state: project name, source file, "
                     "object/plate counts, current plate, current UI page and "
                     "slice state. Call this first in a new conversation."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject st;
        st.insert(QStringLiteral("projectName"), project_->projectName());
        st.insert(QStringLiteral("sourceFile"), project_->sourceFilePath());
        st.insert(QStringLiteral("objectCount"), project_->modelCount());
        st.insert(QStringLiteral("plateCount"), project_->plateCount());
        st.insert(QStringLiteral("currentPlateIndex"), project_->currentPlateIndex());
        st.insert(QStringLiteral("selectedObjectIndex"), editor_->selectedObjectIndex());
        if (ui_)
          st.insert(QStringLiteral("currentPage"), ui_->currentPage());
        QJsonObject slice;
        slice.insert(QStringLiteral("state"),
                     sliceStateName(slice_->sliceState()));
        slice.insert(QStringLiteral("progressPercent"), slice_->progress());
        slice.insert(QStringLiteral("busy"), slice_->slicing());
        slice.insert(QStringLiteral("statusLabel"), slice_->statusLabel());
        st.insert(QStringLiteral("slice"), slice);
        return AppToolResult::success(st);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_scene"),
      QStringLiteral("All model objects in the scene with transforms "
                     "(position mm, rotation degrees, scale), printable/visible "
                     "flags, volume and instance counts, and owning plate."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        const QStringList names = project_->objectNames();
        const int count = project_->modelCount();
        QJsonArray objects;
        for (int i = 0; i < count && i < names.size(); ++i) {
          QJsonObject o;
          o.insert(QStringLiteral("index"), i);
          o.insert(QStringLiteral("name"), names.at(i));
          o.insert(QStringLiteral("position"), vec3ToJson(project_->objectPosition(i)));
          o.insert(QStringLiteral("rotationDeg"), vec3ToJson(project_->objectRotation(i)));
          o.insert(QStringLiteral("scale"), vec3ToJson(project_->objectScale(i)));
          o.insert(QStringLiteral("printable"), project_->objectPrintable(i));
          o.insert(QStringLiteral("visible"), project_->objectVisible(i));
          o.insert(QStringLiteral("instanceCount"), project_->objectInstanceCount(i));
          o.insert(QStringLiteral("volumeCount"), project_->objectVolumeCount(i));
          o.insert(QStringLiteral("plateIndex"), project_->plateIndexForObject(i));
          objects.append(o);
        }
        QJsonObject d;
        d.insert(QStringLiteral("objects"), objects);
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_plate_info"),
      QStringLiteral("Per-plate info: name, member object indices, locked, "
                     "printable, sliced flag and estimated time when sliced."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        const QStringList names = project_->plateNames();
        const int count = project_->plateCount();
        const QVariantList stale = editor_->stalePlateIndices();
        QJsonArray plates;
        for (int i = 0; i < count; ++i) {
          QJsonObject p;
          p.insert(QStringLiteral("index"), i);
          p.insert(QStringLiteral("name"), i < names.size() ? names.at(i) : QString());
          p.insert(QStringLiteral("objectIndices"),
                   intListToJson(project_->plateObjectIndices(i)));
          p.insert(QStringLiteral("locked"), project_->isPlateLocked(i));
          p.insert(QStringLiteral("printable"), project_->isPlatePrintable(i));
          p.insert(QStringLiteral("readyForSlice"),
                   project_->isPlateReadyForSlice(i));
          const bool sliced = slice_->hasPlateResult(i);
          p.insert(QStringLiteral("sliced"), sliced);
          if (sliced)
            p.insert(QStringLiteral("estimatedTime"), slice_->plateEstimatedTime(i));
          p.insert(QStringLiteral("staleResult"), stale.contains(i));
          plates.append(p);
        }
        QJsonObject d;
        d.insert(QStringLiteral("plates"), plates);
        d.insert(QStringLiteral("currentPlateIndex"), project_->currentPlateIndex());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_slice_status"),
      QStringLiteral("Slice job status: state, progress percent, status label "
                     "and per-plate results (estimated time / weight / layers). "
                     "Poll this after slice_plate or slice_all_plates."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject st;
        st.insert(QStringLiteral("state"), sliceStateName(slice_->sliceState()));
        st.insert(QStringLiteral("progressPercent"), slice_->progress());
        st.insert(QStringLiteral("busy"), slice_->slicing());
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

  tools_.push_back(AppTool{
      QStringLiteral("get_object_info"),
      QStringLiteral("Mesh statistics and volume list for one object: triangle "
                     "count, volume mm3, open edges, per-volume names/types."),
      objSchema(
          {{QStringLiteral("index"), intProp(QStringLiteral("Object index (see get_scene)"))}},
          {QStringLiteral("index")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int index = args.value(QStringLiteral("index")).toInt(-1);
        if (index < 0 || index >= project_->modelCount())
          return AppToolResult::failure(
              QStringLiteral("Object index %1 out of range (0..%2)")
                  .arg(index).arg(project_->modelCount() - 1));
        const QStringList names = project_->objectNames();
        QJsonObject o;
        o.insert(QStringLiteral("index"), index);
        if (index < names.size())
          o.insert(QStringLiteral("name"), names.at(index));
        o.insert(QStringLiteral("instanceCount"), project_->objectInstanceCount(index));
        o.insert(QStringLiteral("triangleCount"), project_->objectTriangleCount(index));
        o.insert(QStringLiteral("volumeMm3"), project_->objectVolume(index));
        o.insert(QStringLiteral("openEdges"), project_->objectOpenEdges(index));
        o.insert(QStringLiteral("repairedErrors"), project_->objectRepairedErrors(index));
        QJsonArray volumes;
        const int volumeCount = project_->objectVolumeCount(index);
        for (int vi = 0; vi < volumeCount; ++vi) {
          QJsonObject v;
          v.insert(QStringLiteral("index"), vi);
          v.insert(QStringLiteral("name"), project_->objectVolumeName(index, vi));
          v.insert(QStringLiteral("type"), project_->objectVolumeTypeLabel(index, vi));
          volumes.append(v);
        }
        o.insert(QStringLiteral("volumes"), volumes);
        return AppToolResult::success(o);
      }});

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

  // ── Scene actions ─────────────────────────────────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("load_model"),
      QStringLiteral("Import one model file (STL/OBJ/3MF/STEP) onto a plate. "
                     "Returns the new object count."),
      objSchema(
          {{QStringLiteral("path"), stringProp(QStringLiteral("Absolute path to the model file"))},
           {QStringLiteral("plateIndex"), intProp(QStringLiteral("Target plate (default: current)"))}},
          {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString path = args.value(QStringLiteral("path")).toString();
        if (path.isEmpty() || !QFileInfo::exists(path))
          return AppToolResult::failure(
              QStringLiteral("Model file not found: %1").arg(path));
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(
            project_->currentPlateIndex());
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        // FIX5M: route through the VM import flow (undo snapshot + entry
        // rebuild + refreshMeshCacheAndFitHint + slice-result invalidation).
        // The previous raw service call + refreshAfterLoad left the VM's mesh
        // cache CLEARED (refreshAfterLoad clears; only the loadFinished /
        // VM-flow refresh refills it), so the imported model never reached
        // the viewport bindings.
        if (editor_->contextPlateIndex() != plate
            && !editor_->setCurrentPlateIndex(plate))
          return AppToolResult::failure(
              QStringLiteral("cannot switch to plate %1 (a slice may be running)")
                  .arg(plate));
        // Current-plate variant: the context-plate one rejects when no
        // context-menu target exists (fresh session contextPlateIndex -1).
        if (!editor_->addFilesToCurrentPlate({path}))
          return AppToolResult::failure(
              QStringLiteral("Import failed: %1").arg(path));
        QJsonObject d;
        d.insert(QStringLiteral("loaded"), true);
        d.insert(QStringLiteral("plateIndex"), plate);
        d.insert(QStringLiteral("objectCountAfter"), project_->modelCount());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("delete_object"),
      QStringLiteral("Delete one object from the project (undoable)."),
      objSchema(
          {{QStringLiteral("index"), intProp(QStringLiteral("Object index (see get_scene)"))}},
          {QStringLiteral("index")}),
      true,
      [this](const QJsonObject &args) -> AppToolResult {
        const int index = args.value(QStringLiteral("index")).toInt(-1);
        if (index < 0 || index >= project_->modelCount())
          return AppToolResult::failure(QStringLiteral("index out of range"));
        // Route through the VM flow so the delete gets a proper undo command,
        // entry rebuild and slice-result invalidation (same as the UI button).
        if (!editor_->selectSourceObject(index))
          return AppToolResult::failure(QStringLiteral("select failed"));
        const int countBefore = project_->modelCount();
        editor_->deleteSelectedObjects();
        if (project_->modelCount() != countBefore - 1)
          return AppToolResult::failure(QStringLiteral("deleteObject failed"));
        return AppToolResult::success();
      }});

  tools_.push_back(AppTool{
      QStringLiteral("duplicate_object"),
      QStringLiteral("Duplicate one object (undoable); returns the new "
                     "object's index (appended at the end)."),
      objSchema(
          {{QStringLiteral("index"), intProp(QStringLiteral("Object index to duplicate"))}},
          {QStringLiteral("index")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int index = args.value(QStringLiteral("index")).toInt(-1);
        if (!editor_->selectSourceObject(index))
          return AppToolResult::failure(QStringLiteral("index out of range"));
        const int countBefore = project_->modelCount();
        editor_->duplicateSelectedObjects();
        if (project_->modelCount() != countBefore + 1)
          return AppToolResult::failure(QStringLiteral("duplicate failed"));
        QJsonObject d;
        d.insert(QStringLiteral("newIndex"), project_->modelCount() - 1);
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_object_transform"),
      QStringLiteral("Set position (mm), rotation (degrees) and/or scale of one "
                     "object. Omitted axes keep their current values. Returns "
                     "the final transform."),
      objSchema(
          {{QStringLiteral("index"), intProp(QStringLiteral("Object index"))},
           {QStringLiteral("position"), vec3Prop(QStringLiteral("Bed position in mm"))},
           {QStringLiteral("rotationDeg"), vec3Prop(QStringLiteral("Rotation in degrees"))},
           {QStringLiteral("scale"), vec3Prop(QStringLiteral("Scale factors (1 = 100%)"))}},
          {QStringLiteral("index")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int index = args.value(QStringLiteral("index")).toInt(-1);
        if (index < 0 || index >= project_->modelCount())
          return AppToolResult::failure(QStringLiteral("index out of range"));

        auto applyVec = [this, index, &args](const char *key,
                                      bool (ProjectService::*setter)(int, float, float, float),
                                      QVector3D (ProjectService::*getter)(int) const) {
          const QJsonObject v = args.value(QLatin1String(key)).toObject();
          if (v.isEmpty())
            return;
          (project_->*setter)(index,
                              float(v.value(QStringLiteral("x")).toDouble()),
                              float(v.value(QStringLiteral("y")).toDouble()),
                              float(v.value(QStringLiteral("z")).toDouble()));
        };
        applyVec("position", &ProjectService::setObjectPosition,
                 &ProjectService::objectPosition);
        applyVec("rotationDeg", &ProjectService::setObjectRotation,
                 &ProjectService::objectRotation);
        applyVec("scale", &ProjectService::setObjectScale,
                 &ProjectService::objectScale);
        editor_->refreshAfterExternalSceneChange();

        QJsonObject d;
        d.insert(QStringLiteral("index"), index);
        d.insert(QStringLiteral("position"), vec3ToJson(project_->objectPosition(index)));
        d.insert(QStringLiteral("rotationDeg"), vec3ToJson(project_->objectRotation(index)));
        d.insert(QStringLiteral("scale"), vec3ToJson(project_->objectScale(index)));
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("arrange_objects"),
      QStringLiteral("Auto-arrange all objects on the plates with libnest2d "
                     "packing (optional spacing and rotation)."),
      objSchema({
          {QStringLiteral("spacingMm"), numberProp(QStringLiteral("Gap between objects in mm (default 10)"))},
          {QStringLiteral("allowRotation"), boolProp(QStringLiteral("Allow 90-degree rotations (default false)"))},
      }),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const float spacing = float(args.value(QStringLiteral("spacingMm")).toDouble(10.0));
        const bool rotation = args.value(QStringLiteral("allowRotation")).toBool(false);
        // Mirror EditorViewModel::arrangeAll(): arrange needs the real bed
        // shape from the printer preset. Without it the service falls back
        // to InfiniteBed, which returns false whenever the plate grid
        // assigns objects beyond bed 0 (observed live: "arrange failed").
        QString printableArea;
        if (config_)
          printableArea = normalizePrintableArea(
              config_->mergedConfigValues().value(QStringLiteral("printable_area")));
        if (!project_->arrangeObjects(spacing, rotation, /*alignY=*/false, printableArea))
          return AppToolResult::failure(QStringLiteral("arrange failed (all plates locked?)"));
        editor_->refreshAfterExternalSceneChange();
        return AppToolResult::success();
      }});

  tools_.push_back(AppTool{
      QStringLiteral("orient_objects"),
      QStringLiteral("Auto-orient all objects for best printability "
                     "(Slic3r::orientation::orient on every object)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        const int count = project_->modelCount();
        int oriented = 0;
        for (int i = 0; i < count; ++i) {
          if (project_->orientObject(i))
            ++oriented;
        }
        if (oriented == 0 && count > 0)
          return AppToolResult::failure(QStringLiteral("orient failed for all objects"));
        editor_->refreshAfterExternalSceneChange();
        QJsonObject d;
        d.insert(QStringLiteral("orientedCount"), oriented);
        return AppToolResult::success(d);
      }});

  // ── Plate actions (multi-plate operations) ────────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("select_plate"),
      QStringLiteral("Switch the current plate (drives the plate rail, object "
                     "list and viewport). Refused while a slice is running."),
      objSchema(
          {{QStringLiteral("plateIndex"), intProp(QStringLiteral("Plate to make current"))}},
          {QStringLiteral("plateIndex")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (cad_)
          cad_->ensureFinalGeometryActive();
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(-1);
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        if (!editor_->setCurrentPlateIndex(plate))
          return AppToolResult::failure(
              QStringLiteral("switch rejected (a slice may be running)"));
        QJsonObject d;
        d.insert(QStringLiteral("currentPlateIndex"), project_->currentPlateIndex());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("create_plate"),
      QStringLiteral("Append a new empty plate at the end of the plate list "
                     "(undoable). Returns the new plate's index."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->canAddPlate())
          return AppToolResult::failure(QStringLiteral("plate limit reached"));
        const int newIndex = project_->plateCount();
        if (!editor_->addPlate())
          return AppToolResult::failure(QStringLiteral("addPlate failed"));
        QJsonObject d;
        d.insert(QStringLiteral("plateIndex"), newIndex);
        d.insert(QStringLiteral("plateCountAfter"), project_->plateCount());
        d.insert(QStringLiteral("undoable"), true);
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("delete_plate"),
      QStringLiteral("Delete one plate and everything on it (undoable). The "
                     "last remaining plate cannot be deleted."),
      objSchema(
          {{QStringLiteral("plateIndex"), intProp(QStringLiteral("Plate to delete"))}},
          {QStringLiteral("plateIndex")}),
      true,
      [this](const QJsonObject &args) -> AppToolResult {
        if (cad_)
          cad_->ensureFinalGeometryActive();
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(-1);
        if (!editor_->canDeletePlate(plate))
          return AppToolResult::failure(
              QStringLiteral("cannot delete plate %1 (out of range or it is the "
                             "last plate)").arg(plate));
        if (!editor_->deletePlate(plate))
          return AppToolResult::failure(QStringLiteral("deletePlate failed"));
        QJsonObject d;
        d.insert(QStringLiteral("deleted"), true);
        d.insert(QStringLiteral("plateIndex"), plate);
        d.insert(QStringLiteral("plateCountAfter"), project_->plateCount());
        d.insert(QStringLiteral("currentPlateIndex"), project_->currentPlateIndex());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("move_objects_to_plate"),
      QStringLiteral("Move whole objects to another plate by object index "
                     "(regardless of which plate is current). World positions "
                     "are translated into the target plate's bed region so it "
                     "stays slice-ready. Not undoable — move back if needed."),
      objSchema(
          {{QStringLiteral("indices"),
            [] {
              QJsonObject items;
              items.insert(QStringLiteral("type"), QStringLiteral("integer"));
              QJsonObject p = prop(QStringLiteral("array"),
                                   QStringLiteral("Object indices to move (see get_scene)"));
              p.insert(QStringLiteral("items"), items);
              return p;
            }()},
           {QStringLiteral("plateIndex"), intProp(QStringLiteral("Target plate"))}},
          {QStringLiteral("indices"), QStringLiteral("plateIndex")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QJsonArray rawIndices = args.value(QStringLiteral("indices")).toArray();
        if (rawIndices.isEmpty())
          return AppToolResult::failure(QStringLiteral("indices must be a non-empty array"));
        QList<int> indices;
        for (const QJsonValue &v : rawIndices)
          indices.append(v.toInt(-1));
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(-1);
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        QList<int> beforePlates;
        for (int i : indices)
          beforePlates.append(project_->plateIndexForObject(i));
        if (!editor_->moveObjectsToPlate(indices, plate))
          return AppToolResult::failure(
              QStringLiteral("move rejected (an index is out of range)"));
        QJsonArray finalPlates;
        int movedCount = 0;
        for (int k = 0; k < indices.size(); ++k)
        {
          const int finalPlate = project_->plateIndexForObject(indices.at(k));
          finalPlates.append(QJsonObject{{QStringLiteral("index"), indices.at(k)},
                                         {QStringLiteral("plateIndex"), finalPlate}});
          if (beforePlates.at(k) != plate)
            ++movedCount;
        }
        QJsonObject d;
        d.insert(QStringLiteral("plateIndex"), plate);
        d.insert(QStringLiteral("movedCount"), movedCount);
        d.insert(QStringLiteral("objects"), finalPlates);
        return AppToolResult::success(d);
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
        if (cad_)
          cad_->ensureFinalGeometryActive();
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(
            project_->currentPlateIndex());
        if (plate < 0 || plate >= project_->plateCount())
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        if (!project_->isPlateReadyForSlice(plate))
          return AppToolResult::failure(
              QStringLiteral("Plate %1 is not ready (empty, outside printable "
                             "area or apply-invalid)").arg(plate));
        if (slice_->slicing())
          return AppToolResult::failure(QStringLiteral("a slice job is already running"));
        slice_->startSlicePlate(plate);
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
        if (slice_->slicing())
          return AppToolResult::failure(QStringLiteral("a slice job is already running"));
        editor_->requestSliceAll();
        return AppToolResult::success(
            QJsonObject{{QStringLiteral("started"), true},
                        {QStringLiteral("poll"), QStringLiteral("get_slice_status")}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("cancel_slice"),
      QStringLiteral("Cancel the in-flight slice or export job."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        slice_->cancelSlice();
        return AppToolResult::success();
      }});

  tools_.push_back(AppTool{
      QStringLiteral("export_gcode"),
      QStringLiteral("Export a sliced plate's G-code to a path (plate must "
                     "already be sliced — check get_slice_status)."),
      objSchema(
          {{QStringLiteral("path"), stringProp(QStringLiteral("Destination .gcode file path"))},
           {QStringLiteral("plateIndex"), intProp(QStringLiteral("Plate to export (default: last result plate)"))}},
          {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString path = args.value(QStringLiteral("path")).toString();
        if (path.isEmpty())
          return AppToolResult::failure(QStringLiteral("path is required"));
        const int plate = args.value(QStringLiteral("plateIndex")).toInt(
            slice_->resultPlateIndex());
        if (plate < 0 || !slice_->hasPlateResult(plate))
          return AppToolResult::failure(
              QStringLiteral("Plate %1 has no slice result; slice it first").arg(plate));
        if (!slice_->exportPlateGCodeToPath(plate, path))
          return AppToolResult::failure(QStringLiteral("export failed to start"));
        QJsonObject d;
        d.insert(QStringLiteral("started"), true);
        d.insert(QStringLiteral("plateIndex"), plate);
        d.insert(QStringLiteral("path"), path);
        return AppToolResult::success(d);
      }});

  // ── UI actions (visible application control) ──────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("switch_page"),
      QStringLiteral("Switch the visible UI page. Pages: 0 home, 1 prepare, "
                     "2 preview, 3 monitor (device), 8 preferences (name or "
                     "index accepted)."),
      objSchema(
          {{QStringLiteral("page"), prop(QStringLiteral("string"),
                                        QStringLiteral("Page name (home|prepare|monitor|preferences) or numeric index \"0\"-\"8\" as string"))}},
          {QStringLiteral("page")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!ui_)
          return AppToolResult::failure(QStringLiteral("UI control unavailable (headless)"));
        int page = -1;
        const QJsonValue v = args.value(QStringLiteral("page"));
        if (v.isString()) {
          const QString name = v.toString();
          if (name == QLatin1String("home")) page = 0;
          else if (name == QLatin1String("prepare")) page = 1;
          else if (name == QLatin1String("preview")) page = 2;
          else if (name == QLatin1String("monitor")) page = 3;
          else if (name == QLatin1String("preferences")) page = 8;
          else {
            bool numOk = false;
            const int asIndex = name.toInt(&numOk);
            if (numOk)
              page = asIndex;
            else
              return AppToolResult::failure(
                  QStringLiteral("Unknown page name '%1'").arg(name));
          }
        } else {
          page = v.toInt(-1);
        }
        if (!ui_->switchPage(page))
          return AppToolResult::failure(QStringLiteral("switchPage rejected"));
        QJsonObject d;
        d.insert(QStringLiteral("currentPage"), ui_->currentPage());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("select_object"),
      QStringLiteral("Select one object in the UI (drives gizmos, object list "
                     "and side panels). Use -1 to clear the selection."),
      objSchema(
          {{QStringLiteral("index"), intProp(QStringLiteral("Object index; -1 clears selection"))}},
          {QStringLiteral("index")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int index = args.value(QStringLiteral("index")).toInt(-2);
        if (index == -2)
          return AppToolResult::failure(QStringLiteral("index is required"));
        if (index >= project_->modelCount())
          return AppToolResult::failure(QStringLiteral("index out of range"));
        if (index >= 0 && !editor_->selectSourceObject(index))
          return AppToolResult::failure(QStringLiteral("selection rejected"));
        else if (index < 0)
          editor_->selectObject(-1);  // filtered-index -1 == nothing selected
        QJsonObject d;
        d.insert(QStringLiteral("selectedSourceIndex"),
                 editor_->selectedSourceObjectIndex());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("toggle_sidebar"),
      QStringLiteral("Collapse or expand the left settings sidebar."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!ui_)
          return AppToolResult::failure(QStringLiteral("UI control unavailable (headless)"));
        ui_->toggleSidebar();
        return AppToolResult::success();
      }});

  // ── Global actions ────────────────────────────────────────────────────────
  tools_.push_back(AppTool{
      QStringLiteral("undo"), QStringLiteral("Undo the last action."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->undo();
        return AppToolResult::success();
      }});

  tools_.push_back(AppTool{
      QStringLiteral("redo"), QStringLiteral("Redo the last undone action."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->redo();
        return AppToolResult::success();
      }});

  tools_.push_back(AppTool{
      QStringLiteral("save_project"),
      QStringLiteral("Save the project as .3mf. Without a path, reuses the "
                     "current project path (fails if never saved)."),
      objSchema({
          {QStringLiteral("path"), stringProp(QStringLiteral("Destination .3mf path (optional)"))},
      }),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        QString path = OWzx::urlToLocalPath(args.value(QStringLiteral("path")).toString());
        if (path.isEmpty())
          path = projectVm_ ? projectVm_->currentProjectPath() : project_->currentProjectPath();
        if (path.isEmpty())
          return AppToolResult::failure(
              QStringLiteral("No path given and the project has never been saved"));
        if (!project_->saveProjectAs(path))
          return AppToolResult::failure(QStringLiteral("save failed"));
        if (projectVm_)
          projectVm_->saveProjectAs(path);
        QJsonObject d;
        d.insert(QStringLiteral("saved"), true);
        d.insert(QStringLiteral("path"), path);
        return AppToolResult::success(d);
      }});

  // ── WYSIWYG P1: mesh editing & object operations ─────────────────────────
  // Thin bridges over EditorViewModel editing actions so the agent can do
  // everything the viewport context menu offers. All mutating calls go
  // through the EditorViewModel so undo snapshots / UI stay in sync.

  tools_.push_back(AppTool{
      QStringLiteral("get_selection"),
      QStringLiteral("Inspect the current selection: selected object index and "
                     "name, context-menu target (object/volume/instance/plate "
                     "indices the right-click menu would act on)."),
      objSchema({}),
      false,
      [this](const QJsonObject &) -> AppToolResult {
        QJsonObject d;
        d.insert(QStringLiteral("selectedObjectIndex"),
                 editor_->selectedObjectIndex());
        d.insert(QStringLiteral("selectedSourceObjectIndex"),
                 editor_->selectedSourceObjectIndex());
        d.insert(QStringLiteral("contextSourceObjectIndex"),
                 editor_->contextSourceObjectIndex());
        d.insert(QStringLiteral("contextVolumeIndex"),
                 editor_->contextVolumeIndex());
        d.insert(QStringLiteral("contextInstanceIndex"),
                 editor_->contextInstanceIndex());
        d.insert(QStringLiteral("contextPlateIndex"),
                 editor_->contextPlateIndex());
        const int src = editor_->selectedSourceObjectIndex();
        if (src >= 0 && src < project_->modelCount())
          d.insert(QStringLiteral("selectedName"),
                   project_->objectNames().value(src));
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("fix_mesh"),
      QStringLiteral("Run mesh repair (hole filling / error fixing) on the "
                     "selected object, like the Fix Model context-menu action."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->fixMeshSelected())
          return AppToolResult::failure(QStringLiteral(
              "fixMeshSelected failed (select an object first?)"));
        return AppToolResult::success({{QStringLiteral("fixed"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("simplify_mesh"),
      QStringLiteral("Simplify the selected object's mesh (reduce triangle "
                     "count), like the Simplify Model context-menu action."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->simplifyMeshSelected())
          return AppToolResult::failure(QStringLiteral(
              "simplifyMeshSelected failed (select an object first?)"));
        return AppToolResult::success({{QStringLiteral("simplified"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("subdivide_mesh"),
      QStringLiteral("Subdivide the selected object's mesh (increase triangle "
                     "density)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->subdivideSelectedMesh())
          return AppToolResult::failure(QStringLiteral(
              "subdivideSelectedMesh failed (select an object first?)"));
        return AppToolResult::success({{QStringLiteral("subdivided"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("boolean_execute"),
      QStringLiteral("Run the mesh boolean operation on the selected objects "
                     "with the given operation (0=union, 1=difference, "
                     "2=intersection)."),
      objSchema({{QStringLiteral("operation"),
                  intProp(QStringLiteral("0=union, 1=difference, "
                                          "2=intersection"))}},
                {QStringLiteral("operation")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        editor_->setBooleanOperation(
            args.value(QStringLiteral("operation")).toInt(0));
        if (!editor_->booleanExecute())
          return AppToolResult::failure(QStringLiteral(
              "booleanExecute failed (select 2 objects first?)"));
        return AppToolResult::success({{QStringLiteral("executed"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("cut_object"),
      QStringLiteral("Cut the selected object with a plane: axis "
                     "(0=X, 1=Y, 2=Z) and plane position in mm along that "
                     "axis."),
      objSchema({{QStringLiteral("axis"),
                  intProp(QStringLiteral("0=X, 1=Y, 2=Z"))},
                 {QStringLiteral("position"),
                  numberProp(QStringLiteral("Plane position in mm"))}},
                {QStringLiteral("axis"), QStringLiteral("position")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        // The unified execute entry (upstream GLGizmoCut3D perform_cut):
        // set the panel state, then dispatch through the same validated
        // path the panel button uses.
        editor_->setCutAxis(args.value(QStringLiteral("axis")).toInt(0));
        editor_->setCutPosition(args.value(QStringLiteral("position")).toDouble());
        if (!editor_->performCut())
          return AppToolResult::failure(
              QStringLiteral("performCut failed (one object must be selected)"));
        return AppToolResult::success({{QStringLiteral("cut"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("flatten_object"),
      QStringLiteral("Flatten the selected object onto the bed (drop to bed "
                     "after aligning its lowest face; use for tilted "
                     "imports)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->flattenSelected();
        return AppToolResult::success({{QStringLiteral("flattened"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("mirror_objects"),
      QStringLiteral("Mirror the selected objects along an axis "
                     "(0=X, 1=Y, 2=Z)."),
      objSchema({{QStringLiteral("axis"),
                  intProp(QStringLiteral("0=X, 1=Y, 2=Z"))}},
                {QStringLiteral("axis")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        editor_->mirrorSelectedObjects(
            args.value(QStringLiteral("axis")).toInt(0));
        return AppToolResult::success({{QStringLiteral("mirrored"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("split_objects_to_objects"),
      QStringLiteral("Split the selected multi-part object into separate "
                     "top-level objects (Split to Objects)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->splitSelectedToObjects())
          return AppToolResult::failure(
              QStringLiteral("splitSelectedToObjects failed"));
        return AppToolResult::success({{QStringLiteral("split"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("split_objects_to_parts"),
      QStringLiteral("Split the selected object into parts within the same "
                     "object (Split to Parts)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->splitSelectedToParts())
          return AppToolResult::failure(
              QStringLiteral("splitSelectedToParts failed"));
        return AppToolResult::success({{QStringLiteral("split"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("assemble_objects"),
      QStringLiteral("Assemble the selected separate objects into one object "
                     "with parts."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->assembleSelectedObjects())
          return AppToolResult::failure(
              QStringLiteral("assembleSelectedObjects failed"));
        return AppToolResult::success({{QStringLiteral("assembled"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("merge_parts"),
      QStringLiteral("Merge the selected parts of one object into a single "
                     "part."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->mergeSelectedPartsToSingleObject())
          return AppToolResult::failure(
              QStringLiteral("mergeSelectedPartsToSingleObject failed"));
        return AppToolResult::success({{QStringLiteral("merged"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("center_objects"),
      QStringLiteral("Center the selected objects on the current plate."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->centerSelectedObjects();
        return AppToolResult::success({{QStringLiteral("centered"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("drop_objects"),
      QStringLiteral("Drop the selected objects onto the bed (set Z so they "
                     "rest on the plate)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->dropSelectedObjectsToBed();
        return AppToolResult::success({{QStringLiteral("dropped"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_text_object"),
      QStringLiteral("Add a 3D text object to the current plate. The text is "
                     "embossed with the given height/depth settings."),
      objSchema({{QStringLiteral("text"),
                  stringProp(QStringLiteral("Text content"))},
                 {QStringLiteral("height"),
                  numberProp(QStringLiteral("Emboss height in mm "
                                             "(default 10)"))},
                 {QStringLiteral("depth"),
                  numberProp(QStringLiteral("Emboss depth in mm "
                                             "(default 2)"))}},
                {QStringLiteral("text")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        editor_->setEmbossText(
            args.value(QStringLiteral("text")).toString());
        if (args.contains(QStringLiteral("height")))
          editor_->setEmbossHeight(static_cast<float>(
              args.value(QStringLiteral("height")).toDouble()));
        if (args.contains(QStringLiteral("depth")))
          editor_->setEmbossDepth(static_cast<float>(
              args.value(QStringLiteral("depth")).toDouble()));
        if (!editor_->addTextObjectToContextPlate())
          return AppToolResult::failure(
              QStringLiteral("addTextObjectToContextPlate failed"));
        return AppToolResult::success(
            {{QStringLiteral("added"), true},
             {QStringLiteral("objectIndex"),
              project_->modelCount() - 1}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_primitive"),
      QStringLiteral("Add a primitive shape object to the current plate: "
                     "0=cube, 1=sphere, 2=cylinder, 3=cone, 4=torus, "
                     "5=disc."),
      objSchema({{QStringLiteral("shape"),
                  intProp(QStringLiteral("0=cube, 1=sphere, 2=cylinder, "
                                          "3=cone, 4=torus, 5=disc"))}},
                {QStringLiteral("shape")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int shape = args.value(QStringLiteral("shape")).toInt(-1);
        if (shape < 0 || shape > 5)
          return AppToolResult::failure(
              QStringLiteral("shape must be 0..5"));
        // The agent has no viewport hit, so the context-plate variant (right
        // click) never applies; addPrimitiveToPlate targets the current plate
        // through the same undoable VM flow.
        if (!editor_->addPrimitiveToPlate(shape))
          return AppToolResult::failure(
              QStringLiteral("addPrimitiveToPlate failed"));
        return AppToolResult::success(
            {{QStringLiteral("added"), true},
             {QStringLiteral("objectIndex"),
              project_->modelCount() - 1}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_handy_model"),
      QStringLiteral("Add one of the built-in handy models to the current "
                     "plate: orca-cube, orca-sliced-combo, orca-badge, "
                     "orca-tolerance-test, 3dbenchy, cali-cat."),
      objSchema({{QStringLiteral("modelId"),
                  stringProp(QStringLiteral("One of the handy model ids"))}},
                {QStringLiteral("modelId")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString modelId =
            args.value(QStringLiteral("modelId")).toString();
        // No viewport hit context for the agent: go through the service's
        // plate-level handy import + VM refresh (same rebuild the context
        // variant performs, minus the right-click plate target).
        const int plate = project_->currentPlateIndex();
        if (!project_->setCurrentPlateIndex(plate))
          return AppToolResult::failure(
              QStringLiteral("setCurrentPlateIndex failed"));
        if (!project_->addHandyModelToPlate(plate, modelId))
          return AppToolResult::failure(
              QStringLiteral("addHandyModelToPlate failed "
                             "(unknown modelId?)"));
        editor_->refreshAfterExternalSceneChange();
        return AppToolResult::success(
            {{QStringLiteral("added"), true},
             {QStringLiteral("objectIndex"),
              project_->modelCount() - 1}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_volume_primitive"),
      QStringLiteral("Add a primitive volume INSIDE an existing object: "
                     "negative volume (hole), parameter modifier, support "
                     "blocker or enforcer. shape: 0=cube, 1=sphere, "
                     "2=cylinder, 3=cone, 4=torus, 5=disc. volumeType: "
                     "1=negative, 2=modifier, 3=support blocker, "
                     "4=support enforcer, 5..10=precise seam "
                     "(center/left/right/enforced/blocked/neutral)."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object to add the volume into"))},
                 {QStringLiteral("shape"),
                  intProp(QStringLiteral("0=cube, 1=sphere, 2=cylinder, "
                                          "3=cone, 4=torus, 5=disc"))},
                 {QStringLiteral("volumeType"),
                  intProp(QStringLiteral("1=negative, 2=modifier, "
                                          "3=support blocker, "
                                          "4=support enforcer, "
                                          "5..10=precise seam"))}},
                {QStringLiteral("objectIndex"), QStringLiteral("shape"),
                 QStringLiteral("volumeType")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int obj = args.value(QStringLiteral("objectIndex")).toInt(-1);
        const int shape = args.value(QStringLiteral("shape")).toInt(0);
        const int vtype =
            args.value(QStringLiteral("volumeType")).toInt(-1);
        if (vtype < 1 || vtype > 10)
          return AppToolResult::failure(
              QStringLiteral("volumeType must be 1..10"));
        if (obj < 0 || obj >= project_->modelCount())
          return AppToolResult::failure(
              QStringLiteral("objectIndex out of range"));
        if (!editor_->selectSourceObject(obj))
          return AppToolResult::failure(
              QStringLiteral("selectSourceObject failed"));
        if (!editor_->addPrimitive(obj, shape, vtype))
          return AppToolResult::failure(
              QStringLiteral("addPrimitive failed"));
        return AppToolResult::success({{QStringLiteral("added"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_volume_from_file"),
      QStringLiteral("Add a volume loaded from an STL/OBJ file inside an "
                     "existing object (e.g. a negative-space shape to "
                     "subtract)."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object to add the volume into"))},
                 {QStringLiteral("path"),
                  stringProp(QStringLiteral("Model file path"))},
                 {QStringLiteral("volumeType"),
                  intProp(QStringLiteral("0=part, 1=negative, 2=modifier, "
                                          "3=support blocker, "
                                          "4=support enforcer, "
                                          "5..10=precise seam"))}},
                {QStringLiteral("objectIndex"), QStringLiteral("path"),
                 QStringLiteral("volumeType")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const int obj = args.value(QStringLiteral("objectIndex")).toInt(-1);
        if (obj < 0 || obj >= project_->modelCount())
          return AppToolResult::failure(
              QStringLiteral("objectIndex out of range"));
        if (!editor_->selectSourceObject(obj))
          return AppToolResult::failure(
              QStringLiteral("selectSourceObject failed"));
        if (!editor_->addVolumeFromFile(
                obj, args.value(QStringLiteral("path")).toString(),
                args.value(QStringLiteral("volumeType")).toInt(1)))
          return AppToolResult::failure(
              QStringLiteral("addVolumeFromFile failed"));
        return AppToolResult::success({{QStringLiteral("added"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("change_volume_type"),
      QStringLiteral("Change one volume's type inside an object "
                     "(newType: 0=part, 1=negative, 2=modifier, "
                     "3=support blocker, 4=support enforcer, "
                     "5..10=precise seam center/left/right/enforced/"
                     "blocked/neutral)."),
      objSchema({{QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Object index"))},
                 {QStringLiteral("volumeIndex"),
                  intProp(QStringLiteral("Volume index inside the object"))},
                 {QStringLiteral("newType"),
                  intProp(QStringLiteral("0=part, 1=negative, 2=modifier, "
                                          "3=support blocker, "
                                          "4=support enforcer, "
                                          "5..10=precise seam"))}},
                {QStringLiteral("objectIndex"),
                 QStringLiteral("volumeIndex"), QStringLiteral("newType")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!editor_->changeVolumeTypeByIndex(
                args.value(QStringLiteral("objectIndex")).toInt(-1),
                args.value(QStringLiteral("volumeIndex")).toInt(-1),
                args.value(QStringLiteral("newType")).toInt(-1)))
          return AppToolResult::failure(
              QStringLiteral("changeVolumeTypeByIndex failed"));
        return AppToolResult::success({{QStringLiteral("changed"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_extruder_for_selection"),
      QStringLiteral("Assign a filament slot (1-based extruder number) to "
                     "the selected objects/volumes, like the Change "
                     "Filament context menu."),
      objSchema({{QStringLiteral("extruder"),
                  intProp(QStringLiteral("1-based filament slot"))}},
                {QStringLiteral("extruder")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        editor_->setExtruderForSelectedItems(
            args.value(QStringLiteral("extruder")).toInt(1));
        return AppToolResult::success({{QStringLiteral("assigned"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("set_instances_count"),
      QStringLiteral("Set how many instances (copies) the selected object "
                     "has on its plate."),
      objSchema({{QStringLiteral("count"),
                  intProp(QStringLiteral("Instance count, >= 1"))}},
                {QStringLiteral("count")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!editor_->setSelectedInstanceCount(
                args.value(QStringLiteral("count")).toInt(1)))
          return AppToolResult::failure(
              QStringLiteral("setSelectedInstanceCount failed"));
        return AppToolResult::success({{QStringLiteral("set"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("add_remove_instance"),
      QStringLiteral("Add one more instance of the selected object "
                     "(action=add) or remove one (action=remove)."),
      objSchema({{QStringLiteral("action"),
                  stringProp(QStringLiteral("\"add\" or \"remove\""))}},
                {QStringLiteral("action")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString action =
            args.value(QStringLiteral("action")).toString();
        const bool ok = action == QStringLiteral("add")
                            ? editor_->addSelectedInstance()
                            : action == QStringLiteral("remove")
                                  ? editor_->removeSelectedInstance()
                                  : false;
        if (!ok)
          return AppToolResult::failure(
              QStringLiteral("instance action failed (action must be "
                             "add|remove; select an object first)"));
        return AppToolResult::success({{QStringLiteral("action"), action}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("fill_bed"),
      QStringLiteral("Fill the whole bed with copies/instances of the "
                     "selected object: mode=\"instances\" (linked instances) "
                     "or mode=\"copies\" (independent objects)."),
      objSchema({{QStringLiteral("mode"),
                  stringProp(QStringLiteral("\"instances\" or \"copies\""))}},
                {QStringLiteral("mode")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString mode =
            args.value(QStringLiteral("mode")).toString();
        // fillBedWithCopies() is void (fire-and-forget in the VM); report
        // success unless the instances path reports a hard failure.
        const bool isCopies = mode == QStringLiteral("copies");
        const bool ok = isCopies ? (editor_->fillBedWithCopies(), true)
                                 : editor_->fillBedWithInstances();
        if (!ok)
          return AppToolResult::failure(
              QStringLiteral("fillBed failed (select an object first)"));
        QJsonObject d;
        d.insert(QStringLiteral("filled"), true);
        d.insert(QStringLiteral("objectCount"), project_->modelCount());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("array_object"),
      QStringLiteral("Create a rows x cols array of the selected object "
                     "with the given spacings in mm."),
      objSchema({{QStringLiteral("rows"), intProp(QStringLiteral("Rows"))},
                 {QStringLiteral("cols"),
                  intProp(QStringLiteral("Columns"))},
                 {QStringLiteral("spacingX"),
                  numberProp(QStringLiteral("X spacing in mm"))},
                 {QStringLiteral("spacingY"),
                  numberProp(QStringLiteral("Y spacing in mm"))}},
                {QStringLiteral("rows"), QStringLiteral("cols")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!editor_->arraySelectedObject(
                args.value(QStringLiteral("rows")).toInt(2),
                args.value(QStringLiteral("cols")).toInt(2),
                static_cast<float>(args.value(QStringLiteral("spacingX"))
                                       .toDouble(30.0)),
                static_cast<float>(args.value(QStringLiteral("spacingY"))
                                       .toDouble(30.0))))
          return AppToolResult::failure(
              QStringLiteral("arraySelectedObject failed"));
        QJsonObject d;
        d.insert(QStringLiteral("arrayed"), true);
        d.insert(QStringLiteral("objectCount"), project_->modelCount());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("instance_to_object"),
      QStringLiteral("Promote one instance of an object to an independent "
                     "top-level object."),
      objSchema({{QStringLiteral("instanceIndex"),
                  intProp(QStringLiteral("Instance index to promote"))}},
                {QStringLiteral("instanceIndex")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!editor_->instanceToObject(
                args.value(QStringLiteral("instanceIndex")).toInt(-1)))
          return AppToolResult::failure(
              QStringLiteral("instanceToObject failed"));
        QJsonObject d;
        d.insert(QStringLiteral("promoted"), true);
        d.insert(QStringLiteral("objectIndex"),
                 editor_->selectedSourceObjectIndex());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("reload_from_disk"),
      QStringLiteral("Reload the selected object's mesh from its source "
                     "file on disk (discard in-project edits of it)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!editor_->reloadSelectedFromDisk())
          return AppToolResult::failure(
              QStringLiteral("reloadSelectedFromDisk failed"));
        return AppToolResult::success({{QStringLiteral("reloaded"), true}});
      }});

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
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->addColorChangeAtLayer(
              args.value(QStringLiteral("layer")).toInt(1),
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
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->addPauseAtLayer(
              args.value(QStringLiteral("layer")).toInt(1));
          return AppToolResult::success({{QStringLiteral("added"), true}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("remove_tick"),
        QStringLiteral("Remove the color-change/pause/custom-G-code tick at "
                       "a layer."),
        objSchema({{QStringLiteral("layer"), intProp(QStringLiteral("1-based layer"))}},
                  {QStringLiteral("layer")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          preview_->removeTickAtLayer(
              args.value(QStringLiteral("layer")).toInt(1));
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

  tools_.push_back(AppTool{
      QStringLiteral("new_project"),
      QStringLiteral("Start a new empty project (discards current workspace "
                     "after the app's own dirty-project guard)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (projectVm_) {
          projectVm_->newProject();
          return AppToolResult::success({{QStringLiteral("created"), true}});
        }
        if (ui_ && ui_->newProject())
          return AppToolResult::success({{QStringLiteral("created"), true}});
        return AppToolResult::failure(
            QStringLiteral("project control unavailable"));
      }});

  tools_.push_back(AppTool{
      QStringLiteral("open_project"),
      QStringLiteral("Open a .3mf project file, replacing the current "
                     "workspace."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral(".3mf project path"))}},
                {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString path = args.value(QStringLiteral("path")).toString();
        if (projectVm_) {
          projectVm_->openProject(path);
          QJsonObject d;
          d.insert(QStringLiteral("opened"), true);
          d.insert(QStringLiteral("projectPath"),
                   projectVm_->currentProjectPath());
          return AppToolResult::success(d);
        }
        if (ui_ && ui_->openProject(path))
          return AppToolResult::success({{QStringLiteral("opened"), true}});
        return AppToolResult::failure(
            QStringLiteral("project control unavailable"));
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_project_files"),
      QStringLiteral("List the open project's internal file tree (3MF "
                     "resources) plus size/modified metadata."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!projectVm_)
          return AppToolResult::failure(
              QStringLiteral("project view model unavailable"));
        QJsonArray entries;
        for (int i = 0; i < projectVm_->fileTreeCount(); ++i) {
          QJsonObject e;
          e.insert(QStringLiteral("name"), projectVm_->fileTreeName(i));
          e.insert(QStringLiteral("isDir"), projectVm_->fileTreeIsDir(i));
          e.insert(QStringLiteral("depth"), projectVm_->fileTreeDepth(i));
          entries.append(e);
        }
        QJsonObject d;
        d.insert(QStringLiteral("entries"), entries);
        d.insert(QStringLiteral("projectPath"),
                 projectVm_->currentProjectPath());
        d.insert(QStringLiteral("dirty"), projectVm_->isDirty());
        d.insert(QStringLiteral("sizeText"),
                 projectVm_->projectFileSizeText());
        d.insert(QStringLiteral("modifiedText"),
                 projectVm_->projectLastModifiedText());
        return AppToolResult::success(d);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("export_model"),
      QStringLiteral("Export the whole scene (or selected objects) to an "
                     "STL / OBJ / 3MF file at the given path."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Output file path"))},
                 {QStringLiteral("format"),
                  stringProp(QStringLiteral("stl | obj | 3mf"))},
                 {QStringLiteral("selectedOnly"),
                  boolProp(QStringLiteral("Export only the selection"))}},
                {QStringLiteral("path"), QStringLiteral("format")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString path = OWzx::urlToLocalPath(args.value(QStringLiteral("path")).toString());
        const QString format =
            args.value(QStringLiteral("format")).toString();
        if (path.isEmpty() || !editor_->exportModel(path, format))
          return AppToolResult::failure(
              QStringLiteral("exportModel failed"));
        // modelExportFinished is the terminal outcome. Dispatch alone
        // cannot certify that a file exists or that a replacement succeeded.
        return AppToolResult::success({{QStringLiteral("exported"), false},
                                       {QStringLiteral("accepted"), true},
                                       {QStringLiteral("pending"), true},
                                       {QStringLiteral("path"), path}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("export_objects_stl"),
      QStringLiteral("Export objects as STL files: all objects or only the "
                     "selection, optionally one file per object or as "
                     "OpenSCAD DRC format."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Output path (file or directory)"))},
                 {QStringLiteral("selectedOnly"),
                  boolProp(QStringLiteral("Only the current selection"))},
                 {QStringLiteral("separateFiles"),
                  boolProp(QStringLiteral("One STL per object"))},
                 {QStringLiteral("drcFormat"),
                  boolProp(QStringLiteral("OpenSCAD DRC instead of STL"))}},
                {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        const QString path = args.value(QStringLiteral("path")).toString();
        const bool selected =
            args.value(QStringLiteral("selectedOnly")).toBool(false);
        const bool ok = selected
                            ? editor_->exportSelectedObjects(
                                  path,
                                  args.value(QStringLiteral("separateFiles"))
                                      .toBool(false),
                                  args.value(QStringLiteral("drcFormat"))
                                      .toBool(false))
                            : editor_->exportAllObjects(
                                  path,
                                  args.value(QStringLiteral("separateFiles"))
                                      .toBool(false),
                                  args.value(QStringLiteral("drcFormat"))
                                      .toBool(false));
        if (!ok)
          return AppToolResult::failure(QStringLiteral("STL export failed"));
        return AppToolResult::success({{QStringLiteral("exported"), true},
                                       {QStringLiteral("path"), path}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("open_gcode_preview"),
      QStringLiteral("Load a .gcode file into the preview page (external "
                     "G-code viewer mode)."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral(".gcode file path"))}},
                {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!preview_)
          return AppToolResult::failure(
              QStringLiteral("preview view model unavailable"));
        if (!preview_->loadGCodeForPreview(
                args.value(QStringLiteral("path")).toString()))
          return AppToolResult::failure(
              QStringLiteral("loadGCodeForPreview failed"));
        return AppToolResult::success({{QStringLiteral("loaded"), true}});
      }});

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
        false,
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

  // ── WYSIWYG P5: preferences, cloud, notifications, misc ──────────────────

  if (settings_) {
    tools_.push_back(AppTool{
        QStringLiteral("get_preference"),
        QStringLiteral("Read one user preference by its SettingsViewModel "
                       "property name (e.g. themeIndex, language, units, "
                       "autoSave, aiEnabled, undoLimit)."),
        objSchema({{QStringLiteral("name"), stringProp(QStringLiteral("Preference property name"))}},
                  {QStringLiteral("name")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const QString name =
              args.value(QStringLiteral("name")).toString();
          const QVariant v = settings_->property(name.toUtf8().constData());
          if (!v.isValid())
            return AppToolResult::failure(
                QStringLiteral("unknown preference: %1").arg(name));
          return AppToolResult::success({{QStringLiteral("name"), name},
                                         {QStringLiteral("value"),
                                          QJsonValue::fromVariant(v)}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("set_preference"),
        QStringLiteral("Write one user preference by SettingsViewModel "
                       "property name (typed: bool/int/string/double). "
                       "Applied immediately."),
        objSchema({{QStringLiteral("name"), stringProp(QStringLiteral("Preference property name"))},
                   {QStringLiteral("value"),
                    prop(QStringLiteral("string"),
                         QStringLiteral("Value (typed coercion attempted)"))}},
                  {QStringLiteral("name"), QStringLiteral("value")}),
        false,
        [this](const QJsonObject &args) -> AppToolResult {
          const QString name =
              args.value(QStringLiteral("name")).toString();
          const QMetaObject *mo = settings_->metaObject();
          const int idx = mo->indexOfProperty(
              name.toUtf8().constData());
          if (idx < 0)
            return AppToolResult::failure(
                QStringLiteral("unknown preference: %1").arg(name));
          const QMetaProperty prop = mo->property(idx);
          if (!prop.isWritable())
            return AppToolResult::failure(
                QStringLiteral("preference is read-only: %1").arg(name));
          const QVariant v = args.value(QStringLiteral("value"))
                                 .toVariant();
          if (!prop.write(settings_, v))
            return AppToolResult::failure(
                QStringLiteral("write failed for %1").arg(name));
          return AppToolResult::success(
              {{QStringLiteral("name"), name},
               {QStringLiteral("value"), QJsonValue::fromVariant(
                                             prop.read(settings_))}});
        }});

    tools_.push_back(AppTool{
        QStringLiteral("reset_preferences"),
        QStringLiteral("Reset ALL user preferences to factory defaults."),
        objSchema({}), true,
        [this](const QJsonObject &) -> AppToolResult {
          settings_->resetPreferences();
          return AppToolResult::success({{QStringLiteral("reset"), true}});
        }});
  }

  tools_.push_back(AppTool{
      QStringLiteral("get_notifications"),
      QStringLiteral("Read the in-app notification stack (errors, warnings, "
                     "progress dialogs the UI is showing)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!ui_)
          return AppToolResult::failure(
              QStringLiteral("UI provider unavailable"));
        return AppToolResult::success(
            {{QStringLiteral("notifications"),
              QJsonArray::fromVariantList(ui_->notificationStack())}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("dismiss_notification"),
      QStringLiteral("Dismiss one notification from the in-app stack by "
                     "its numeric id."),
      objSchema({{QStringLiteral("id"), intProp(QStringLiteral("Notification id"))}},
                {QStringLiteral("id")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!ui_)
          return AppToolResult::failure(
              QStringLiteral("UI provider unavailable"));
        ui_->dismissNotificationById(
            args.value(QStringLiteral("id")).toInt(-1));
        return AppToolResult::success({{QStringLiteral("dismissed"), true}});
      }});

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
        false,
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
        false,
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

  tools_.push_back(AppTool{
      QStringLiteral("import_downloaded_model"),
      QStringLiteral("Import a model file downloaded from the model library "
                     "into the current plate."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Downloaded model file path"))}},
                {QStringLiteral("path")}),
      false,
      [this](const QJsonObject &args) -> AppToolResult {
        if (!ui_ || !ui_->importDownloadedModel(
                        args.value(QStringLiteral("path")).toString()))
          return AppToolResult::failure(
              QStringLiteral("import failed"));
        return AppToolResult::success({{QStringLiteral("imported"), true}});
      }});

  tools_.push_back(AppTool{
      QStringLiteral("get_system_info"),
      QStringLiteral("Read system diagnostics (Qt version, platform, "
                     "renderer and build info)."),
      objSchema({}), false,
      [this](const QJsonObject &) -> AppToolResult {
        if (!ui_)
          return AppToolResult::failure(
              QStringLiteral("UI provider unavailable"));
        return AppToolResult::success(QJsonObject::fromVariantMap(
            ui_->systemInfo()));
      }});

  // ── AI Parametric CAD (build123d + OpenCASCADE B-Rep) ─────────────────────
  auto buildVisualInspection = [this](int objectIndex, quint64 stableId,
                                      const QString &cadId = {},
                                      QList<AppToolResult::ImageAttachment> *attachmentsOut = nullptr) -> QJsonObject {
    CadQuadViewSnapshot snap;
    if (ui_) {
      snap = ui_->captureCadQuadViews(objectIndex);
    }
    if (!snap.available && cad_ && !cadId.isEmpty()) {
      if (const auto cached = cad_->cachedQuadViewSnapshot(cadId))
        snap = *cached;
    }
    if (!snap.available && cad_) {
      CadMeshQuadViewProvider provider(cad_);
      snap = provider.captureObjectQuadViews(objectIndex, 320);
      if (snap.available && !cadId.isEmpty())
        cad_->cacheQuadViewSnapshot(cadId, snap);
    }
    if (snap.stableId == 0)
      snap.stableId = stableId;
    if (snap.available && attachmentsOut) {
      attachmentsOut->clear();
      for (const CadRenderedView &v : snap.views) {
        if (!v.base64Png.isEmpty()) {
          attachmentsOut->append(AppToolResult::ImageAttachment{v.label, v.base64Png});
        }
      }
    }
    return snap.toMetadataJson();
  };

  tools_.push_back(AppTool{
      QStringLiteral("cad_build_parametric"),
      QStringLiteral("Generate a parametric 3D CAD model inside a restricted "
                     "sandbox using either 'build123d' (OpenCASCADE B-Rep "
                     "Python for precision mechanical parts + STEP export, "
                     "default) or 'threejs' (Three.js JavaScript + Manifold3D "
                     "watertight CSG solidification for sculptural, mecha, "
                     "figurine, architectural, or decorative models). Define "
                     "top-level PARAMS (with optional min/max/step/unit/label "
                     "comments) and assign the final model to RESULT. Runs "
                     "geometric checks (dimensions mm, volume cm3, "
                     "watertightness, bed fit) and imports onto the plate "
                     "(undoable). On failure returns structured stderr and "
                     "line number for self-repair."),
      objSchema({{QStringLiteral("script"),
                  stringProp(QStringLiteral("build123d Python or Three.js JavaScript script with PARAMS and RESULT"))},
                 {QStringLiteral("engine"),
                  enumProp(QStringLiteral("CAD engine: 'build123d' (default, precision B-Rep + STEP) or 'threejs' (Three.js + Manifold3D sculptural/mecha/creative watertight mesh)"),
                           {QStringLiteral("build123d"), QStringLiteral("threejs")})},
                 {QStringLiteral("name"),
                  stringProp(QStringLiteral("Display name for the generated object"))},
                 {QStringLiteral("params"),
                  dictProp(QStringLiteral("Optional initial parameter overrides for PARAMS"))},
                 {QStringLiteral("plateIndex"),
                  intProp(QStringLiteral("Target plate index (default: current)"))},
                 {QStringLiteral("stlTolerance"),
                  numberProp(QStringLiteral("STL linear tessellation tolerance in mm (default 0.005)"))}},
                {QStringLiteral("script")}),
      false,
      [this, buildVisualInspection](const QJsonObject &args) -> AppToolResult {
        if (!cad_) {
          return AppToolResult::failure(QStringLiteral(
              "CadParametricService unavailable (headless degraded)"));
        }
        const QString script = args.value(QStringLiteral("script")).toString();
        if (script.trimmed().isEmpty()) {
          return AppToolResult::failure(QStringLiteral("script must not be empty"));
        }
        const QString rawEngine = args.value(QStringLiteral("engine"))
                                      .toString(QStringLiteral("build123d"))
                                      .trimmed()
                                      .toLower();
        if (rawEngine != QLatin1String("build123d") &&
            rawEngine != QLatin1String("threejs")) {
          return AppToolResult::failure(QStringLiteral(
              "Unsupported CAD engine '%1' (expected 'build123d' or 'threejs')")
                                            .arg(rawEngine));
        }
        const int plate = args.value(QStringLiteral("plateIndex"))
                              .toInt(project_->currentPlateIndex());
        if (plate < 0 || plate >= project_->plateCount()) {
          return AppToolResult::failure(QStringLiteral("plateIndex out of range"));
        }

        const QString name = args.value(QStringLiteral("name")).toString();
        const QVariantMap overrides =
            args.value(QStringLiteral("params")).toObject().toVariantMap();
        const double stlTol =
            args.value(QStringLiteral("stlTolerance")).toDouble(0.005);

        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        CadBuildResult buildRes =
            cad_->executeScript(script, name, overrides, stlTol, 0.1, false, rawEngine);
        if (!buildRes.ok) {
          AppToolResult fail = AppToolResult::failure(buildRes.error);
          fail.data = buildRes.toJson();
          return fail;
        }

        const int newIdx =
            editor_->importCadParametricModel(buildRes.stlPath, buildRes.name, plate);
        if (newIdx < 0) {
          return AppToolResult::failure(QStringLiteral("Failed to import generated STL into plate: %1")
                                            .arg(project_->lastError()));
        }

        const quint64 stableId = project_->objectStableId(newIdx);
        // Cross-check mesh open edges via libslic3r after import when available.
        const int slicerOpenEdges = project_->objectOpenEdges(newIdx);
        if (slicerOpenEdges > 0) {
          buildRes.geometry.openEdges = std::max(buildRes.geometry.openEdges, slicerOpenEdges);
          buildRes.geometry.meshWatertight = false;
          buildRes.geometry.watertight = false;
        }

        const QString cadId = cad_->registerRecord(buildRes, script, stableId, newIdx);
        buildRes.cadId = cadId;

        QJsonObject out = buildRes.toJson();
        out.insert(QStringLiteral("cadId"), cadId);
        out.insert(QStringLiteral("objectIndex"), newIdx);
        out.insert(QStringLiteral("stableId"), QString::number(stableId));
        out.insert(QStringLiteral("plateIndex"), plate);
        out.insert(QStringLiteral("revision"), 1);
        out.insert(QStringLiteral("objectCountAfter"), project_->modelCount());
        out.insert(QStringLiteral("undoable"), true);
        AppToolResult res = AppToolResult::success(out);
        out.insert(QStringLiteral("visualInspection"),
                   buildVisualInspection(newIdx, stableId, cadId, &res.imageAttachments));
        res.data = out;
        return res;
      }});

  tools_.push_back(AppTool{
      QStringLiteral("cad_update_params"),
      QStringLiteral("Update PARAMS values on an existing parametric CAD "
                     "object and recompute its B-Rep geometry locally without "
                     "regenerating Python code. Replaces the mesh in-place "
                     "(undoable, preserves transforms and plate) and returns "
                     "updated geometric checks and STEP/STL paths."),
      objSchema({{QStringLiteral("cadId"),
                  stringProp(QStringLiteral("Parametric CAD record ID (optional if objectIndex or selected)"))},
                 {QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Scene object index (optional if cadId provided or selected)"))},
                 {QStringLiteral("params"),
                  dictProp(QStringLiteral("Parameter key-value overrides to apply"))}},
                {QStringLiteral("params")}),
      false,
      [this, buildVisualInspection](const QJsonObject &args) -> AppToolResult {
        if (!cad_) {
          return AppToolResult::failure(QStringLiteral(
              "CadParametricService unavailable (headless degraded)"));
        }
        cad_->ensureFinalGeometryActive();
        const QJsonObject paramsObj = args.value(QStringLiteral("params")).toObject();
        if (paramsObj.isEmpty()) {
          return AppToolResult::failure(
              QStringLiteral("params must be a non-empty object of parameter overrides"));
        }

        std::optional<CadParametricRecord> recOpt;
        const QString reqCadId = args.value(QStringLiteral("cadId")).toString().trimmed();
        if (!reqCadId.isEmpty()) {
          recOpt = cad_->recordByCadId(reqCadId);
        } else if (args.contains(QStringLiteral("objectIndex"))) {
          recOpt = cad_->recordForObject(args.value(QStringLiteral("objectIndex")).toInt(-1));
        } else {
          recOpt = cad_->recordForObject(editor_->selectedSourceObjectIndex());
        }
        if (!recOpt.has_value()) {
          return AppToolResult::failure(QStringLiteral(
              "Parametric CAD record not found (provide cadId or objectIndex)"));
        }

        const CadParametricRecord rec = *recOpt;
        int objIdx = cad_->resolveObjectIndex(rec);
        if (args.contains(QStringLiteral("objectIndex"))) {
          const int explicitIdx = args.value(QStringLiteral("objectIndex")).toInt(-1);
          if (explicitIdx != objIdx) {
            return AppToolResult::failure(QStringLiteral(
                "objectIndex %1 does not match parametric record %2")
                                              .arg(explicitIdx)
                                              .arg(rec.cadId));
          }
        }
        if (objIdx < 0 || objIdx >= project_->modelCount()) {
          return AppToolResult::failure(QStringLiteral(
              "Parametric object is no longer present in the scene (deleted or undone)"));
        }

        QVariantMap merged = rec.params;
        const QVariantMap incoming = paramsObj.toVariantMap();
        for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
          if (!merged.contains(it.key())) {
            return AppToolResult::failure(QStringLiteral(
                "Unknown parameter '%1' for parametric model '%2'")
                                              .arg(it.key(), rec.name));
          }
          merged.insert(it.key(), it.value());
        }

        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        CadBuildResult buildRes = cad_->executeScript(
            rec.script, rec.name, merged, 0.005, 0.1, false, rec.engine);
        buildRes.cadId = rec.cadId;
        if (!buildRes.ok) {
          AppToolResult fail = AppToolResult::failure(buildRes.error);
          fail.data = buildRes.toJson();
          return fail;
        }

        if (!editor_->applyCadParametricMeshUpdate(objIdx, buildRes.stlPath,
                                                   rec.cadId, cad_, buildRes)) {
          return AppToolResult::failure(QStringLiteral(
              "Failed to apply parametric mesh update: %1").arg(project_->lastError()));
        }

        const auto updatedOpt = cad_->recordByCadId(rec.cadId);
        const quint64 stableId = project_->objectStableId(objIdx);
        QJsonObject out = buildRes.toJson();
        out.insert(QStringLiteral("cadId"), rec.cadId);
        out.insert(QStringLiteral("objectIndex"), objIdx);
        out.insert(QStringLiteral("stableId"), QString::number(stableId));
        out.insert(QStringLiteral("revision"), updatedOpt.has_value() ? updatedOpt->revision : rec.revision + 1);
        out.insert(QStringLiteral("undoable"), true);
        AppToolResult res = AppToolResult::success(out);
        out.insert(QStringLiteral("visualInspection"),
                   buildVisualInspection(objIdx, stableId, rec.cadId, &res.imageAttachments));
        res.data = out;
        return res;
      }});

  tools_.push_back(AppTool{
      QStringLiteral("cad_get_parametric_info"),
      QStringLiteral("Inspect parametric CAD metadata (cadId, script, PARAMS "
                     "values and min/max/step/unit schema, STEP/STL paths, "
                     "geometry checks, and 4-view visual inspection status) "
                     "for one parametric object or all parametric objects."),
      objSchema({{QStringLiteral("cadId"),
                  stringProp(QStringLiteral("Optional parametric CAD record ID"))},
                 {QStringLiteral("objectIndex"),
                  intProp(QStringLiteral("Optional scene object index"))}}),
      false,
      [this, buildVisualInspection](const QJsonObject &args) -> AppToolResult {
        if (!cad_) {
          return AppToolResult::failure(QStringLiteral(
              "CadParametricService unavailable (headless degraded)"));
        }
        QString envReason;
        const bool envOk = cad_->isEnvironmentAvailable(&envReason, false);

        std::optional<CadParametricRecord> target;
        const QString reqCadId = args.value(QStringLiteral("cadId")).toString().trimmed();
        const bool explicitTarget = !reqCadId.isEmpty() || args.contains(QStringLiteral("objectIndex"));
        if (!reqCadId.isEmpty()) {
          target = cad_->recordByCadId(reqCadId);
        } else if (args.contains(QStringLiteral("objectIndex"))) {
          target = cad_->recordForObject(args.value(QStringLiteral("objectIndex")).toInt(-1));
        } else if (editor_->selectedSourceObjectIndex() >= 0) {
          target = cad_->recordForObject(editor_->selectedSourceObjectIndex());
        }

        if (explicitTarget && !target.has_value()) {
          return AppToolResult::failure(
              QStringLiteral("No parametric CAD record found for target"));
        }

        if (target.has_value()) {
          const int resolvedIdx = cad_->resolveObjectIndex(*target);
          QJsonObject out = target->toJson(resolvedIdx);
          out.insert(QStringLiteral("presentInScene"), resolvedIdx >= 0);
          out.insert(QStringLiteral("environmentAvailable"), envOk);
          out.insert(QStringLiteral("threejsEnvironmentAvailable"),
                     cad_->isThreejsEnvironmentAvailable(nullptr, false));
          if (!envReason.isEmpty())
            out.insert(QStringLiteral("environmentReason"), envReason);
          if (resolvedIdx >= 0) {
            out.insert(QStringLiteral("visualInspection"),
                       buildVisualInspection(resolvedIdx, target->stableId));
          }
          return AppToolResult::success(out);
        }

        QJsonArray arr;
        for (const CadParametricRecord &rec : cad_->allRecords()) {
          const int resolvedIdx = cad_->resolveObjectIndex(rec);
          QJsonObject item = rec.toJson(resolvedIdx);
          item.insert(QStringLiteral("presentInScene"), resolvedIdx >= 0);
          arr.append(item);
        }
        QJsonObject out;
        out.insert(QStringLiteral("environmentAvailable"), envOk);
        out.insert(QStringLiteral("threejsEnvironmentAvailable"),
                   cad_->isThreejsEnvironmentAvailable(nullptr, false));
        if (!envReason.isEmpty())
          out.insert(QStringLiteral("environmentReason"), envReason);
        out.insert(QStringLiteral("count"), arr.size());
        out.insert(QStringLiteral("records"), arr);
        return AppToolResult::success(out);
      }});

  tools_.push_back(AppTool{
      QStringLiteral("clear_project"),
      QStringLiteral("Clear the whole workspace: removes all objects and plate "
                     "state (undo stack is also reset — NOT undoable)."),
      objSchema({}), true,
      [this](const QJsonObject &) -> AppToolResult {
        editor_->clearWorkspace();
        return AppToolResult::success();
      }});
}

}  // namespace OWzx
