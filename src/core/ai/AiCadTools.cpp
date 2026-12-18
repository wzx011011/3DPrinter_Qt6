// AiCadTools — AppToolRegistry parametric-CAD tool registrations: the
// build123d / Three.js sandbox build/update/inspect tools and the 4-view
// quad snapshot capture wiring used for multimodal visual self-inspection.
// Split out of AppToolRegistry.cpp; see AppToolRegistry.h for the design
// contract. registerCadTools() covers one contiguous run of the historical
// buildTools() sequence so tools_ order (the MCP tools/list order) is
// preserved exactly. Every tool wraps an existing ViewModel/Service API —
// nothing here re-implements business logic.

#include "AppToolRegistry.h"

#include "AiToolHelpers.h"

#include <algorithm>
#include <optional>

#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/EditorViewModel.h"

namespace OWzx {
using namespace AiTools;  // schema/JSON helpers (AiToolHelpers.h)

void AppToolRegistry::registerCadTools() {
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
}

}  // namespace OWzx
