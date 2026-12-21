#include "CliRunner.h"
#include "core/util/ExportFile.h"
#include "core/services/CadArchiveBindings.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/SliceArtifactExtractor.h"  // Batch 4A slice_info hand-off
#include "core/services/PresetService.h"
#include "core/util/PrintableArea.h" // owzx::flatPointCoordsString (XxY preset points)
#include "core/util/ProjectConfigOverlay.h"
#include "core/util/RuntimeResources.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QTextStream>
#include <QFileInfo>
#include <QEventLoop>
#include <QDir>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <utility>

#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/GCode/GCodeProcessor.hpp>

// Upstream error codes (libslic3r/Utils.hpp)
#define CLI_SUCCESS                 0
#define CLI_INVALID_PARAMS          -2
#define CLI_FILE_NOTFOUND           -3
#define CLI_CONFIG_FILE_ERROR       -5
#define CLI_DATA_FILE_ERROR         -6
#define CLI_SLICING_ERROR           -100

namespace {
// Resolve a bed within each layer so a legacy bed_shape override can replace
// a lower-priority printable_area without ever reaching the engine as a key.
std::optional<QHash<QString, QVariant>> buildMergedPresetConfig(
    const QVariantMap &project, const QVariantList &embedded,
    const QHash<QString, QVariant> &settings, const QHash<QString, QString> &overrides)
{
    QHash<QString, QVariant> merged;
    const auto area = QStringLiteral("printable_area");
    const auto legacy = QStringLiteral("bed_shape");
    const auto apply = [&](auto &target, const auto &layer) {
        for (auto it = layer.cbegin(); it != layer.cend(); ++it)
            if (it.key() != area && it.key() != legacy)
                target.insert(it.key(), it.value());
        for (const auto &key : {area, legacy}) {
            const auto it = layer.constFind(key);
            if (it != layer.cend() && !owzx::printableAreaPointsMm(QVariant(it.value())).isEmpty()) {
                target.insert(area, it.value());
                break;
            }
        }
    };
    // Resolve names within the highest layer that names each category.
    // Aliases from a lower layer otherwise win again after saving a 3MF.
    QVariantMap authored;
    apply(authored, project);
    // Only explicit CLI options and --load-settings supply executable commands.
    if (authored.remove(QStringLiteral("post_process")))
        QTextStream(stderr) << "Ignored project post-processing scripts. Use --load-settings for trusted scripts.\n";
    const auto overlay = [&](const auto &layer) {
        const auto replaceSelection = [&](std::initializer_list<QString> keys) {
            if (std::any_of(keys.begin(), keys.end(), [&](const QString &key) { return layer.contains(key); }))
                for (const auto &key : keys)
                    authored.remove(key);
        };
        replaceSelection({"printer_preset_id", "printer_settings_id"});
        replaceSelection({"print_preset_id", "print_settings_id"});
        replaceSelection({"filament_presets", "filament_preset_id", "filament_settings_id"});
        apply(authored, layer);
    };
    overlay(settings);
    overlay(overrides);
    PresetService presets(nullptr, PresetService::Startup::FactoryOnly);
    const auto resolvedIds = presets.applyProjectPresetSelection(authored, embedded);

    // Resolve the printer first and use its compatible process and filament.
    // The three independent category lists have unrelated vendor ordering.
    const QString printer = presets.selectedPresetForCategory(PresetService::PrinterCat);
    const QString filament = presets.selectedPresetForCategory(PresetService::FilamentCat);
    const QString process = presets.selectedPresetForCategory(PresetService::PrintCat);
    apply(merged, presets.presetValues(printer));
    apply(merged, presets.presetValues(filament));
    apply(merged, presets.presetValues(process));
    merged.insert(QStringLiteral("printer_settings_id"), printer);
    merged.insert(QStringLiteral("filament_settings_id"), QStringList{filament});
    merged.insert(QStringLiteral("filament_colour"), QStringList{presets.filamentColourForPreset(filament)});
    merged.insert(QStringLiteral("print_settings_id"), process);
    // A project's process settings and explicit CLI arrays override
    // filament defaults. Resolve every slot before applying those layers.
    const auto names = resolvedIds.value(QStringLiteral("filament_settings_id")).toStringList();
    // GCode sizes the flush matrix from colours² × nozzles. Reject oversized
    // input before constructing either the per-slot config or that matrix.
    const auto exceedsLimit = [](const char *key, qsizetype count) {
        constexpr auto limit = qsizetype(MAXIMUM_EXTRUDER_NUMBER);
        if (count <= limit)
            return false;
        QTextStream(stderr) << "Error: " << key << " has " << count
                            << " entries, maximum is " << limit << "\n";
        return true;
    };
    const auto colourKey = QStringLiteral("filament_colour");
    auto colours = PresetService::decodeFilamentSlots(authored.value(colourKey));
    const auto nozzleKey = QStringLiteral("nozzle_diameter");
    const auto diameters = authored.value(nozzleKey, merged.value(nozzleKey));
    QStringList parts;
    const auto nozzleText = owzx::formatProjectConfigArray(diameters, parts)
        ? parts.join(QLatin1Char(',')) : diameters.toString();
    // Uninstalled names can survive only in the authored settings.
    const auto materialCount = names.isEmpty()
        ? PresetService::decodeFilamentSlots(authored.value(QStringLiteral("filament_settings_id"))).size()
        : names.size();
    if (exceedsLimit("filament_settings_id", materialCount)
        || exceedsLimit("filament_colour", colours.size())
        || exceedsLimit("nozzle_diameter", nozzleText.count(QLatin1Char(',')) + 1))
        return std::nullopt;

    if (names.size() > 1) {
        OWzx::SliceConfigInputs inputs;
        inputs.mergedPresetConfig = merged;
        inputs.filamentSlotNames = names;
        for (const auto &name : names) {
            const bool known = presets.presetCategory(name) == PresetService::FilamentCat;
            inputs.filamentSlotValues.append(known ? presets.presetValues(name) : QHash<QString, QVariant>{});
            inputs.filamentSlotColours.append(known ? presets.filamentColourForPreset(name) : QString{});
        }
        apply(merged, OWzx::SliceConfigBuilder::projectFilamentValues(inputs));
        if (authored.contains(colourKey) && colours.size() < names.size()) {
            colours.append(inputs.filamentSlotColours.mid(colours.size()));
            authored.insert(colourKey, colours);
        }
    }
    merged.remove(QStringLiteral("post_process"));
    apply(merged, authored);
    apply(merged, resolvedIds);
    if (!merged.contains(area))
        merged.insert(area, QStringLiteral("0x0,220x0,220x220,0x220"));
    return merged;
}
}

CliRunner::CliRunner(QObject *parent)
    : QObject(parent)
{
}

int CliRunner::run()
{
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("EmberSlice CLI — headless slicing pipeline"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption loadOption(
        QStringLiteral("load"),
        QStringLiteral("Input file (STL/OBJ/3MF). Can be specified multiple times."),
        QStringLiteral("file"));
    QCommandLineOption loadSettingsOption(
        QStringLiteral("load-settings"),
        QStringLiteral("Preset config JSON to overlay."),
        QStringLiteral("json"));
    QCommandLineOption sliceOption(
        QStringLiteral("slice"),
        QStringLiteral("Slice all loaded models."));
    QCommandLineOption plateOption(
        QStringLiteral("plate"),
        QStringLiteral("Plate index to slice (0=all plates)."),
        QStringLiteral("n"),
        QStringLiteral("0"));
    QCommandLineOption outputDirOption(
        QStringLiteral("output-dir"),
        QStringLiteral("Output directory for G-code files."),
        QStringLiteral("dir"));
    QCommandLineOption quietOption(
        QStringLiteral("quiet"),
        QStringLiteral("Suppress progress output."));
    // Phase 241 (CLI-01): pre-slice transforms (upstream transform loop,
    // OrcaSlicer.cpp:3397-3690; semantic deltas documented in printUsage).
    QCommandLineOption arrangeOption(
        QStringLiteral("arrange"),
        QStringLiteral("Force-arrange all objects on the bed before slicing."));
    QCommandLineOption orientOption(
        QStringLiteral("orient"),
        QStringLiteral("Auto-orient all objects before slicing."));
    QCommandLineOption cutOption(
        QStringLiteral("cut"),
        QStringLiteral("Cut all objects at AXIS:POS (e.g. --cut z:10.5)."),
        QStringLiteral("axis:pos"));
    QCommandLineOption splitOption(
        QStringLiteral("split"),
        QStringLiteral("Split multi-part objects into separate objects."));
    QCommandLineOption assembleOption(
        QStringLiteral("assemble"),
        QStringLiteral("Merge all objects into one multi-part object."));
    QCommandLineOption repairOption(
        QStringLiteral("repair"),
        QStringLiteral("Repair mesh errors on every object."));
    QCommandLineOption scaleToFitOption(
        QStringLiteral("scale-to-fit"),
        QStringLiteral("Uniformly scale objects to fit X,Y,Z mm (e.g. 100,100,100)."),
        QStringLiteral("x,y,z"));
    // Phase 241 (CLI-02): exports (upstream export_stl bool / export_3mf
    // file / export_slicedata dir, PrintConfig.cpp:7006-7029).
    QCommandLineOption exportStlOption(
        QStringLiteral("export-stl"),
        QStringLiteral("Export all objects as one merged STL (upstream export_stl)."));
    QCommandLineOption export3mfOption(
        QStringLiteral("export-3mf"),
        QStringLiteral("Export the project as 3MF."),
        QStringLiteral("file"),
        QStringLiteral("output.3mf"));
    QCommandLineOption exportSlicedataOption(
        QStringLiteral("export-slicedata"),
        QStringLiteral("Export slicing data (cached_data JSON per plate). Requires --slice."),
        QStringLiteral("dir"),
        QStringLiteral("cached_data"));
    QCommandLineOption loadSlicedataOption(
        QStringLiteral("load-slicedata"),
        QStringLiteral("Load cached slicing data from directory (falls back to normal slicing). Requires --slice."),
        QStringLiteral("dir"),
        QStringLiteral("cached_data"));
    QCommandLineOption exportGcode3mfOption(
        QStringLiteral("export-gcode3mf"),
        QStringLiteral("Directory for per-plate .gcode.3mf sliced files. Requires --slice."),
        QStringLiteral("dir"));

    parser.addOption(loadOption);
    parser.addOption(loadSettingsOption);
    parser.addOption(sliceOption);
    parser.addOption(plateOption);
    parser.addOption(outputDirOption);
    parser.addOption(quietOption);
    parser.addOption(arrangeOption);
    parser.addOption(orientOption);
    parser.addOption(cutOption);
    parser.addOption(splitOption);
    parser.addOption(assembleOption);
    parser.addOption(repairOption);
    parser.addOption(scaleToFitOption);
    parser.addOption(exportStlOption);
    parser.addOption(export3mfOption);
    parser.addOption(exportSlicedataOption);
    parser.addOption(loadSlicedataOption);
    parser.addOption(exportGcode3mfOption);

    // Phase 241 (CLI-02): arbitrary `--key value` PrintConfig overrides.
    // QCommandLineParser rejects unknown long options, so unrecognized
    // `--key value` tokens are extracted from the raw argv FIRST (upstream
    // boost::program_options allow_unregistered semantics) and validated
    // against the DynamicPrintConfig schema.
    QStringList knownOptions = {
        QStringLiteral("load"), QStringLiteral("load-settings"),
        QStringLiteral("slice"), QStringLiteral("plate"),
        QStringLiteral("output-dir"), QStringLiteral("quiet"),
        QStringLiteral("arrange"), QStringLiteral("orient"),
        QStringLiteral("cut"), QStringLiteral("split"),
        QStringLiteral("assemble"), QStringLiteral("repair"),
        QStringLiteral("scale-to-fit"), QStringLiteral("export-stl"),
        QStringLiteral("export-3mf"), QStringLiteral("export-slicedata"),
        QStringLiteral("load-slicedata"), QStringLiteral("export-gcode3mf"),
        QStringLiteral("help"), QStringLiteral("version"),
        QStringLiteral("h"), QStringLiteral("v"),
    };
    QStringList filteredArgs;
    if (!extractConfigOverrides(QCoreApplication::arguments(), knownOptions, filteredArgs))
        return CLI_INVALID_PARAMS;

    if (!parser.parse(filteredArgs)) {
        QTextStream err(stderr);
        err << "Error: " << parser.errorText() << "\n\n";
        parser.showHelp(CLI_INVALID_PARAMS);
    }

    // --help and --version exit immediately
    if (parser.isSet(QStringLiteral("help"))) {
        parser.showHelp();
        return CLI_SUCCESS;
    }
    if (parser.isSet(QStringLiteral("version"))) {
        parser.showVersion();
        return CLI_SUCCESS;
    }

    // Collect parsed values
    loadFiles_ = parser.values(loadOption);
    loadSettingsPath_ = parser.value(loadSettingsOption);
    doSlice_ = parser.isSet(sliceOption);
    bool plateOk = false;
    plateIndex_ = parser.value(plateOption).toInt(&plateOk);
    if (!plateOk || plateIndex_ < 0) {
        QTextStream err(stderr);
        err << "Error: --plate expects a non-negative integer\n";
        return CLI_INVALID_PARAMS;
    }
    outputDir_ = parser.value(outputDirOption);
    quiet_ = parser.isSet(quietOption);
    arrange_ = parser.isSet(arrangeOption);
    orient_ = parser.isSet(orientOption);
    split_ = parser.isSet(splitOption);
    assemble_ = parser.isSet(assembleOption);
    repair_ = parser.isSet(repairOption);
    exportStl_ = parser.isSet(exportStlOption);
    // NOTE: --export-3mf / --export-slicedata carry upstream default values
    // ("output.3mf" / "cached_data"), so parser.value() is non-empty even
    // when the flag is absent — gate on isSet() (upstream PrintConfig.cpp:
    // 7006-7029 declares the defaults; the ACTION only runs when set).
    if (parser.isSet(export3mfOption))
        export3mfPath_ = parser.value(export3mfOption);
    if (parser.isSet(exportSlicedataOption))
        exportSlicedataDir_ = parser.value(exportSlicedataOption);
    if (parser.isSet(loadSlicedataOption))
        loadSlicedataDir_ = parser.value(loadSlicedataOption);
    if (parser.isSet(exportGcode3mfOption))
        exportGcode3mfDir_ = parser.value(exportGcode3mfOption);
    // Upstream pairing guards (OrcaSlicer.cpp:6306-6322, 6433-6443):
    // load+export together is an error; both require slicing.
    if (!loadSlicedataDir_.isEmpty() && !exportSlicedataDir_.isEmpty()) {
        QTextStream err(stderr);
        err << "Error: should not set load_slicedata and export_slicedata together.\n";
        return CLI_INVALID_PARAMS;
    }
    if (!loadSlicedataDir_.isEmpty() && !doSlice_) {
        QTextStream err(stderr);
        err << "Error: --load-slicedata requires --slice\n";
        return CLI_INVALID_PARAMS;
    }
    if (!exportGcode3mfDir_.isEmpty() && !doSlice_) {
        QTextStream err(stderr);
        err << "Error: --export-gcode3mf requires --slice\n";
        return CLI_INVALID_PARAMS;
    }
    if (parser.isSet(scaleToFitOption)) {
        const QStringList parts = parser.value(scaleToFitOption).split(
            QLatin1Char(','), Qt::SkipEmptyParts);
        if (parts.size() != 3) {
            QTextStream err(stderr);
            err << "Error: --scale-to-fit expects X,Y,Z (e.g. 100,100,100)\n";
            return CLI_INVALID_PARAMS;
        }
        bool xOk = false;
        bool yOk = false;
        bool zOk = false;
        scaleToFitX_ = parts.at(0).toDouble(&xOk);
        scaleToFitY_ = parts.at(1).toDouble(&yOk);
        scaleToFitZ_ = parts.at(2).toDouble(&zOk);
        if (!xOk || !yOk || !zOk
            || !std::isfinite(scaleToFitX_) || !std::isfinite(scaleToFitY_)
            || !std::isfinite(scaleToFitZ_)
            || scaleToFitX_ <= 0 || scaleToFitY_ <= 0 || scaleToFitZ_ <= 0) {
            // Upstream: "--scale-to-fit requires a positive volume"
            // (OrcaSlicer.cpp:3591).
            QTextStream err(stderr);
            err << "Error: --scale-to-fit requires a positive volume\n";
            return CLI_INVALID_PARAMS;
        }
        scaleToFit_ = true;
    }
    if (parser.isSet(cutOption)) {
        // --cut <axis>:<position>; axis x/y/z (0-based service axis 0/1/2).
        const QString value = parser.value(cutOption);
        const int sep = value.indexOf(QLatin1Char(':'));
        if (sep <= 0 || sep + 1 >= value.size()) {
            QTextStream err(stderr);
            err << "Error: --cut expects <axis>:<position> (e.g. z:10.5)\n";
            return CLI_INVALID_PARAMS;
        }
        const QString axis = value.left(sep).toLower();
        bool posOk = false;
        const double pos = value.mid(sep + 1).toDouble(&posOk);
        if (!posOk || !std::isfinite(pos)) {
            QTextStream err(stderr);
            err << "Error: --cut position must be a finite number\n";
            return CLI_INVALID_PARAMS;
        }
        if (axis == QLatin1String("x"))
            cutAxis_ = 0;
        else if (axis == QLatin1String("y"))
            cutAxis_ = 1;
        else if (axis == QLatin1String("z"))
            cutAxis_ = 2;
        else {
            QTextStream err(stderr);
            err << "Error: --cut axis must be x, y or z\n";
            return CLI_INVALID_PARAMS;
        }
        cutPosition_ = pos;
        cut_ = true;
    }
    if (!exportSlicedataDir_.isEmpty() && !doSlice_) {
        // Sliced data only exists after slicing (upstream pairs
        // export_slicedata with slice, OrcaSlicer.cpp:4643-4650 guards the
        // load/export pairing).
        QTextStream err(stderr);
        err << "Error: --export-slicedata requires --slice\n";
        return CLI_INVALID_PARAMS;
    }

    // No actions specified — show help
    if (loadFiles_.isEmpty() && !doSlice_ && !exportStl_
        && export3mfPath_.isEmpty() && exportSlicedataDir_.isEmpty()
        && loadSlicedataDir_.isEmpty() && exportGcode3mfDir_.isEmpty()) {
        parser.showHelp(CLI_SUCCESS);
    }

    // Slice without any loaded files — error
    if (doSlice_ && loadFiles_.isEmpty()) {
        QTextStream err(stderr);
        err << "Error: --slice requires at least one --load file\n";
        return CLI_INVALID_PARAMS;
    }

    // libslic3r finishes removing 3MF recovery files in a GUI callback that
    // the CLI never runs. Construct our private root before the engine's
    // function-static backup manager so its thread joins before cleanup.
    static QTemporaryDir engineTemp(QDir::temp().absoluteFilePath("owzx-cli-XXXXXX"));
    if (!engineTemp.isValid()) {
        QTextStream(stderr) << "Error: cannot create engine temporary directory: "
                            << engineTemp.errorString() << '\n';
        return CLI_DATA_FILE_ERROR;
    }
    OWzx::initializeEnginePaths(engineTemp.path());

    projectService_ = new ProjectService(this);
    sliceService_ = new SliceService(projectService_, this);
    // Headless CLI does not render a GUI preview; skip off-thread preview
    // package construction to avoid extra CPU and memory overhead.
    sliceService_->setBuildPreviewPackageEnabled(false);

    // Capture project preset selection and embedded presets synchronously when
    // a project archive replaces the scene. Merging a subsequent STL/OBJ into
    // that scene does not emit projectPresetsLoaded and preserves them.
    connect(projectService_, &ProjectService::projectPresetsLoaded,
            this, [this]() {
        projectPresetSelection_ = projectService_->takeProjectPresetSelection();
        projectEmbeddedPresets_ = projectService_->takeProjectEmbeddedPresets();
    });

    // Load models (async)
    int loadResult = loadAndPrintInfo();
    if (loadResult != CLI_SUCCESS)
        return loadResult;

    // Freeze one snapshot before transforms. Arrangement and slicing must
    // see the same bed even if the settings file changes during the run.
    if (doSlice_ || arrange_ || !export3mfPath_.isEmpty()) {
        QHash<QString, QVariant> settings;
        if (!loadSettingsPath_.isEmpty() && !loadSettingsJson(loadSettingsPath_, settings))
            return CLI_CONFIG_FILE_ERROR;
        auto config = buildMergedPresetConfig(
            projectPresetSelection_, projectEmbeddedPresets_, settings, configOverrides_);
        if (!config)
            return CLI_CONFIG_FILE_ERROR;
        // OrcaSlicer applies explicit options last, after each plate config.
        // Remove only shadowed entries in this private CLI project so slicing
        // and exporting a new 3MF preserve the same effective precedence.
        const auto removeShadowed = [this](const auto &options) {
            for (int plate = 0; plate < projectService_->plateCount(); ++plate)
                for (auto it = options.cbegin(); it != options.cend(); ++it)
                    projectService_->resetPlateScopedOptionValue(plate, it.key());
        };
        removeShadowed(settings);
        removeShadowed(configOverrides_);
        mergedConfig_ = std::move(*config);
    }

    // Phase 241 (CLI-01): pre-slice transforms run after loading, before
    // slicing/exporting (upstream order: load -> transforms -> slice/export).
    int transformResult = applyTransforms();
    if (transformResult != CLI_SUCCESS)
        return transformResult;

    // Slice pipeline
    QHash<int, QString> slicedGcodes;
    if (doSlice_) {
        const int sliceResult = runSlice(&slicedGcodes);
        if (sliceResult != CLI_SUCCESS)
            return sliceResult;
    }

    // Phase 241 (CLI-02): exports run post-load (and post-slice for
    // slicedata, which consumes the per-plate gcode paths).
    return runExports(slicedGcodes);
}

void CliRunner::printUsage()
{
    QTextStream out(stdout);
    out << "Usage: owzx-cli [options]\n\n"
        << "Options:\n"
        << "  --load <file>           Input file (STL/OBJ/3MF)\n"
        << "  --load-settings <json>  Preset config JSON\n"
        << "  --slice                 Slice loaded models\n"
        << "  --plate <n>             Plate index (0=all)\n"
        << "  --output-dir <dir>      Output directory\n"
        << "  --arrange               Force-arrange all objects\n"
        << "  --orient                Auto-orient all objects\n"
        << "  --cut <axis:pos>        Cut objects at axis x/y/z position (mm)\n"
        << "  --split                 Split multi-part objects\n"
        << "  --assemble              Merge objects into one\n"
        << "  --repair                Repair mesh errors\n"
        << "  --scale-to-fit <x,y,z>  Uniformly scale to fit X,Y,Z mm\n"
        << "  --export-stl            Export merged STL (input basename)\n"
        << "  --export-3mf <file>     Export project 3MF\n"
        << "  --export-slicedata <dir> Export slicing data cached_data (needs --slice)\n"
        << "  --load-slicedata <dir>   Load cached slicing data (needs --slice)\n"
        << "  --export-gcode3mf <dir>  Per-plate .gcode.3mf files (needs --slice)\n"
        << "  --<key> <value>         PrintConfig override (e.g. --layer_height 0.3)\n"
        << "  --quiet                 Suppress progress\n"
        << "  --help                  Show this help\n"
        << "  --version               Show version\n";
}

int CliRunner::applyTransforms()
{
    QTextStream out(stdout);
    const int modelCount = projectService_->modelCount();
    if (modelCount <= 0)
        return CLI_SUCCESS; // nothing loaded, nothing to transform

    // Phase 241 (CLI-01): assemble merges every object into one multi-part
    // object (upstream transform "assemble", OrcaSlicer.cpp:3409-3432). With
    // fewer than two objects there is nothing to merge — the service
    // requires >= 2, so a single object is an honest no-op.
    if (assemble_) {
        if (modelCount >= 2) {
            QList<int> indices;
            for (int i = 0; i < modelCount; ++i)
                indices.append(i);
            if (!projectService_->assembleObjects(indices)) {
                QTextStream err(stderr);
                err << "Error: --assemble failed\n";
                return CLI_INVALID_PARAMS;
            }
            if (!quiet_)
                out << "Assembled " << modelCount << " object(s)\n";
        } else if (!quiet_) {
            out << "Assemble: only one object loaded, nothing to merge\n";
        }
    }

    // Orient (upstream "orient" force-flag, OrcaSlicer.cpp:3466-3493).
    if (orient_) {
        const int count = projectService_->modelCount();
        for (int i = 0; i < count; ++i) {
            if (!projectService_->orientObject(i)) {
                QTextStream err(stderr);
                err << "Error: --orient failed on object " << i << "\n";
                return CLI_INVALID_PARAMS;
            }
        }
        if (!quiet_)
            out << "Oriented " << count << " object(s)\n";
    }

    // Cut (upstream REJECTS --cut: "Cut operation is not supported yet",
    // OrcaSlicer.cpp:3599-3600. OWzx has a real cut service
    // (ProjectService::cutObject), so --cut is wired here — documented
    // superset of upstream).
    if (cut_) {
        int count = projectService_->modelCount();
        // cutObject appends the new part; cut every ORIGINAL object once
        // (keepMode 0 = keep both halves, matching upstream ModelObjectCut-
        // Attribute::KeepUpper|KeepLower).
        for (int i = 0; i < count; ++i) {
            if (projectService_->cutObject(i, cutAxis_, cutPosition_, 0) < 0) {
                QTextStream err(stderr);
                err << "Error: --cut failed on object " << i << "\n";
                return CLI_INVALID_PARAMS;
            }
        }
        if (!quiet_)
            out << "Cut " << count << " object(s) at "
                << (cutAxis_ == 0 ? "x" : cutAxis_ == 1 ? "y" : "z")
                << "=" << cutPosition_ << " mm\n";
    }

    // Split (upstream "split", OrcaSlicer.cpp:3672-3680).
    if (split_) {
        int count = projectService_->modelCount();
        int totalNew = 0;
        for (int i = count - 1; i >= 0; --i) {
            const QList<int> created = projectService_->splitObject(i);
            totalNew += created.size();
        }
        if (!quiet_)
            out << "Split created " << totalNew << " new object(s)\n";
    }

    // Repair (upstream notes models are repaired by default and its
    // --repair is a no-op, OrcaSlicer.cpp:3681-3684; OWzx has a real
    // fixMesh service, so the flag performs an explicit repair pass).
    if (repair_) {
        const int count = projectService_->modelCount();
        int repaired = 0;
        for (int i = 0; i < count; ++i) {
            if (projectService_->fixMesh(i))
                ++repaired;
        }
        if (!quiet_)
            out << "Repaired " << repaired << "/" << count << " object(s)\n";
    }

    // Scale-to-fit (upstream "scale_to_fit" Point3 target, OrcaSlicer.cpp:
    // 3588-3599: uniform min-ratio scale via ModelObject::scale_to_fit).
    if (scaleToFit_) {
        const int count = projectService_->modelCount();
        for (int i = 0; i < count; ++i) {
            // selectionWorldBoundingBox reports GL axes (x, z-up swap):
            // glX = sizeX, glY = sizeZ, glZ = sizeY.
            const QVariantMap box =
                projectService_->selectionWorldBoundingBox(QList<int>{i});
            if (box.isEmpty())
                continue;
            const double sx = box.value(QStringLiteral("maxX")).toDouble()
                              - box.value(QStringLiteral("minX")).toDouble();
            const double sy = box.value(QStringLiteral("maxY")).toDouble()
                              - box.value(QStringLiteral("minY")).toDouble();
            const double sz = box.value(QStringLiteral("maxZ")).toDouble()
                              - box.value(QStringLiteral("minZ")).toDouble();
            if (sx <= 0 || sy <= 0 || sz <= 0)
                continue;
            const double factor = std::min(scaleToFitX_ / sx,
                                           std::min(scaleToFitY_ / sz,
                                                    scaleToFitZ_ / sy));
            if (factor <= 0)
                continue;
            const QVector3D scale = projectService_->objectScale(i);
            projectService_->setObjectScale(
                i, float(scale.x() * factor), float(scale.y() * factor),
                float(scale.z() * factor));
        }
        if (!quiet_)
            out << "Scaled " << count << " object(s) to fit "
                << scaleToFitX_ << "," << scaleToFitY_ << "," << scaleToFitZ_
                << " mm\n";
    }

    // Arrange LAST so the transformed geometry lays out cleanly (upstream
    // runs arrange after the transform loop too, OrcaSlicer.cpp:3693+).
    // An unplaceable item is NOT fatal: arrangeObjects keeps the original
    // coordinates in that case (tolerant vfn, mirrors upstream ArrangeJob
    // which retains positions when bed_idx < 0) — report and continue.
    if (arrange_) {
        const QString printableArea =
            owzx::flatPointCoordsString(owzx::printableAreaPointsMm(mergedConfig_));
        if (!quiet_)
            out << "Arrange bed: " << printableArea << "\n";
        const bool placed = projectService_->arrangeObjects(
            5.0f, /*allowRotation=*/false, /*alignY=*/false,
            printableArea);
        if (!quiet_)
            out << (placed ? QStringLiteral("Arranged objects\n")
                           : QStringLiteral(
                                 "Arrange: some objects did not fit the bed, "
                                 "original positions kept\n"));
    }

    return CLI_SUCCESS;
}

int CliRunner::runExports(const QHash<int, QString> &slicedGcodes)
{
    QTextStream out(stdout);
    QString outDir = outputDir_.isEmpty()
                         ? QCoreApplication::applicationDirPath()
                         : outputDir_;
    QDir().mkpath(outDir);

    // Keep the merged export's first-input stem. The service allocates a
    // numbered name if that would overwrite the input or an earlier export.
    if (exportStl_) {
        const QString baseName = loadFiles_.isEmpty()
                                     ? QStringLiteral("output")
                                     : QFileInfo(loadFiles_.first()).completeBaseName();
        const QString stlPath = projectService_->exportStlToDirectory(outDir, baseName);
        if (stlPath.isEmpty()) {
            QTextStream err(stderr);
            err << "Error: --export-stl failed to write: "
                << QDir(outDir).filePath(baseName + QStringLiteral(".stl"))
                << ": " << projectService_->lastError() << "\n";
            return CLI_DATA_FILE_ERROR;
        }
        if (!quiet_)
            out << "STL written: " << stlPath << "\n";
    }

    // --export-3mf: full project 3MF (upstream export_3mf, PrintConfig.cpp:
    // 7001-7005).
    if (!export3mfPath_.isEmpty()) {
        // Write the full effective slice config into Metadata/project_settings.config
        // through the shared overlay serializer, and re-embed any project presets
        // loaded from an input 3MF.
        QVariantMap overlay;
        owzx::appendProjectConfigOverlay(overlay, mergedConfig_);
        projectService_->setProjectEmbeddedPresets(projectEmbeddedPresets_);
        projectService_->setProjectConfigOverlay(overlay);
        QString target = export3mfPath_;
        if (QFileInfo(target).isRelative())
            target = outDir + QStringLiteral("/") + target;
        if (!projectService_->saveProjectAs(target)) {
            QTextStream err(stderr);
            err << "Error: --export-3mf failed to write: " << target << "\n";
            return CLI_DATA_FILE_ERROR;
        }
        if (!quiet_)
            out << "3MF written: " << target << "\n";
    }

    // --export-gcode3mf: per-plate .gcode.3mf sliced files (the former
    // --export-slicedata behavior, renamed so --export-slicedata matches
    // upstream cached_data semantics).
    if (!exportGcode3mfDir_.isEmpty()) {
        QDir().mkpath(exportGcode3mfDir_);
        if (slicedGcodes.isEmpty()) {
            QTextStream err(stderr);
            err << "Error: --export-gcode3mf found no sliced plates "
                   "(requires --slice)\n";
            return CLI_SLICING_ERROR;
        }
        const QString baseName = loadFiles_.isEmpty()
                                     ? QStringLiteral("output")
                                     : QFileInfo(loadFiles_.first()).completeBaseName();
        // Batch 4A (slice_info): carry the slice-time capture so the CLI's
        // .gcode.3mf archives carry the same slice_info.config metadata the
        // GUI export writes (upstream CLI export path reads the same
        // background-process slice results).
        QMap<int, OWzx::PlateSliceExportInfo> sliceInfoByPlate =
            sliceService_ ? sliceService_->plateSliceInfos()
                          : QMap<int, OWzx::PlateSliceExportInfo>{};
        // These paths already contain the post-processed exports. Keep the
        // slice metadata, but never run the scripts again while packing.
        for (auto &info : sliceInfoByPlate)
            info.postProcessScripts.clear();
        for (auto it = slicedGcodes.constBegin(); it != slicedGcodes.constEnd(); ++it) {
            const QString dest = OWzx::availableExportPath(QDir(exportGcode3mfDir_),
                baseName + QStringLiteral("_plate%1").arg(it.key() + 1), QStringLiteral(".gcode.3mf"));
            if (!projectService_->exportGcode3mf(it.key(), dest, it.value(),
                                                 sliceInfoByPlate)) {
                QTextStream err(stderr);
                err << "Error: --export-gcode3mf failed for plate "
                    << (it.key() + 1) << "\n";
                return CLI_SLICING_ERROR;
            }
            if (!quiet_)
                out << "Sliced data written: " << dest << "\n";
        }
    }

    return CLI_SUCCESS;
}

int CliRunner::loadAndPrintInfo()
{
    QTextStream out(stdout);

    for (const QString &filePath : loadFiles_) {
        QFileInfo fi(filePath);
        if (!fi.exists()) {
            QTextStream err(stderr);
            err << "Error: file not found: " << filePath << "\n";
            return CLI_FILE_NOTFOUND;
        }

        if (!quiet_) {
            out << "Loading: " << filePath << " ...\n";
            out.flush();
        }

        // loadFile() may reject synchronously (returning false) or emit
        // loadFinished either synchronously or asynchronously.
        bool loadDone = false;
        bool loadOk = false;
        QString loadError;
        QEventLoop loop;
        connect(projectService_, &ProjectService::loadFinished,
                &loop, [&](bool ok, const QString &message) {
            loadDone = true;
            loadOk = ok;
            loadError = message;
            if (loop.isRunning())
                loop.quit();
        });

        const bool loadStarted = projectService_->loadFile(fi.absoluteFilePath());
        if (!loadStarted) {
            if (!loadDone)
                loadError = projectService_->lastError();
        } else if (!loadDone) {
            if (projectService_->loading()) {
                loop.exec();
            } else {
                loadError = projectService_->lastError().isEmpty()
                    ? QStringLiteral("load did not start")
                    : projectService_->lastError();
            }
        }

        if (!loadOk) {
            QTextStream err(stderr);
            err << "Error: failed to load: " << filePath;
            if (!loadError.isEmpty())
                err << ": " << loadError;
            err << "\n";
            return CLI_DATA_FILE_ERROR;
        }
        if (!export3mfPath_.isEmpty() && !projectService_->lastImportMergedIntoScene())
            OWzx::CadArchiveBindings::attachForExport(*projectService_, fi.absoluteFilePath());
    }

    if (!quiet_) {
        out << "Objects: " << projectService_->modelCount() << "\n";
        out << "Plates:  " << projectService_->plateCount() << "\n";
        const QStringList names = projectService_->objectNames();
        for (int i = 0; i < names.size(); ++i) {
            out << "  [" << i << "] " << names.at(i) << "\n";
        }
    }

    return CLI_SUCCESS;
}

int CliRunner::runSlice(QHash<int, QString> *slicedGcodes)
{
    QTextStream out(stdout);

    if (!quiet_) {
        if (!loadSettingsPath_.isEmpty())
            out << "Settings overlay: " << loadSettingsPath_ << "\n";
        for (auto it = configOverrides_.constBegin();
             it != configOverrides_.constEnd(); ++it)
            out << "Config override: " << it.key() << "=" << it.value() << "\n";
        out << "Preset config: " << mergedConfig_.size() << " keys\n";
        out.flush();
    }

    // Resolve output directory
    QString outDir = outputDir_.isEmpty()
                         ? QCoreApplication::applicationDirPath()
                         : outputDir_;
    QDir().mkpath(outDir);

    // v5.16 (CIRC-07): --plate 0 (the default) now genuinely slices ALL
    // printable plates, one G-code file per plate, matching the declared help
    // (upstream slices every plate by default). --plate N stays 1-based
    // single-plate slicing.
    const int plateCount = projectService_->plateCount();
    QList<int> plateQueue;
    if (plateIndex_ > 0) {
        if (plateIndex_ - 1 >= plateCount) {
            QTextStream err(stderr);
            err << "Error: plate index " << plateIndex_ << " out of range (1.."
                << plateCount << ")\n";
            return CLI_INVALID_PARAMS;
        }
        plateQueue.append(plateIndex_ - 1);
    } else {
        for (int p = 0; p < plateCount; ++p) {
            if (projectService_->isPlatePrintable(p))
                plateQueue.append(p);
            else if (!quiet_)
                out << "Skipping non-printable plate " << (p + 1) << "\n";
        }
    }
    if (plateQueue.isEmpty()) {
        QTextStream err(stderr);
        err << "Error: no printable plates to slice\n";
        return CLI_SLICING_ERROR;
    }

    sliceService_->setLoadCachedDataDir(loadSlicedataDir_);
    // export_cached_data creates only the per-plate leaf directory.
    if (!exportSlicedataDir_.isEmpty())
        QDir().mkpath(exportSlicedataDir_);

    // Connect progress once for the whole queue
    if (!quiet_) {
        connect(sliceService_, &SliceService::progressUpdated,
                this, [this](int percent, const QString &label) {
            QTextStream out(stdout);
            out << "  [" << percent << "%] " << label << "\n";
            out.flush();
        });
    }

    sliceService_->setMergedPresetConfig(mergedConfig_);
    for (int plate : plateQueue) {
        projectService_->setCurrentPlateIndex(plate);

        if (!quiet_) {
            out << "Slicing plate " << (plate + 1) << " of " << plateCount << "\n";
            out << "  Model count: " << projectService_->modelCount() << "\n";
            out.flush();
        }

        // Fresh event loop per plate; its connections die with it.
        // startSlice() can fail or complete synchronously before loop.exec().
        bool sliceDone = false;
        int sliceExitCode = CLI_SLICING_ERROR;
        QString sliceError;
        QEventLoop loop;
        connect(sliceService_, &SliceService::sliceFinished,
                &loop, [&](const QString &estimatedTime) {
            sliceDone = true;
            sliceExitCode = CLI_SUCCESS;
            if (!quiet_) {
                QTextStream out(stdout);
                if (!loadSlicedataDir_.isEmpty()) {
                    const auto steps = sliceService_->plateStepTimeline(plate);
                    const bool hit = std::any_of(steps.begin(), steps.end(), [](const auto &step) {
                        return step.key == QStringLiteral("cache_hit");
                    });
                    out << (hit ? "Verified cached layers" : "Cached slice data not usable — slicing normally") << "\n";
                }
                out << "Slice complete: " << estimatedTime << "\n";
                out << "  Weight: " << sliceService_->resultWeightLabel() << "\n";
                out << "  Filament: " << sliceService_->resultFilamentLabel() << "\n";
                out << "  Layers: " << sliceService_->resultLayerCount() << "\n";
            }
            if (loop.isRunning())
                loop.quit();
        });
        connect(sliceService_, &SliceService::sliceFailed,
                &loop, [&](const QString &message) {
            sliceDone = true;
            sliceExitCode = CLI_SLICING_ERROR;
            sliceError = message;
            if (loop.isRunning())
                loop.quit();
        });
        connect(sliceService_, &SliceService::slicingChanged,
                &loop, [&]() {
            if (!sliceDone && !sliceService_->slicing()) {
                sliceDone = true;
                sliceExitCode = CLI_SLICING_ERROR;
                sliceError = sliceService_->statusLabel().isEmpty()
                    ? QStringLiteral("slice ended without terminal result")
                    : sliceService_->statusLabel();
                if (loop.isRunning())
                    loop.quit();
            }
        }, Qt::QueuedConnection);

        sliceService_->startSlice(projectService_->projectName());
        if (!sliceDone) {
            if (sliceService_->slicing()) {
                loop.exec();
            } else {
                sliceError = sliceService_->statusLabel().isEmpty()
                    ? QStringLiteral("slice did not start")
                    : sliceService_->statusLabel();
            }
        }

        if (sliceExitCode != CLI_SUCCESS) {
            QTextStream err(stderr);
            err << "Error: slice failed on plate " << (plate + 1) << ": "
                << sliceError << "\n";
            return sliceExitCode;
        }

        const QString blocked = sliceService_->exportBlockReason(plate);
        if (!blocked.isEmpty()) {
            QTextStream err(stderr);
            err << "Error: plate " << (plate + 1) << ": " << blocked << "\n";
            return CLI_SLICING_ERROR;
        }
    }

    // Check every requested plate before publishing the first file.
    for (int plate : plateQueue) {
        const QString fileName = sliceService_->defaultExportGCodeFileName(plate);
        const QString gcodeDest = OWzx::availableExportPath(
            QDir(outDir), QFileInfo(fileName).completeBaseName(), QStringLiteral(".gcode"));
        // exportNewPlateGCodeToPath() can fail synchronously (emitting exportFailed
        // and returning false) or complete asynchronously on a worker thread.
        bool exportDone = false;
        int exportExitCode = CLI_SLICING_ERROR;
        QString exportError;
        QString exportedPath;
        QEventLoop exportLoop;
        connect(sliceService_, &SliceService::exportFinished,
                &exportLoop, [&](const QString &finalPath) {
            exportedPath = finalPath;
            exportDone = true;
            exportExitCode = CLI_SUCCESS;
            if (exportLoop.isRunning())
                exportLoop.quit();
        });
        connect(sliceService_, &SliceService::exportFailed,
                &exportLoop, [&](const QString &message) {
            exportDone = true;
            exportExitCode = CLI_SLICING_ERROR;
            exportError = message;
            if (exportLoop.isRunning())
                exportLoop.quit();
        });
        const bool exportStarted = sliceService_->exportNewPlateGCodeToPath(plate, gcodeDest);
        if (!exportStarted) {
            if (!exportDone)
                exportError = sliceService_->statusLabel();
        } else if (!exportDone) {
            if (sliceService_->exportBusy()) {
                exportLoop.exec();
            } else {
                exportError = sliceService_->statusLabel().isEmpty()
                    ? QStringLiteral("G-code export did not start")
                    : sliceService_->statusLabel();
            }
        }
        if (exportExitCode != CLI_SUCCESS) {
            QTextStream err(stderr);
            err << "Error: failed to export G-code to: " << gcodeDest;
            if (!exportError.isEmpty())
                err << ": " << exportError;
            err << "\n";
            return CLI_SLICING_ERROR;
        }

        if (!quiet_)
            out << "G-code written: " << exportedPath << "\n";

        // AU-slicedata: upstream export_cached_data per plate (dir/<plate+1>/obj_*.json).
        if (!exportSlicedataDir_.isEmpty()) {
            const QString plateDir = exportSlicedataDir_ + QStringLiteral("/")
                + QString::number(plate + 1);
            QString cacheError;
            if (!sliceService_->exportPlateCachedData(plate, plateDir, cacheError)) {
                QTextStream err(stderr);
                err << "Error: --export-slicedata failed for plate " << (plate + 1)
                    << ": " << cacheError << "\n";
                return CLI_SLICING_ERROR;
            }
            if (!quiet_)
                out << "Slice data written: " << plateDir << "\n";
        }

        // A post-processor can rename the file via .output_name.
        if (slicedGcodes)
            slicedGcodes->insert(plate, exportedPath);
    }

    return CLI_SUCCESS;
}
