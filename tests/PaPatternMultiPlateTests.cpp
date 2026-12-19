// PaPatternMultiPlateTests - PA pattern auto-split regression
// (upstream Plater::_calib_pa_pattern + _calib_pa_pattern_gen_gcode parity,
// OrcaSlicer 40c05129). Drives the production CalibrationService entry on an
// empty workspace: real multi-plate slices when the speed x acceleration
// combination exceeds one bed, the single-plate counter-proof, exclusion
// zone coverage and the fail-closed paths (impossible footprint, cancel or
// partial failure leaves no exportable results, retry re-plans and rebuilds
// mismatched plate topology).
// Offscreen-capable: no native window; every slice runs the real engine.
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <set>
#include <vector>

#include "IsolatedTestProfile.h"
#include "core/services/CalibrationService.h"
#include "core/services/CalibrationSliceOverlay.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/ConfigViewModel.h"

#ifdef HAS_LIBSLIC3R
#include <libslic3r/Model.hpp>
#include <libslic3r/PrintConfig.hpp>
#endif

#ifdef HAS_LIBSLIC3R
namespace {

// Same isolation contract as the calibration slots in ViewModelSmokeTests.
struct ScopedSettingsSnapshot
{
    explicit ScopedSettingsSnapshot(const QStringList &trackedKeys) : keys(trackedKeys)
    {
        QSettings settings;
        for (const QString &key : keys) {
            if (settings.contains(key)) {
                existingKeys.append(key);
                originalValues.insert(key, settings.value(key));
            }
        }
    }
    ~ScopedSettingsSnapshot()
    {
        QSettings settings;
        for (const QString &key : keys) {
            if (existingKeys.contains(key))
                settings.setValue(key, originalValues.value(key));
            else
                settings.remove(key);
        }
        settings.sync();
    }
    void clear() const
    {
        QSettings settings;
        for (const QString &key : keys)
            settings.remove(key);
        settings.sync();
    }
    QStringList keys;
    QStringList existingKeys;
    QVariantMap originalValues;
};

struct ScopedApplicationIdentity
{
    ScopedApplicationIdentity(const QString &org, const QString &app)
    {
        if (!profile.isValid() || QCoreApplication::organizationName() != org)
            QTest::qFail(qPrintable(QStringLiteral("Cannot isolate test profile %1/%2").arg(org, app)),
                         __FILE__, __LINE__);
    }
    ScopedTestProfile profile;
};

struct ScopedUserPresetDir
{
    explicit ScopedUserPresetDir(PresetService &service)
    {
        temp.reset(new QTemporaryDir(QDir::temp().filePath(QStringLiteral("owzx-user-presets-XXXXXX"))));
        temp->setAutoRemove(true);
        service.setUserPresetDir(temp->path());
    }
    std::unique_ptr<QTemporaryDir> temp;
};

// Test sweep. Speeds are deliberately off the K1C first-layer/travel feedrates
// so pattern-block F values identify the emitting object's speed uniquely.
const QList<double> kSpeeds = {13, 37, 61, 97};
const QList<double> kAccels = {500, 1000};
constexpr double kBedSmall = 130.0;  // 4×2 combos cannot fit one bed
constexpr double kBedLarge = 220.0;  // K1C preset bed: 2×2 combos fit one bed

// One plate's PA pattern G-code facts.
struct PatternFacts
{
    QSet<double> feedrates; // F mm/min values inside "PA pattern" blocks
    QSet<QPair<int, int>> feedrateAcceleration;
    QSet<double> paValues;  // SET_PRESSURE_ADVANCE / M900 K values
    double minX = 0.0;
    double maxX = 0.0;
    bool hasBlocks = false;
};

PatternFacts parsePatternGcode(const QString &gcode)
{
    static const QRegularExpression paRe(
        QStringLiteral(R"(^\s*(?:SET_PRESSURE_ADVANCE\s+ADVANCE=|M900\s+K)([0-9.]+))"),
        QRegularExpression::MultilineOption);
    static const QRegularExpression feedRe(QStringLiteral("\\bF(\\d+(?:\\.\\d+)?)"));
    static const QRegularExpression xRe(QStringLiteral("\\bX(-?[0-9.]+)"));
    static const QRegularExpression accelRe(QStringLiteral("^(?:SET_VELOCITY_LIMIT ACCEL=|M204 [PS])(\\d+)"));
    static const QRegularExpression extrusionRe(QStringLiteral("^G1 .*\\bE[0-9.]"));
    static const QString blockStart = QStringLiteral("; start pressure advance pattern for layer");
    static const QString blockEnd = QStringLiteral("; end pressure advance pattern for layer");

    PatternFacts facts;
    bool inBlock = false;
    bool firstCoord = true;
    int acceleration = 0;
    int feedrate = 0;
    const QStringList lines = gcode.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (line.contains(blockStart)) {
            inBlock = true;
            facts.hasBlocks = true;
            acceleration = 0;
            feedrate = 0;
            continue;
        }
        if (line.contains(blockEnd)) {
            inBlock = false;
            continue;
        }
        if (const auto pa = paRe.match(line); pa.hasMatch())
            facts.paValues.insert(pa.captured(1).toDouble());
        if (!inBlock)
            continue;
        if (const auto accel = accelRe.match(line); accel.hasMatch())
            acceleration = accel.captured(1).toInt();
        if (const auto feed = feedRe.match(line); feed.hasMatch()) {
            facts.feedrates.insert(feed.captured(1).toDouble());
            feedrate = qRound(feed.captured(1).toDouble());
        }
        if (acceleration && feedrate && extrusionRe.match(line).hasMatch())
            facts.feedrateAcceleration.insert({feedrate, acceleration});
        if (const auto x = xRe.match(line); x.hasMatch()) {
            const double value = x.captured(1).toDouble();
            facts.minX = firstCoord ? value : std::min(facts.minX, value);
            facts.maxX = firstCoord ? value : std::max(facts.maxX, value);
            firstCoord = false;
        }
    }
    return facts;
}

QString readGcode(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    const QString text = QString::fromUtf8(file.readAll());
    file.close();
    return text;
}

} // namespace

class PaPatternMultiPlateTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void planMatchesBedCapacity();
    void planAssignmentDrivesSliceGeometry();
    void singlePlateSweepStaysOnOnePlate();
    void splitRunSlicesEveryPlate();
    void retryWithDifferentCombinationRebuildsTopology();
    void exclusionZonesBoundPlacement();
    void impossiblePatternFailsClean();
    void cancelLeavesNoHalfResults();
    void failedMultiPlateRunLeavesNoExportableResults();

private:
    struct Stack
    {
        ScopedApplicationIdentity identity{QStringLiteral("OWzxTests"), QStringLiteral("PaPatternMultiPlate")};
        ScopedSettingsSnapshot settings{QStringList{QStringLiteral("presets/selectedPrint"),
                                                    QStringLiteral("presets/selectedFilament"),
                                                    QStringLiteral("presets/selectedPrinter"),
                                                    QStringLiteral("wizard/selection"),
                                                    QStringLiteral("wizard/selectedVendor")}};
        PresetService presets;
        ScopedUserPresetDir userPresets{presets};
        ProjectService project;
        ConfigViewModel config{&presets, &project};
        std::unique_ptr<SliceService> slice;
        std::unique_ptr<CalibrationService> calib;

        void build()
        {
            settings.clear();
            config.setCurrentPrinterPreset(QStringLiteral("Creality K1C 0.4 nozzle"));
            QCOMPARE(config.currentPrinterPreset(), QStringLiteral("Creality K1C 0.4 nozzle"));
            slice = std::make_unique<SliceService>(&project);
            calib = std::make_unique<CalibrationService>();
            calib->setProjectService(&project);
            calib->setSliceService(slice.get());
            syncConfig();
        }

        // Mirror EditorViewModel::pushSliceConfigToService. `bed` and the
        // optional exclusion override the resolved printable_area /
        // bed_exclude_area exactly like a user profile would.
        void syncConfig(double bed = kBedLarge, const QVariant &excludeArea = {})
        {
            QHash<QString, QVariant> merged = config.mergedConfigValues();
            merged.insert(QStringLiteral("printable_area"),
                          QVariantList{0.0, 0.0, bed, 0.0, bed, bed, 0.0, bed});
            if (!excludeArea.isNull())
                merged.insert(QStringLiteral("bed_exclude_area"), excludeArea);
            slice->setBedShape({QPointF(0, 0), QPointF(bed, 0), QPointF(bed, bed), QPointF(0, bed)});
            slice->setMergedPresetConfig(merged);
            slice->setFilamentSlots(config.slotFilamentPresetNames(), config.slotFilamentPresetValues(),
                                    config.slotFilamentColours());
        }

        // -1 never happens for the shipped catalog; callers keep the raw
        // value so a routing regression surfaces as a failed dispatch
        // instead of a helper assert.
        int patternIndex() const
        {
            return calib->calibTypeIndexById(QStringLiteral("pa_pattern"));
        }

        OWzx::PaPatternPlan plan(const QList<double> &speeds, const QList<double> &accels) const
        {
            const int index = patternIndex();
            Slic3r::Calib_Params params;
            params.mode = Slic3r::CalibMode::Calib_PA_Pattern;
            params.start = calib->calibParam(index, QStringLiteral("start")).toDouble();
            params.end = calib->calibParam(index, QStringLiteral("end")).toDouble();
            params.step = calib->calibParam(index, QStringLiteral("step")).toDouble();
            params.print_numbers = calib->calibParam(index, QStringLiteral("print_numbers")).toBool();
            params.speeds.assign(speeds.cbegin(), speeds.cend());
            params.accelerations.assign(accels.cbegin(), accels.cend());
            return slice->planCalibrationPatternPlates(params, {});
        }

        // Full 4 x 2 sweep by default; smaller lists keep a run single-plate
        // for the counter-proof and the topology-rebuild runs.
        void setSweep(const QString &speeds = QStringLiteral("13,37,61,97"),
                      const QString &accels = QStringLiteral("500,1000"))
        {
            const int index = patternIndex();
            const bool speedsOk = calib->setCalibParam(index, QStringLiteral("speeds"), speeds);
            const bool accelsOk = calib->setCalibParam(index, QStringLiteral("accelerations"), accels);
            QCOMPARE(speedsOk, true);
            QCOMPARE(accelsOk, true);
        }
    };

    void waitForRun(Stack &stack, QSignalSpy &done, int expectedPlates)
    {
        QTRY_VERIFY_WITH_TIMEOUT(!stack.calib->isRunning(), 300000);
        QCOMPARE(done.count(), 1);
        QVERIFY2(done.first().at(0).toBool(), "calibrationFinished(true) expected");
        QCOMPARE(int(stack.project.plateCount()), expectedPlates);
        QVERIFY(stack.slice->hasPlateResult(expectedPlates - 1));
        QCOMPARE(stack.slice->sliceState(), SliceService::State::Completed);
    }
};

void PaPatternMultiPlateTests::initTestCase()
{
    static QTemporaryDir settingsDir;
    QVERIFY(installIsolatedTestProfile(settingsDir));
}

// The planner mirrors the slice worker's arrangement. On the preset bed the
// 4 x 2 combination fits one plate (counter-proof for the split); on the small
// bed it cannot; on a bed smaller than one footprint it cannot be placed at
// all.
void PaPatternMultiPlateTests::planMatchesBedCapacity()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    // 2 x 2 combinations (~64-74 mm footprints) fit the 220 mm preset bed.
    QCOMPARE(stack.plan({13, 37}, {500, 1000}).plates, 1);

    stack.syncConfig(kBedSmall);
    const int small = stack.plan(kSpeeds, kAccels).plates;
    QVERIFY2(small >= 2, qPrintable(QStringLiteral("4×2 combos should split on a %1 bed, plan=%2")
                                        .arg(kBedSmall).arg(small)));
    QVERIFY(small <= 8);
    // The plan only reads presets: the empty project must be untouched.
    QCOMPARE(stack.project.plateCount(), 1);
    QCOMPARE(stack.project.modelCount(), 0);

    stack.syncConfig(40.0);
    QCOMPARE(stack.plan({13}, {500}).plates, 0);
#else
    QSKIP("PA pattern planning requires HAS_LIBSLIC3R");
#endif
}

// The stable assignment contract: a slice job driven by the plan places
// exactly the plan's ordinal items at exactly the plan's centers with the
// plan's combinations - no per-job re-arrangement, no subset drift.
void PaPatternMultiPlateTests::planAssignmentDrivesSliceGeometry()
{
#ifdef HAS_LIBSLIC3R
    using namespace Slic3r;
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_key_value("printable_area",
                         new ConfigOptionPoints{Vec2d(0, 0), Vec2d(kBedSmall, 0),
                                                Vec2d(kBedSmall, kBedSmall), Vec2d(0, kBedSmall)});
    config.set_key_value("printable_height", new ConfigOptionFloat(250.0));
    config.set_key_value("nozzle_diameter", new ConfigOptionFloats{0.4});
    config.set_key_value("layer_height", new ConfigOptionFloat(0.2));
    config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(0.2));
    Calib_Params params;
    params.mode = CalibMode::Calib_PA_Pattern;
    params.start = 0.0;
    params.end = 0.08;
    params.step = 0.005;
    params.speeds = {13, 37, 61, 97};
    params.accelerations = {500, 1000};

    const OWzx::PaPatternPlan plan = OWzx::CalibrationSliceOverlay::planPaPattern(config, params, false);
    QVERIFY2(plan.plates >= 2, qPrintable(QStringLiteral("expected a split plan, got %1").arg(plan.plates)));
    QCOMPARE(int(plan.items.size()), 8);

    std::vector<int> placedByPlate(size_t(plan.plates), 0);
    Vec3d firstDelta(std::numeric_limits<double>::quiet_NaN(), 0, 0);
    for (int ordinal = 0; ordinal < plan.plates; ++ordinal) {
        Slic3r::Model model;
        model.curr_plate_index = ordinal;
        QVERIFY(OWzx::CalibrationSliceOverlay::apply(config, model, params, Vec2d(0, 0), false,
                                                     ordinal, &plan));
        int expectedOnPlate = 0;
        for (const auto &placement : plan.items)
            if (placement.plateOrdinal == ordinal)
                ++expectedOnPlate;
        QCOMPARE(int(model.objects.size()), expectedOnPlate);
        placedByPlate[size_t(ordinal)] = expectedOnPlate;
        for (size_t obj = 0; obj < model.objects.size(); ++obj) {
            // Names carry the plan's (speed, accel) combination verbatim.
            int ownerOrdinal = -1;
            Vec2d planCenter(0, 0);
            for (const auto &placement : plan.items) {
                if (placement.plateOrdinal == ordinal
                    && model.objects[obj]->name
                        == QStringLiteral("pa_pattern_%1_%2")
                               .arg(int(placement.speed))
                               .arg(int(placement.accel))) {
                    ownerOrdinal = placement.plateOrdinal;
                    planCenter = placement.center;
                    break;
                }
            }
            QVERIFY2(ownerOrdinal == ordinal,
                     qPrintable(QStringLiteral("object '%1' matches no plan item of plate %2")
                                    .arg(model.objects[obj]->name).arg(ordinal)));
            const Vec3d offset = model.objects[obj]->instances.front()->get_offset();
            const Vec3d delta(offset.x() - planCenter.x(), offset.y() - planCenter.y(), 0);
            if (!std::isfinite(firstDelta.x()))
                firstDelta = delta;
            // One shared handle offset: every object sits exactly on its
            // planned center (same constant delta).
            QVERIFY2(std::abs(delta.x() - firstDelta.x()) < 1e-6
                         && std::abs(delta.y() - firstDelta.y()) < 1e-6,
                     qPrintable(QStringLiteral("object '%1' deviates from its planned center")
                                    .arg(model.objects[obj]->name)));
        }
    }
    // The plates partition the plan exactly once.
    int placedTotal = 0;
    for (int count : placedByPlate)
        placedTotal += count;
    QCOMPARE(placedTotal, int(plan.items.size()));

    // Fail closed: an ordinal beyond the plan has no items to place.
    Slic3r::Model overflow;
    QVERIFY_THROWS_EXCEPTION(std::invalid_argument,
                             OWzx::CalibrationSliceOverlay::apply(config, overflow, params,
                                                                  Vec2d(0, 0), false,
                                                                  plan.plates, &plan));
#else
    QSKIP("PA pattern planning requires HAS_LIBSLIC3R");
#endif
}

// Counter-proof: a sweep that fits one plate keeps the historical
// single-plate run - one plate, one result, all combos in one G-code.
void PaPatternMultiPlateTests::singlePlateSweepStaysOnOnePlate()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.setSweep(QStringLiteral("13,37"));
    const QList<double> half = {kSpeeds.front(), kSpeeds.at(1)};
    QCOMPARE(stack.plan(half, kAccels).plates, 1);

    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    QSignalSpy finished(&*stack.slice, &SliceService::sliceFinished);
    QSignalSpy completed(&*stack.slice, &SliceService::plateSliceCompleted);
    QSignalSpy failed(&*stack.slice, &SliceService::sliceFailed);
    stack.calib->startCalibration(stack.patternIndex());
    QTRY_VERIFY_WITH_TIMEOUT(!stack.calib->isRunning(), 300000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    QCOMPARE(done.count(), 1);
    QVERIFY(done.first().at(0).toBool());
    QCOMPARE(finished.count(), 1);      // legacy single-plate completion signal
    QCOMPARE(completed.count(), 1);     // plate 0 published once
    QCOMPARE(int(stack.project.plateCount()), 1);
    QCOMPARE(int(stack.project.modelCount()), 1);
    QVERIFY(stack.slice->hasPlateResult(0));
    QVERIFY(stack.slice->plateOutputPath(0).isEmpty() == false);

    const QString gcode = readGcode(stack.slice->plateOutputPath(0));
    QVERIFY(gcode.contains(QStringLiteral(";TYPE:Outer wall")));
    QVERIFY(!gcode.contains(QStringLiteral("; FEATURE: Outer wall")));
    const PatternFacts facts = parsePatternGcode(gcode);
    QVERIFY(facts.hasBlocks);
    // All four combos ran on this plate: both sweep speeds are present, the
    // PA range covers the whole requested sweep.
    for (const double speed : QList<double>{kSpeeds.front(), kSpeeds.at(1)})
        QVERIFY2(facts.feedrates.contains(speed * 60),
                 qPrintable(QStringLiteral("missing F%1 for speed %2")
                                .arg(speed * 60).arg(speed)));
    QVERIFY(facts.paValues.size() >= 8);
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// The regression: a sweep too large for one bed but cross-plate feasible is
// auto-split. Every plate keeps its combinations, the numbered results
// preview/export per plate, and the union covers the full sweep exactly once.
void PaPatternMultiPlateTests::splitRunSlicesEveryPlate()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.syncConfig(kBedSmall);
    stack.setSweep();
    const auto layout = stack.plan(kSpeeds, kAccels);
    const int plan = layout.plates;
    QVERIFY2(plan >= 2, qPrintable(QStringLiteral("expected a split plan, got %1").arg(plan)));

    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    QSignalSpy completed(&*stack.slice, &SliceService::plateSliceCompleted);
    QSignalSpy plateFailed(&*stack.slice, &SliceService::plateSliceFailed);
    QSignalSpy allDone(&*stack.slice, &SliceService::sliceAllCompleted);
    QSignalSpy failed(&*stack.slice, &SliceService::sliceFailed);
    int publishedAtFirstCompletion = -1;
    connect(&*stack.slice, &SliceService::plateSliceCompleted, this,
            [&stack, plan, &publishedAtFirstCompletion] {
                if (publishedAtFirstCompletion >= 0)
                    return;
                publishedAtFirstCompletion = 0;
                for (int plate = 0; plate < plan; ++plate)
                    publishedAtFirstCompletion += stack.slice->hasPlateResult(plate) ? 1 : 0;
            });
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, plan);
    QCOMPARE(plateFailed.count(), 0);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(completed.count(), plan);
    QCOMPARE(publishedAtFirstCompletion, plan);
    QCOMPARE(allDone.count(), 1);
    QCOMPARE(allDone.first().at(0).toInt(), plan);
    QCOMPARE(allDone.first().at(1).toInt(), 0);
    // The workspace stays calibration-owned: one handle per plate, no file.
    QVERIFY(stack.project.currentProjectPath().isEmpty());
    for (int plate = 0; plate < plan; ++plate)
        QCOMPARE(stack.project.plateObjectCount(plate), 1);

    QTemporaryDir exports;
    QVERIFY(exports.isValid());
    QSignalSpy exportFinished(&*stack.slice, &SliceService::exportFinished);
    QSignalSpy exportFailed(&*stack.slice, &SliceService::exportFailed);
    QSet<double> firstPa;
    QSet<QPair<int, int>> covered;
    for (int plate = 0; plate < plan; ++plate) {
        QVERIFY(stack.slice->hasPlateResult(plate));
        const QString path = stack.slice->plateOutputPath(plate);
        QVERIFY(!path.isEmpty());
        // Numbered per-plate export (upstream per-plate G-code naming).
        const QString target = exports.filePath(QStringLiteral("plate-%1.gcode").arg(plate + 1));
        QVERIFY(stack.slice->exportPlateGCodeToPath(plate, target));
        QTRY_VERIFY_WITH_TIMEOUT(exportFinished.count() == plate + 1 || !exportFailed.isEmpty(), 30000);
        QVERIFY2(exportFailed.isEmpty(), qPrintable(exportFailed.value(0).value(0).toString()));
        QCOMPARE(exportFinished.last().value(0).toString(), target);
        QVERIFY(QFileInfo(target).exists());

        const PatternFacts facts = parsePatternGcode(readGcode(target));
        QVERIFY2(facts.hasBlocks, qPrintable(QStringLiteral("plate %1 lost its pattern blocks").arg(plate)));
        // PA sweep identical on every plate (each pattern sweeps the full
        // range at its own speed x acceleration).
        if (firstPa.isEmpty())
            firstPa = facts.paValues;
        QCOMPARE(facts.paValues, firstPa);
        QVERIFY(facts.paValues.size() >= 8);
        QSet<QPair<int, int>> expected;
        for (const auto &placement : layout.items)
            if (placement.plateOrdinal == plate)
                expected.insert({qRound(placement.speed * 60), qRound(placement.accel)});
        QSet<QPair<int, int>> actual;
        for (double speed : kSpeeds)
            for (double accel : kAccels)
                if (facts.feedrateAcceleration.contains({qRound(speed * 60), qRound(accel)}))
                    actual.insert({qRound(speed * 60), qRound(accel)});
        QCOMPARE(actual, expected);
        QVERIFY(!covered.intersects(actual));
        covered.unite(actual);
    }
    // Every combination ran exactly once across the split.
    QCOMPARE(covered.size(), kSpeeds.size() * kAccels.size());
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// Blocking the right half increases the required number of plates. A
// nearly blocked bed rejects the run. Every exported pattern stays within
// the allowed half of its own plate.
void PaPatternMultiPlateTests::exclusionZonesBoundPlacement()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    // bed_exclude_area rides the generic preset path: Orca point tokens.
    const QStringList rightHalf{QStringLiteral("100x0"), QStringLiteral("220x0"),
                                QStringLiteral("220x220"), QStringLiteral("100x220")};
    stack.syncConfig(kBedLarge);
    const int freePlan = stack.plan(kSpeeds, kAccels).plates;
    QVERIFY(freePlan >= 1);
    stack.syncConfig(kBedLarge, rightHalf);
    const int blockedPlan = stack.plan(kSpeeds, kAccels).plates;
    QVERIFY2(blockedPlan > freePlan,
             qPrintable(QStringLiteral("right-half exclusion should require more plates: free=%1 blocked=%2")
                            .arg(freePlan).arg(blockedPlan)));
    const QStringList nearlyAll{QStringLiteral("5x5"), QStringLiteral("215x5"),
                                QStringLiteral("215x215"), QStringLiteral("5x215")};
    stack.syncConfig(kBedLarge, nearlyAll);
    QCOMPARE(stack.plan({kSpeeds.front()}, {kAccels.front()}).plates, 0);

    // Real slice around the forbidden half: every pattern move stays on the
    // allowed side of its plate (plate-relative X < half + margin).
    stack.syncConfig(kBedLarge, rightHalf);
    stack.setSweep();
    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, blockedPlan);
    for (int plate = 0; plate < blockedPlan; ++plate) {
        const PatternFacts facts = parsePatternGcode(readGcode(stack.slice->plateOutputPath(plate)));
        QVERIFY(facts.hasBlocks);
        const double originX = stack.project.plateOrigin(plate).x();
        QVERIFY2(facts.maxX - originX < 105.0 && facts.minX - originX > -5.0,
                 qPrintable(QStringLiteral("plate %1 pattern moved into the exclusion zone: X in [%2, %3]")
                                .arg(plate).arg(facts.minX - originX).arg(facts.maxX - originX)));
    }
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// A footprint that fits no bed fails closed before any project mutation:
// no handle, no plates, no results, no half state.
void PaPatternMultiPlateTests::impossiblePatternFailsClean()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.syncConfig(40.0);
    stack.setSweep();
    QCOMPARE(stack.plan({kSpeeds.front()}, {kAccels.front()}).plates, 0);

    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    QSignalSpy completed(&*stack.slice, &SliceService::plateSliceCompleted);
    stack.calib->startCalibration(stack.patternIndex());
    QTRY_VERIFY_WITH_TIMEOUT(!stack.calib->isRunning(), 300000);
    QCOMPARE(done.count(), 1);
    QVERIFY(!done.first().at(0).toBool());
    QCOMPARE(stack.project.plateCount(), 1);
    QCOMPARE(stack.project.modelCount(), 0);
    QVERIFY(stack.project.currentProjectPath().isEmpty());
    QVERIFY(!stack.slice->hasPlateResult(0));
    QCOMPARE(completed.count(), 0);
    QCOMPARE(stack.calib->calibStatus(stack.patternIndex()), int(CalibrationStatus::Failed));
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// Cancelling a split run must leave no half-published plate result, and the
// calibration-owned workspace must stay retryable (the retry reuses the
// built plates and completes).
void PaPatternMultiPlateTests::cancelLeavesNoHalfResults()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.syncConfig(kBedSmall);
    stack.setSweep();
    const int plan = stack.plan(kSpeeds, kAccels).plates;
    QVERIFY(plan >= 2);

    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    QSignalSpy completed(&*stack.slice, &SliceService::plateSliceCompleted);
    stack.calib->startCalibration(stack.patternIndex());
    QVERIFY(stack.calib->isRunning());
    QVERIFY(stack.slice->slicing());
    stack.calib->cancelCalibration();
    QVERIFY(!stack.calib->isRunning());
    QTRY_VERIFY_WITH_TIMEOUT(!stack.slice->slicing(), 300000);
    QCOMPARE(done.count(), 0);
    for (int plate = 0; plate < stack.project.plateCount(); ++plate) {
        QVERIFY2(!stack.slice->hasPlateResult(plate),
                 qPrintable(QStringLiteral("plate %1 published a cancelled result").arg(plate)));
    }
    // No exportable artifact survives the cancelled run.
    QVERIFY(!stack.slice->exportPlateGCodeToPath(0, QDir::temp().filePath(QStringLiteral("cancelled-0.gcode"))));
    QCOMPARE(stack.calib->calibStatus(stack.patternIndex()), int(CalibrationStatus::NotStarted));

    // Retry on the owned workspace: completes the full split.
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, int(stack.project.plateCount()));
    QVERIFY(int(stack.project.plateCount()) >= plan);
    QCOMPARE(completed.count(), int(stack.project.plateCount()));
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// A re-run with a different combination re-plans and re-checks the plate
// topology: the owned scene is rebuilt whenever the new plan spans a
// different plate count, and the rebuilt scene slices the new sweep.
void PaPatternMultiPlateTests::retryWithDifferentCombinationRebuildsTopology()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.syncConfig(kBedSmall);
    const int bigPlan = stack.plan(kSpeeds, kAccels).plates;
    QVERIFY2(bigPlan >= 2, qPrintable(QStringLiteral("expected a split plan, got %1").arg(bigPlan)));

    // Run 1: the big sweep splits across bigPlan plates.
    stack.setSweep();
    QSignalSpy done(stack.calib.get(), &CalibrationService::calibrationFinished);
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, bigPlan);
    done.clear();
    QCOMPARE(int(stack.project.plateCount()), bigPlan);

    // Run 2: one combination fits one plate - the owned multi-plate scene
    // topology no longer matches, so the retry rebuilds a single plate.
    stack.setSweep(QStringLiteral("13"), QStringLiteral("500"));
    QCOMPARE(stack.plan({kSpeeds.front()}, {kAccels.front()}).plates, 1);
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, 1);
    done.clear();
    QCOMPARE(int(stack.project.plateCount()), 1);
    QVERIFY(stack.slice->hasPlateResult(0));
    const PatternFacts smallFacts = parsePatternGcode(readGcode(stack.slice->plateOutputPath(0)));
    QVERIFY(smallFacts.feedrates.contains(13 * 60));
    for (const double speed : QList<double>{kSpeeds.at(1), kSpeeds.at(2), kSpeeds.at(3)})
        QVERIFY2(!smallFacts.feedrates.contains(speed * 60),
                 qPrintable(QStringLiteral("rebuilt single-plate run leaked speed %1").arg(speed)));

    // Run 3: back to the big sweep - rebuilds the split again.
    stack.setSweep();
    stack.calib->startCalibration(stack.patternIndex());
    waitForRun(stack, done, bigPlan);
    QCOMPARE(int(stack.project.plateCount()), bigPlan);
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

// A calibration multi-plate run is one unit: if any plate fails, the
// already-sliced plates must not remain as an exportable half set.
void PaPatternMultiPlateTests::failedMultiPlateRunLeavesNoExportableResults()
{
#ifdef HAS_LIBSLIC3R
    Stack stack;
    stack.build();
    stack.syncConfig(kBedSmall);
    stack.setSweep();
    const OWzx::PaPatternPlan plan =
        stack.plan(kSpeeds, kAccels);
    QVERIFY2(plan.plates >= 2, qPrintable(QStringLiteral("expected a split plan, got %1").arg(plan.plates)));

    // Build the scene by hand: plate 0 gets its handle, plate 1 is left
    // empty - an ordinary plate that passes dispatch readiness and fails in
    // the slice worker ("no sliceable objects").
    QVERIFY(stack.project.addPrimitiveToPlate(0, {5, 5, 1}) >= 0);
    QVERIFY(stack.project.addPlate());
    QCOMPARE(int(stack.project.plateCount()), 2);

    stack.slice->setCalibParams(static_cast<int>(Slic3r::CalibMode::Calib_PA_Pattern),
                                0.0, 0.08, 0.005, true, 0, 0.0, 0.0, 0.0, 0.0, QString(), true,
                                0, kSpeeds, kAccels);
    QSignalSpy completed(&*stack.slice, &SliceService::plateSliceCompleted);
    QSignalSpy plateFailed(&*stack.slice, &SliceService::plateSliceFailed);
    QSignalSpy allDone(&*stack.slice, &SliceService::sliceAllCompleted);
    stack.slice->startCalibrationPlates({0, 1}, {}, plan);
    QTRY_VERIFY_WITH_TIMEOUT(!stack.slice->slicing(), 300000);
    QCOMPARE(stack.slice->sliceState(), SliceService::State::Error);
    QCOMPARE(plateFailed.count(), 1);
    QCOMPARE(allDone.count(), 1);
    QCOMPARE(allDone.first().at(0).toInt(), 1); // one plate sliced
    QCOMPARE(allDone.first().at(1).toInt(), 1); // one plate failed
    QCOMPARE(completed.count(), 0);

    // The failed run leaves NO exportable half set.
    QVERIFY(!stack.slice->hasPlateResult(0));
    QVERIFY(!stack.slice->hasPlateResult(1));
    QVERIFY(!stack.slice->exportPlateGCodeToPath(0, QDir::temp().filePath(QStringLiteral("half-0.gcode"))));

    // Fixing the scene (handle on plate 1) and re-dispatching completes.
    QVERIFY(stack.project.setCurrentPlateIndex(1));
    QVERIFY(stack.project.addPrimitiveToPlate(0, {5, 5, 1}) >= 0);
    QVERIFY(stack.project.setCurrentPlateIndex(0));
    stack.slice->setCalibParams(static_cast<int>(Slic3r::CalibMode::Calib_PA_Pattern),
                                0.0, 0.08, 0.005, true, 0, 0.0, 0.0, 0.0, 0.0, QString(), true,
                                0, kSpeeds, kAccels);
    QSignalSpy finished(&*stack.slice, &SliceService::sliceAllCompleted);
    stack.slice->startCalibrationPlates({0, 1}, {}, plan);
    QTRY_VERIFY_WITH_TIMEOUT(!stack.slice->slicing(), 300000);
    QCOMPARE(stack.slice->sliceState(), SliceService::State::Completed);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.first().at(0).toInt(), 2);
    QCOMPARE(finished.first().at(1).toInt(), 0);
    QVERIFY(stack.slice->hasPlateResult(0));
    QVERIFY(stack.slice->hasPlateResult(1));
#else
    QSKIP("PA pattern slicing requires HAS_LIBSLIC3R");
#endif
}

#endif // HAS_LIBSLIC3R

QTEST_MAIN(PaPatternMultiPlateTests)
#include "PaPatternMultiPlateTests.moc"
