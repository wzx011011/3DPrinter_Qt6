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
  // Keep the original target stable across a potentially lengthy install.
  auto prepare = [this](const QString &engine, ToolCallGuard active,
                        std::function<void(AppToolResult)> done, std::function<void()> resume) {
    if (!ui_) { resume(); return; }
    ui_->ensureEngine(engine, [this, active, done, resume, revision = sceneRevision_](const QString &error) {
      if (!active()) return;
      if (!error.isEmpty()) {
        auto stopped = AppToolResult::failure(error);
        stopped.data.insert("engineSetupStopped", true);
        done(stopped);
      }
      else if (revision != sceneRevision_) done(AppToolResult::failure("Scene changed during engine setup"));
      else resume();
    });
  };
  tools_.push_back({
      QStringLiteral("open_vibe_editor"),
      QStringLiteral("Open Vibe 3D for the selected ordinary mesh. pose: reposition arms, sculpt: reshape a local surface, replace: swap a part, image: reconstruct a replacement from a local photo. Pass the user's description verbatim. The user chooses the region/file and approves the preview. No file access, image upload or geometry change by this call. Stop after opening."),
      objSchema({{"mode", enumProp("Editor mode", {"pose", "sculpt", "replace", "image"})},
                 {"prompt", stringProp("Original user description")}}, {"mode", "prompt"}),
      false,
      [this](const QJsonObject &args) {
        const auto mode = args["mode"].toString();
        const auto prompt = args["prompt"].toString().trimmed();
        if (!QStringList{"pose","sculpt","replace","image"}.contains(mode)
            || prompt.isEmpty() || prompt.size() > 8192)
          return AppToolResult::failure("Invalid Vibe 3D mode or prompt");
        if (!ui_ || !ui_->openVibeEditor(mode, prompt))
          return AppToolResult::failure("Select one editable ordinary mesh and close any active Vibe 3D session first");
        return AppToolResult::success({{"opened", mode}, {"applied", false}});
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
      const auto rec = !cadId.isEmpty() ? cad_->recordByCadId(cadId)
                                        : cad_->recordForObject(objectIndex);
      if (rec && !rec->colorParts.isEmpty()) {
        snap = renderColoredCadViews(rec->colorParts, rec->stlPath,
                                     objectIndex, rec->stableId, 512);
      } else {
        CadMeshQuadViewProvider provider(cad_);
        snap = provider.captureObjectQuadViews(objectIndex, 320);
      }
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

  // Shared import tail of cad_build_parametric (synchronous direct calls and the
  // async runtime path on an empty plate): import onto the plate, cross-check
  // open edges via libslic3r, register the parametric record (auto-starts the
  // step-by-step timeline replay) and attach the 4-view visual inspection.
  auto importFinishedBuild = [this, buildVisualInspection](
                                 CadBuildResult buildRes, const QString &script,
                                 int plate) -> AppToolResult {
    const int newIdx =
        editor_->importCadParametricModel(buildRes.stlPath, buildRes.name, plate, buildRes.colorParts);
    if (newIdx < 0) {
      return AppToolResult::failure(QStringLiteral("Failed to import generated STL into plate: %1")
                                        .arg(project_->lastError()));
    }

    const quint64 stableId = project_->undoObjectId(newIdx);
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
    out.insert(QStringLiteral("staged"), false);
    out.insert(QStringLiteral("revision"), 1);
    out.insert(QStringLiteral("objectCountAfter"), project_->modelCount());
    out.insert(QStringLiteral("undoable"), true);
    AppToolResult res = AppToolResult::success(out);
    out.insert(QStringLiteral("visualInspection"),
               buildVisualInspection(newIdx, stableId, cadId, &res.imageAttachments));
    res.data = out;
    return res;
  };

  // Shared cad_build_parametric argument validation (cheap, GUI thread, runs
  // BEFORE the sandbox dispatch on both paths). Returns the parsed fields on
  // success.
  struct ValidatedCadBuildArgs {
    QString script;
    QString engine;
    QString name;
    QVariantMap overrides;
    bool stageReference = false;
    double stlTol = 0.005;
    int plate = -1;
    // Scene identity captured at ASYNC dispatch (sync path leaves defaults):
    // the GUI-thread completion compares it against the live scene and
    // rejects / degrades the request when the ground moved underneath
    // (project switch, or any plate/object topology change mid-run).
    quint64 cadEpoch = 0;
    int targetPrintIndex = -1;
    int plateCountAtDispatch = -1;
    int modelCountAtDispatch = -1;
    int plateObjectCountAtDispatch = -1;
  };
  auto validateCadBuildArgs = [this](const QJsonObject &args,
                                     ValidatedCadBuildArgs *out) -> std::optional<QString> {
    if (!cad_) {
      return QStringLiteral("CadParametricService unavailable (headless degraded)");
    }
    out->stageReference = args.value(QStringLiteral("_stageReference")).toBool();
    out->script = args.value(QStringLiteral("script")).toString();
    if (out->script.trimmed().isEmpty()) {
      return QStringLiteral("script must not be empty");
    }
    out->engine = args.value(QStringLiteral("engine"))
                      .toString(QStringLiteral("build123d"))
                      .trimmed()
                      .toLower();
    if (out->engine != QLatin1String("build123d") &&
        out->engine != QLatin1String("threejs")) {
      return QStringLiteral(
          "Unsupported CAD engine '%1' (expected 'build123d' or 'threejs')")
          .arg(out->engine);
    }
    out->plate = args.value(QStringLiteral("plateIndex"))
                     .toInt(project_->currentPlateIndex());
    if (out->plate < 0 || out->plate >= project_->plateCount()) {
      return QStringLiteral("plateIndex out of range");
    }
    out->name = args.value(QStringLiteral("name")).toString();
    out->overrides = args.value(QStringLiteral("params")).toObject().toVariantMap();
    out->stlTol = args.value(QStringLiteral("stlTolerance")).toDouble(0.005);
    return std::nullopt;
  };

  // Case A/B resolver for the ASYNC runtime path (AI chat): on an empty,
  // untouched plate the build imports immediately (Case A, identical to the
  // synchronous path); anything else is never auto-imported — the build is
  // staged instead and a kind:"cad_stage" confirmation card lands in the
  // chat (Case B). The dispatch snapshot decides which: a project switch
  // (cad epoch) rejects the stale build outright, and a mid-run topology
  // change (user reshaped the scene while the sandbox ran) degrades to
  // staging so the user keeps full control. The 4-view offscreen snapshot
  // renders straight from the staged STL so the multimodal VLM self-check
  // still works without importing.
  auto resolveFinishedBuild = [this, importFinishedBuild, buildVisualInspection](
                                  const CadBuildResult &buildRes, const QString &script,
                                  int plate,
                                  const ValidatedCadBuildArgs &dispatch) -> AppToolResult {
    if (!buildRes.ok) {
      AppToolResult fail = AppToolResult::failure(buildRes.error);
      fail.data = buildRes.toJson();
      return fail;
    }
    if (cad_->projectEpoch() != dispatch.cadEpoch) {
      // 失效请求拒绝：沙箱运行期间切了工程，派发时的盘/对象索引描述的是
      // 已不存在的场景，旧工程的产物绝不能落进新工程。
      AppToolResult fail = AppToolResult::failure(QStringLiteral(
          "Project changed while the CAD build was running; the stale build "
          "was discarded"));
      fail.data = buildRes.toJson();
      return fail;
    }
    const int target = project_->plateIndexForPrintIndex(dispatch.targetPrintIndex);
    const bool plateAlive = target >= 0;
    const bool sceneUnchanged =
        plateAlive && target == plate && project_->plateCount() == dispatch.plateCountAtDispatch &&
        project_->modelCount() == dispatch.modelCountAtDispatch &&
        project_->plateObjectCount(plate) == dispatch.plateObjectCountAtDispatch;
    if (!dispatch.stageReference && sceneUnchanged && project_->plateObjectCount(plate) == 0) {
      // Case A — empty plate, scene untouched since dispatch: zero extra clicks.
      AppToolResult res = importFinishedBuild(buildRes, script, plate);
      res.data.insert(QStringLiteral("staged"), false);
      return res;
    }
    // Case B — non-intrusive staging; the plate, selection and camera stay
    // exactly as the user left them (also the safe landing for a mid-run
    // scene change or a removed target plate).
    const QString stagedReason =
        dispatch.stageReference && sceneUnchanged ? QStringLiteral("reference_preview") :
        !plateAlive ? QStringLiteral("target_plate_removed")
                    : (sceneUnchanged ? QStringLiteral("plate_not_empty")
                                      : QStringLiteral("scene_changed_during_build"));
    const QString stagedId = cad_->stageBuildResult(buildRes, script, target);
    QJsonObject out = buildRes.toJson();
    out.insert(QStringLiteral("staged"), true);
    out.insert(QStringLiteral("stagedId"), stagedId);
    out.insert(QStringLiteral("targetPlateIndex"), target);
    out.insert(QStringLiteral("stagedReason"), stagedReason);
    AppToolResult res = AppToolResult::success(out);
    QList<AppToolResult::ImageAttachment> attachments;
    if (const auto staged = cad_->stagedBuild(stagedId);
        staged && staged->quadView.available) {
      out.insert(QStringLiteral("visualInspection"), staged->quadView.toMetadataJson());
      for (const CadRenderedView &v : staged->quadView.views) {
        if (!v.base64Png.isEmpty())
          attachments.append(AppToolResult::ImageAttachment{v.label, v.base64Png});
      }
    } else {
      out.insert(QStringLiteral("visualInspection"), buildVisualInspection(-1, 0));
    }
    res.data = out;
    res.imageAttachments = attachments;
    return res;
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
                     "(undoable) when it is empty; otherwise the finished "
                     "build is staged and the user confirms placement via a "
                     "chat card (staged=true, stagedId returned). On failure "
                     "returns structured stderr and line number for "
                     "self-repair."),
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
      // Synchronous headless execution always imports the finished model.
      [this, validateCadBuildArgs, importFinishedBuild](const QJsonObject &args) -> AppToolResult {
        ValidatedCadBuildArgs parsed;
        if (const auto err = validateCadBuildArgs(args, &parsed))
          return AppToolResult::failure(*err);

        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        CadBuildResult buildRes =
            cad_->executeScript(parsed.script, parsed.name, parsed.overrides,
                                parsed.stlTol, 0.1, false, parsed.engine);
        if (!buildRes.ok) {
          AppToolResult fail = AppToolResult::failure(buildRes.error);
          fail.data = buildRes.toJson();
          return fail;
        }
        AppToolResult res = importFinishedBuild(buildRes, parsed.script, parsed.plate);
        res.data.insert(QStringLiteral("staged"), false);
        return res;
      },
      // Async handler (native chat and MCP): the sandbox subprocess runs on
      // the global thread pool via executeScriptAsync, so the GUI thread
      // never freezes while build123d / Three.js + Manifold3D works; the
      // completion (and `done`) is delivered back on the GUI thread by the
      // service's QMetaObject::invokeMethod hop. Guard the commit itself;
      // checking only done() would still allow a stale import or staging.
      [this, prepare, validateCadBuildArgs, resolveFinishedBuild](
          const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        ValidatedCadBuildArgs parsed;
        if (const auto err = validateCadBuildArgs(args, &parsed)) {
          done(AppToolResult::failure(*err));
          return;
        }
        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        // Capture the scene identity at dispatch; the completion rejects
        // (project switch) or degrades to staging (mid-run topology change)
        // when it no longer matches, so a finished build can never land in
        // a scene its caller did not see.
        parsed.cadEpoch = cad_->projectEpoch();
        parsed.targetPrintIndex = project_->platePrintIndex(parsed.plate);
        parsed.plateCountAtDispatch = project_->plateCount();
        parsed.modelCountAtDispatch = project_->modelCount();
        parsed.plateObjectCountAtDispatch = project_->plateObjectCount(parsed.plate);
        prepare(parsed.engine, guard, done, [this, parsed, guard, done, resolveFinishedBuild] {
          cad_->executeScriptAsync(
              parsed.script, parsed.name, parsed.overrides, parsed.stlTol, 0.1,
              false, parsed.engine,
              [guard, resolveFinishedBuild, done, parsed, project = QPointer(project_),
               editor = QPointer(editor_)](const CadBuildResult &buildRes) {
                if (!guard())
                  return;
                if (!project || !editor) {
                  done(AppToolResult::failure(QStringLiteral("CAD workspace unavailable")));
                  return;
                }
                done(resolveFinishedBuild(buildRes, parsed.script, parsed.plate,
                                          parsed));
              });
        });
      }});

  // Shared cad_update_params post-sandbox tail: apply the mesh in-place
  // (undoable) and attach the updated 4-view visual inspection.
  auto applyCadUpdate = [this, buildVisualInspection](
                            const CadParametricRecord &rec, int objIdx,
                            const CadBuildResult &buildResIn) -> AppToolResult {
    CadBuildResult buildRes = buildResIn;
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
    // Report the record's own (undo-aware) identity — applyCadParametricMeshUpdate
    // stores undoObjectId in the record so binding survives deep restores.
    const quint64 stableId =
        updatedOpt.has_value() && updatedOpt->stableId != 0
            ? updatedOpt->stableId
            : (objIdx >= 0 && objIdx < project_->modelCount()
                   ? project_->undoObjectId(objIdx)
                   : 0);
    QJsonObject out = buildRes.toJson();
    out.insert(QStringLiteral("cadId"), rec.cadId);
    out.insert(QStringLiteral("objectIndex"), objIdx);
    out.insert(QStringLiteral("stableId"), QString::number(stableId));
    out.insert(QStringLiteral("revision"),
               updatedOpt.has_value() ? updatedOpt->revision : rec.revision + 1);
    out.insert(QStringLiteral("undoable"), true);
    AppToolResult res = AppToolResult::success(out);
    out.insert(QStringLiteral("visualInspection"),
               buildVisualInspection(objIdx, stableId, rec.cadId, &res.imageAttachments));
    res.data = out;
    return res;
  };

  // Shared cad_update_params argument validation + PARAMS merge (cheap, GUI
  // thread, runs BEFORE the sandbox dispatch on both paths).
  auto validateCadUpdateArgs = [this](
                                   const QJsonObject &args,
                                   CadParametricRecord *recOut, int *objIdxOut,
                                   QVariantMap *mergedOut) -> std::optional<QString> {
    if (!cad_) {
      return QStringLiteral("CadParametricService unavailable (headless degraded)");
    }
    cad_->ensureFinalGeometryActive();
    const QJsonObject paramsObj = args.value(QStringLiteral("params")).toObject();
    if (paramsObj.isEmpty()) {
      return QStringLiteral(
          "params must be a non-empty object of parameter overrides");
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
      return QStringLiteral(
          "Parametric CAD record not found (provide cadId or objectIndex)");
    }

    *recOut = *recOpt;
    *objIdxOut = cad_->resolveObjectIndex(*recOut);
    if (args.contains(QStringLiteral("objectIndex"))) {
      const int explicitIdx = args.value(QStringLiteral("objectIndex")).toInt(-1);
      if (explicitIdx != *objIdxOut) {
        return QStringLiteral("objectIndex %1 does not match parametric record %2")
            .arg(explicitIdx)
            .arg(recOut->cadId);
      }
    }
    if (*objIdxOut < 0 || *objIdxOut >= project_->modelCount()) {
      return QStringLiteral(
          "Parametric object is no longer present in the scene (deleted or undone)");
    }

    QVariantMap merged = recOut->params;
    const QVariantMap incoming = paramsObj.toVariantMap();
    for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
      if (!merged.contains(it.key())) {
        return QStringLiteral("Unknown parameter '%1' for parametric model '%2'")
            .arg(it.key(), recOut->name);
      }
      merged.insert(it.key(), it.value());
    }
    *mergedOut = merged;
    return std::nullopt;
  };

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
      [this, applyCadUpdate, validateCadUpdateArgs](const QJsonObject &args) -> AppToolResult {
        CadParametricRecord rec;
        int objIdx = -1;
        QVariantMap merged;
        if (const auto err = validateCadUpdateArgs(args, &rec, &objIdx, &merged))
          return AppToolResult::failure(*err);
        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        CadBuildResult buildRes = cad_->executeScript(
            rec.script, rec.name, merged, 0.005, 0.1, false, rec.engine);
        return applyCadUpdate(rec, objIdx, buildRes);
      },
      // Async handler (native chat and MCP): the PARAMS rebuild re-runs the
      // sandbox subprocess off the GUI thread; the in-place mesh apply happens
      // in the GUI-thread completion, only while this request is active.
      [this, prepare, applyCadUpdate, validateCadUpdateArgs](
          const QJsonObject &args, std::function<void(AppToolResult)> done, ToolCallGuard guard) {
        CadParametricRecord rec;
        int objIdx = -1;
        QVariantMap merged;
        if (const auto err = validateCadUpdateArgs(args, &rec, &objIdx, &merged)) {
          done(AppToolResult::failure(*err));
          return;
        }
        cad_->setBedDimensions(double(editor_->bedWidth()),
                               double(editor_->bedDepth()),
                               editor_->property("printableHeight").toDouble());
        // 失效请求拒绝：捕获派发时的工程 epoch 与目标对象的裸 stableId，
        // 完成回调里复核——切了工程一律丢弃；对象索引底下换了对（用户在
        // 沙箱运行期间删除/重排了对象）也拒绝，绝不把重建写到隔壁对象上。
        const quint64 cadEpochAtDispatch = cad_->projectEpoch();
        const quint64 sceneSidAtDispatch =
            (objIdx >= 0 && objIdx < project_->modelCount())
                ? project_->objectStableId(objIdx)
                : 0;
        prepare(rec.engine, guard, done, [this, rec, merged, guard, done, objIdx, cadEpochAtDispatch, sceneSidAtDispatch, applyCadUpdate] {
          cad_->executeScriptAsync(
              rec.script, rec.name, merged, 0.005, 0.1, false, rec.engine,
              [this, guard, applyCadUpdate, rec, objIdx, cadEpochAtDispatch, target = cad_->editGuard(rec),
               sceneSidAtDispatch, done, project = QPointer(project_),
               editor = QPointer(editor_)](const CadBuildResult &buildRes) {
                if (!guard())
                  return;
                if (!project || !editor) {
                  done(AppToolResult::failure(QStringLiteral("CAD workspace unavailable")));
                  return;
                }
                if (cad_->projectEpoch() != cadEpochAtDispatch) {
                  done(AppToolResult::failure(QStringLiteral(
                      "Project changed while the parametric recompute was "
                      "running; the stale result was discarded")));
                  return;
                }
                if (sceneSidAtDispatch == 0 || objIdx < 0 ||
                    objIdx >= project_->modelCount() ||
                    project_->objectStableId(objIdx) != sceneSidAtDispatch) {
                  done(AppToolResult::failure(
                      QStringLiteral("Scene changed while the parametric "
                                     "recompute was running; objectIndex %1 no "
                                     "longer holds the target object — re-resolve "
                                     "and retry")
                          .arg(objIdx)));
                  return;
                }
                const auto current = cad_->recordByCadId(rec.cadId);
                if (!target() || !current || current->revision != rec.revision || current->stableId != rec.stableId
                    || cad_->resolveObjectIndex(*current) != objIdx) {
                  done(AppToolResult::failure(QStringLiteral("Parametric record changed during recompute")));
                  return;
                }
                auto ready = buildRes;
                ready.canCommit = [guard, target] { return guard() && target(); };
                done(applyCadUpdate(rec, objIdx, ready));
              }, true);
        });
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
