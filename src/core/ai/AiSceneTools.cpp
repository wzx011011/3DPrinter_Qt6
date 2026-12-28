// AiSceneTools — AppToolRegistry scene-domain tool registrations: scene/
// plate/object inspection, model import, transform/arrange/orient, plate
// management, app-shell navigation, WYSIWYG mesh editing (P1), project file
// management, notifications and system info. Split out of AppToolRegistry.cpp;
// see AppToolRegistry.h for the design contract. Every register* method below
// covers one contiguous run of the historical buildTools() sequence so tools_
// order (the MCP tools/list order) is preserved exactly. Every tool wraps an
// existing ViewModel/Service API — nothing here re-implements business logic.

#include "AppToolRegistry.h"

#include "AiToolHelpers.h"

#include <QFileInfo>
#include <QVector3D>

#include <cmath>

#include "core/services/CadParametricService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/util/LocalPath.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"

namespace OWzx {
using namespace AiTools;  // schema/JSON helpers (AiToolHelpers.h)

namespace {
enum class ProjectAction { New, Open, Save };

// A synchronous caller cannot wait for a modal decision or an archive
// worker on the GUI thread. Fail before dispatch instead of nesting a loop.
AppTool projectTool(AppToolUiProvider *ui, ProjectAction action, const QString &name,
                    const QString &description, QJsonObject schema)
{
  schema.insert(QStringLiteral("additionalProperties"), false);
  return AppTool{
      name, description, schema, true,
      [](const QJsonObject &) {
        return AppToolResult::failure(QStringLiteral("Project operations require asynchronous UI confirmation"));
      },
      [ui, action](const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        if (!ui || !guard || !guard()) {
          done(AppToolResult::failure(QStringLiteral("Project control unavailable or cancelled")));
          return;
        }
        const bool supplied = args.contains(QStringLiteral("path"));
        const QString path = urlToLocalPath(args.value(QStringLiteral("path")).toString());
        // An invalid explicit path must never turn into an implicit Save.
        if (args.size() != (supplied ? 1 : 0)
            || (action == ProjectAction::Open && !supplied)
            || (supplied && (action == ProjectAction::New || !QFileInfo(path).isAbsolute()
                             || path.contains(QChar::Null) || !isProjectArchivePath(path)))) {
          done(AppToolResult::failure(QStringLiteral("Invalid project arguments or archive path")));
          return;
        }
        auto finish = [done = std::move(done), action](bool ok, const QString &committedPath) {
          if (!ok) {
            done(AppToolResult::failure(QStringLiteral("Project operation rejected, cancelled or failed")));
          } else if (action == ProjectAction::New) {
            done(AppToolResult::success({{QStringLiteral("created"), true}}));
          } else if (action == ProjectAction::Open) {
            done(AppToolResult::success({{QStringLiteral("opened"), true},
                                         {QStringLiteral("projectPath"), committedPath}}));
          } else {
            done(AppToolResult::success({{QStringLiteral("saved"), true},
                                         {QStringLiteral("path"), committedPath}}));
          }
        };
        switch (action) {
          case ProjectAction::New: ui->newProject(std::move(finish), std::move(guard)); break;
          case ProjectAction::Open: ui->openProject(path, std::move(finish), std::move(guard)); break;
          case ProjectAction::Save: ui->saveProject(path, std::move(finish), std::move(guard)); break;
        }
      }};
}

AppTool modelExportTool(ProjectService *project, EditorViewModel *editor, SliceService *slice,
                        bool objects, const QString &name, const QString &description, QJsonObject schema)
{
  schema.insert(QStringLiteral("additionalProperties"), false);
  const auto properties = schema.value(QStringLiteral("properties")).toObject();
  return AppTool{
      name, description, schema, true,
      [](const QJsonObject &) {
        return AppToolResult::failure(QStringLiteral("Model export requires asynchronous confirmation"));
      },
      [project, editor, slice, objects, properties](const QJsonObject &args,
          std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        for (auto it = args.constBegin(); it != args.constEnd(); ++it) {
          const auto type = properties.value(it.key()).toObject().value(QStringLiteral("type")).toString();
          if (!(type == QStringLiteral("boolean") ? it.value().isBool()
                                                  : type == QStringLiteral("string") && it.value().isString())) {
            done(AppToolResult::failure(QStringLiteral("Unsupported export argument")));
            return;
          }
        }
        const bool selected = args.value(QStringLiteral("selectedOnly")).toBool();
        const bool separate = args.value(QStringLiteral("separateFiles")).toBool();
        const QString format = objects
            ? (args.value(QStringLiteral("drcFormat")).toBool() ? QStringLiteral("drc") : QStringLiteral("stl"))
            : args.value(QStringLiteral("format")).toString().toLower();
        const QString path = urlToLocalPath(args.value(QStringLiteral("path")).toString());
        const QFileInfo file(path);
        const bool archive = format == QStringLiteral("3mf");
        if (!file.isAbsolute() || path.contains(QChar::Null) || file.isSymLink()
            || (separate ? !file.isDir() : (file.exists() || file.suffix().toLower() != format))
            || (!objects && !archive && format != QStringLiteral("stl") && format != QStringLiteral("obj"))
            || (archive && !isProjectArchivePath(path))) {
          done(AppToolResult::failure(QStringLiteral("Choose a new output file matching the format, or an existing directory for separate files")));
          return;
        }
        if (selected && archive) {
          done(AppToolResult::failure(QStringLiteral("3MF is a complete project. Use STL or OBJ for selected objects.")));
          return;
        }
        if (!project || !editor || !guard || !guard() || project->modelCount() == 0
            || project->loadInFlight() || project->isSaving() || editor->exporting() || editor->arranging()
            || project->isExportingProject3mf() || project->isExportingGcode3mf()
            || (slice && (slice->slicing() || slice->exportBusy()))
            || (selected && editor->selectedSourceObjectIndices().isEmpty())) {
          done(AppToolResult::failure(QStringLiteral("Export unavailable, busy or empty selection")));
          return;
        }
        const auto finish = [done](bool ok, const QStringList &written) {
          if (!ok || written.isEmpty()) {
            auto error = AppToolResult::failure(QStringLiteral("Model export failed or cancelled"));
            // A multi-file batch can fail after publishing earlier objects.
            error.data.insert(QStringLiteral("paths"), QJsonArray::fromStringList(written));
            done(std::move(error));
            return;
          }
          done(AppToolResult::success({{QStringLiteral("exported"), true},
                                       {QStringLiteral("path"), written.first()},
                                       {QStringLiteral("paths"), QJsonArray::fromStringList(written)}}));
        };
        const bool started = archive
            ? project->exportNew3mfAsync(path, guard, [finish, path](bool ok) {
                finish(ok, ok ? QStringList{path} : QStringList{});
              })
            : editor->exportNewMeshes(path, format, selected, separate, guard, finish);
        if (!started)
          done(AppToolResult::failure(QStringLiteral("Model export rejected")));
      }};
}
} // namespace

void AppToolRegistry::registerSceneQueryTools() {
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
}

void AppToolRegistry::registerObjectInfoTool() {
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
}

void AppToolRegistry::registerSceneActionTools() {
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

        struct PendingVec {
          bool active = false;
          QVector3D value;
          bool (ProjectService::*setter)(int, float, float, float) = nullptr;
        };
        QString validationError;
        auto parseVec = [this, index, &args, &validationError](
                            const char *key,
                            bool (ProjectService::*setter)(int, float, float, float),
                            QVector3D (ProjectService::*getter)(int) const,
                            bool positiveOnly,
                            PendingVec &out) -> bool {
          const QJsonObject v = args.value(QLatin1String(key)).toObject();
          if (v.isEmpty())
            return true;
          const QVector3D cur = (project_->*getter)(index);
          auto readAxis = [&](const QString &axis, float fallback, double &dst) -> bool {
            if (!v.contains(axis)) {
              dst = double(fallback);
              return true;
            }
            const QJsonValue val = v.value(axis);
            if (!val.isDouble()) {
              validationError = QStringLiteral("%1.%2 must be a finite number")
                                    .arg(QLatin1String(key), axis);
              return false;
            }
            dst = val.toDouble();
            if (!std::isfinite(dst)) {
              validationError = QStringLiteral("%1.%2 must be a finite number")
                                    .arg(QLatin1String(key), axis);
              return false;
            }
            if (positiveOnly && dst <= 0.0) {
              validationError = QStringLiteral("%1.%2 must be greater than zero")
                                    .arg(QLatin1String(key), axis);
              return false;
            }
            return true;
          };
          double x = 0.0;
          double y = 0.0;
          double z = 0.0;
          if (!readAxis(QStringLiteral("x"), cur.x(), x) ||
              !readAxis(QStringLiteral("y"), cur.y(), y) ||
              !readAxis(QStringLiteral("z"), cur.z(), z))
            return false;
          out.active = true;
          out.value = QVector3D(float(x), float(y), float(z));
          out.setter = setter;
          return true;
        };
        PendingVec pos, rot, scl;
        if (!parseVec("position", &ProjectService::setObjectPosition,
                      &ProjectService::objectPosition, false, pos) ||
            !parseVec("rotationDeg", &ProjectService::setObjectRotation,
                      &ProjectService::objectRotation, false, rot) ||
            !parseVec("scale", &ProjectService::setObjectScale,
                      &ProjectService::objectScale, true, scl)) {
          return AppToolResult::failure(validationError);
        }
        for (const PendingVec &p : {pos, rot, scl}) {
          if (p.active)
            (project_->*p.setter)(index, p.value.x(), p.value.y(), p.value.z());
        }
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
}

void AppToolRegistry::registerAppShellTools() {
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

  tools_.push_back(projectTool(ui_, ProjectAction::Save, QStringLiteral("save_project"),
      QStringLiteral("Save a project. Omit path to use the current project. "
                     "Replacing a file requires confirmation of its destination."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Absolute .3mf or .cxprj path"))}})));
}

void AppToolRegistry::registerMeshEditTools() {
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
}

void AppToolRegistry::registerProjectFileTools() {
  tools_.push_back(projectTool(ui_, ProjectAction::New, QStringLiteral("new_project"),
      QStringLiteral("Start an empty project after resolving unsaved changes."), objSchema({})));

  tools_.push_back(projectTool(ui_, ProjectAction::Open, QStringLiteral("open_project"),
      QStringLiteral("Open a project after resolving unsaved changes."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("Absolute .3mf or .cxprj path"))}},
                {QStringLiteral("path")})));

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

  tools_.push_back(modelExportTool(project_, editor_, slice_, false, QStringLiteral("export_model"),
      QStringLiteral("Create a new STL or OBJ of the scene or selected objects, or a complete project 3MF."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("New absolute file path"))},
                 {QStringLiteral("format"), enumProp(QStringLiteral("Output format"),
                     {QStringLiteral("stl"), QStringLiteral("obj"), QStringLiteral("3mf")})},
                 {QStringLiteral("selectedOnly"), boolProp(QStringLiteral("STL/OBJ selection only"))}},
                {QStringLiteral("path"), QStringLiteral("format")})));

  tools_.push_back(modelExportTool(project_, editor_, slice_, true, QStringLiteral("export_objects_stl"),
      QStringLiteral("Create new STL or DRC files from all or selected objects. Returns the actual paths."),
      objSchema({{QStringLiteral("path"), stringProp(QStringLiteral("New absolute file path or existing directory"))},
                 {QStringLiteral("selectedOnly"), boolProp(QStringLiteral("Only the current selection"))},
                 {QStringLiteral("separateFiles"), boolProp(QStringLiteral("One file per object"))},
                 {QStringLiteral("drcFormat"), boolProp(QStringLiteral("DRC instead of STL"))}},
                {QStringLiteral("path")})));
}

void AppToolRegistry::registerNotificationTools() {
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
}

void AppToolRegistry::registerSystemTools() {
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
}

void AppToolRegistry::registerClearProjectTool() {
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
