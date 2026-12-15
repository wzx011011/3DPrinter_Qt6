#include <QtTest/QtTest>
#include <QProcess>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

struct CliResult {
    int exitCode;
    QString stdout_;
    QString stderr_;
};

class CliTests : public QObject
{
    Q_OBJECT

    static QString cliExe()
    {
        return QCoreApplication::applicationDirPath() + QStringLiteral("/owzx-cli");
    }

    static CliResult runCli(const QStringList &args, int timeoutMs = 30000)
    {
        QProcess proc;
        proc.start(cliExe(), args);
        proc.waitForFinished(timeoutMs);
        return {
            proc.exitCode(),
            QString::fromLocal8Bit(proc.readAllStandardOutput()),
            QString::fromLocal8Bit(proc.readAllStandardError())
        };
    }

    static QString modelPath(const QString &relative)
    {
        // QT_TESTCASE_SOURCEDIR is set by CMake to the source root
        return QString::fromUtf8(QT_TESTCASE_SOURCEDIR) +
               QStringLiteral("/third_party/OrcaSlicer/resources/") + relative;
    }

    static QString testModelPath(const QString &relative)
    {
        // R-T.1: repo-local CLI fixtures (tests/test_models/). The upstream
        // submodule never shipped resources/test_models/, so Block20XY.stl
        // lives with the tests that consume it.
        return QString::fromUtf8(QT_TESTCASE_SOURCEDIR) +
               QStringLiteral("/tests/test_models/") + relative;
    }

    static QString findGcodeInDir(const QString &dir)
    {
        QDir d(dir);
        const auto entries = d.entryInfoList({QStringLiteral("*.gcode")}, QDir::Files);
        return entries.isEmpty() ? QString() : entries.first().absoluteFilePath();
    }

    static bool validateGcode(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return false;
        const QByteArray data = f.readAll();
        if (data.size() < 100)
            return false;
        // Must contain G1 move commands and comment lines
        return data.contains("G1 ") && data.contains(";");
    }

private slots:
    void testHelpOption()
    {
        auto r = runCli({QStringLiteral("--help")});
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("--load")));
        QVERIFY(r.stdout_.contains(QLatin1String("--slice")));
        QVERIFY(r.stdout_.contains(QLatin1String("--output-dir")));
        // Phase 241 (CLI-01/02): the transform/export surface is declared.
        QVERIFY(r.stdout_.contains(QLatin1String("--arrange")));
        QVERIFY(r.stdout_.contains(QLatin1String("--orient")));
        QVERIFY(r.stdout_.contains(QLatin1String("--cut")));
        QVERIFY(r.stdout_.contains(QLatin1String("--split")));
        QVERIFY(r.stdout_.contains(QLatin1String("--assemble")));
        QVERIFY(r.stdout_.contains(QLatin1String("--repair")));
        QVERIFY(r.stdout_.contains(QLatin1String("--scale-to-fit")));
        QVERIFY(r.stdout_.contains(QLatin1String("--export-stl")));
        QVERIFY(r.stdout_.contains(QLatin1String("--export-3mf")));
        QVERIFY(r.stdout_.contains(QLatin1String("--export-slicedata")));
        QVERIFY(r.stdout_.contains(QLatin1String("--load-slicedata")));
        QVERIFY(r.stdout_.contains(QLatin1String("--export-gcode3mf")));
    }

    void testNoArgs()
    {
        auto r = runCli({});
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("--load")));
    }

    void testUnknownArg()
    {
        auto r = runCli({QStringLiteral("--bogus")});
        QVERIFY(r.exitCode != 0);
    }

    void testLoadHotend()
    {
        auto r = runCli({QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl"))});
        QCOMPARE(r.exitCode, 0);
        // Phase 241 hygiene: the CLI prints the object table header as
        // "Objects:" (capital O) — the stale lowercase "object" assertion
        // never matched the real output.
        QVERIFY(r.stdout_.contains(QLatin1String("Objects:")) ||
                r.stderr_.contains(QLatin1String("Objects:")));
    }

    void testLoadNonexistent()
    {
        auto r = runCli({QStringLiteral("--load"), QStringLiteral("/nonexistent/bad.stl")});
        QVERIFY(r.exitCode != 0);
    }

    void testSliceHotend()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QString gcode = findGcodeInDir(tmpDir.path());
        QVERIFY2(!gcode.isEmpty(), "No .gcode file found in output dir");
        QVERIFY2(validateGcode(gcode), qPrintable(QStringLiteral("Gcode validation failed: ") + gcode));
    }

    void testExportLoadSliceDataRoundTrip()
    {
        // AU-slicedata: upstream cached_data semantics — export writes
        // <dir>/1/obj_<id>.json (layers/support_layers), load consumes it.
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString cacheDir = tmpDir.path() + QStringLiteral("/cache");
        const QString out1 = tmpDir.path() + QStringLiteral("/out1");
        auto r1 = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--export-slicedata"), cacheDir,
            QStringLiteral("--output-dir"), out1
        }, 120000);
        QCOMPARE(r1.exitCode, 0);
        const QString gcode1 = findGcodeInDir(out1);
        QVERIFY2(!gcode1.isEmpty(), "first slice must produce G-code");
        QVERIFY(validateGcode(gcode1));

        const QDir plateDir(cacheDir + QStringLiteral("/1"));
        const QStringList jsons = plateDir.entryList({QStringLiteral("obj_*.json")}, QDir::Files);
        QVERIFY2(!jsons.isEmpty(), "export-slicedata must write cache/1/obj_*.json");
        {
            QFile f(plateDir.filePath(jsons.first()));
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
            QVERIFY(doc.isObject());
            const QJsonObject root = doc.object();
            QVERIFY(root.contains(QStringLiteral("layers")));
            QVERIFY(root.contains(QStringLiteral("identify_id")));
            QVERIFY(root.value(QStringLiteral("layers")).toArray().size() > 0);
        }

        const QString out2 = tmpDir.path() + QStringLiteral("/out2");
        auto r2 = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--load-slicedata"), cacheDir,
            QStringLiteral("--output-dir"), out2
        }, 120000);
        QCOMPARE(r2.exitCode, 0);
        const QString gcode2 = findGcodeInDir(out2);
        QVERIFY2(!gcode2.isEmpty(), "cached load must produce G-code");
        QVERIFY(validateGcode(gcode2));
        // Cache HIT proof (not fallback): the slicing steps are skipped
        // entirely, and the engine's type_error.305 is gone (0026 patch).
        QVERIFY2(!r2.stdout_.contains(QLatin1String("Generating walls")),
                 "cached load must skip the slicing steps, not fall back");
        QVERIFY2(!r2.stderr_.contains(QLatin1String("type_error.305")),
                 "cached load must not hit the polyline type error");
        QVERIFY(!r2.stdout_.contains(QLatin1String("Cached slice data not usable")));

        // Corrupt cache falls back to a normal slice (upstream behavior):
        const QString objPath = plateDir.filePath(jsons.first());
        {
            QFile bad(objPath);
            QVERIFY(bad.open(QIODevice::WriteOnly));
            bad.write("this is not json");
            bad.close();
        }
        const QString out3 = tmpDir.path() + QStringLiteral("/out3");
        auto r3 = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--load-slicedata"), cacheDir,
            QStringLiteral("--output-dir"), out3
        }, 120000);
        QCOMPARE(r3.exitCode, 0);
        const QString gcode3 = findGcodeInDir(out3);
        QVERIFY2(!gcode3.isEmpty(), "corrupt cache must fall back to normal slicing");
        QVERIFY(r3.stdout_.contains(QLatin1String("Generating walls")));
    }

    void testLoadSliceDataMissingFallsBack()
    {
        // Upstream: load_cached_data failure warns and slices normally.
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--load-slicedata"), tmpDir.path() + QStringLiteral("/missing_cache"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        const QString gcode = findGcodeInDir(tmpDir.path());
        QVERIFY2(!gcode.isEmpty(), "missing cache must fall back to normal slicing");
        QVERIFY(validateGcode(gcode));
    }

    void testSliceDataMutualExclusion()
    {
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--load-slicedata"), QStringLiteral("/tmp/owzx_sd_a"),
            QStringLiteral("--export-slicedata"), QStringLiteral("/tmp/owzx_sd_b")
        });
        QVERIFY2(r.exitCode != 0, "load+export slicedata together must be rejected");
    }

    void testExportGcode3mfPerPlate()
    {
        // The former (misnamed) --export-slicedata behavior lives on under
        // its accurate name: per-plate .gcode.3mf files.
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString g3Dir = tmpDir.path() + QStringLiteral("/g3mf");
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--export-gcode3mf"), g3Dir,
            QStringLiteral("--output-dir"), tmpDir.path() + QStringLiteral("/out")
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        const QStringList files = QDir(g3Dir).entryList({QStringLiteral("*.gcode.3mf")}, QDir::Files);
        QVERIFY2(!files.isEmpty(), "export-gcode3mf must write per-plate .gcode.3mf files");
    }

    void testSliceBlock20XY()
    {
        QFile metadata(QCoreApplication::applicationDirPath()
                       + QStringLiteral("/resources/info/nozzle_info.json"));
        QVERIFY2(metadata.open(QIODevice::ReadOnly), qPrintable(metadata.errorString()));
        QFile source(modelPath(QStringLiteral("info/nozzle_info.json")));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(metadata.readAll(), source.readAll());
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QString gcode = findGcodeInDir(tmpDir.path());
        QVERIFY2(!gcode.isEmpty(), "No .gcode file found in output dir");
        QVERIFY2(validateGcode(gcode), qPrintable(QStringLiteral("Gcode validation failed: ") + gcode));
        // The small STL takes the stock loader. Its object label must be
        // portable across checkout locations, just like the fast STL path.
        QFile output(gcode);
        QVERIFY(output.open(QIODevice::ReadOnly | QIODevice::Text));
        const auto lines = output.readAll().split('\n');
        int labels = 0;
        for (const auto &line : lines) {
            if (line.startsWith("M486 A")) {
                QCOMPARE(line, QByteArray("M486 ABlock20XY.stl_id_0_copy_0"));
                ++labels;
            }
        }
        QCOMPARE(labels, 1);
    }

    void testSliceNonexistent()
    {
        auto r = runCli({
            QStringLiteral("--load"), QStringLiteral("/nonexistent/bad.stl"),
            QStringLiteral("--slice")
        }, 30000);
        QVERIFY(r.exitCode != 0);
    }

    void testSliceMachineLimitsInGcode()
    {
        // Write a temporary settings JSON with machine limit overrides
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString jsonPath = tmpDir.path() + QStringLiteral("/machine_limits.json");
        {
            QFile f(jsonPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"emit_machine_limits_to_gcode\":true,"
                    "\"machine_max_speed_x\":[500],\"machine_max_speed_y\":[500],"
                    "\"machine_max_acceleration_x\":[1000],\"machine_max_acceleration_y\":[1000]}");
        }

        QTemporaryDir outDir;
        QVERIFY(outDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--load-settings"), jsonPath,
            QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), outDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);

        const QString gcode = findGcodeInDir(outDir.path());
        QVERIFY2(!gcode.isEmpty(), "No .gcode file found in output dir");

        QFile gf(gcode);
        QVERIFY(gf.open(QIODevice::ReadOnly));
        const QString content = QString::fromUtf8(gf.readAll());

        // M201 = max acceleration, M203 = max feedrate/speed
        QVERIFY2(content.contains(QStringLiteral("M201")),
                 "M201 (max acceleration) missing from gcode — machine limits not injected");
        QVERIFY2(content.contains(QStringLiteral("M203")),
                 "M203 (max speed) missing from gcode — machine limits not injected");
    }

    // ── Phase 241 (CLI-01/02): transforms, exports, key overrides ────────

    void testOrientArrangeTransforms()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--orient"),
            QStringLiteral("--arrange"),
            QStringLiteral("--export-stl"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("Oriented")));
        // Arrange either places every object or honestly keeps the original
        // positions when an item does not fit the bed (upstream ArrangeJob
        // tolerance) — both are successful CLI outcomes.
        QVERIFY(r.stdout_.contains(QLatin1String("Arranged objects"))
                || r.stdout_.contains(QLatin1String("original positions kept")));
        QVERIFY(QFileInfo::exists(tmpDir.path() + QStringLiteral("/hotend.stl")));
    }

    void testCutAndScaleToFitTransforms()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--cut"), QStringLiteral("z:2"),
            QStringLiteral("--scale-to-fit"), QStringLiteral("50,50,50"),
            QStringLiteral("--export-stl"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("Cut ")));
        QVERIFY(r.stdout_.contains(QLatin1String("Scaled")));
    }

    void testScaleToFitRejectsNonPositiveTarget()
    {
        // Upstream "--scale-to-fit requires a positive volume"
        // (OrcaSlicer.cpp:3591).
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--scale-to-fit"), QStringLiteral("0,0,0"),
            QStringLiteral("--export-stl")
        }, 60000);
        QVERIFY(r.exitCode != 0);
        QVERIFY(r.stderr_.contains(QLatin1String("positive volume")));
    }

    void testCutRejectsBadAxis()
    {
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--cut"), QStringLiteral("q:5"),
            QStringLiteral("--export-stl")
        }, 60000);
        QVERIFY(r.exitCode != 0);
        QVERIFY(r.stderr_.contains(QLatin1String("axis")));
    }

    void testNumericOptionsRejectInvalidAndNonFiniteValues()
    {
        const QString model = modelPath(QStringLiteral("profiles/hotend.stl"));
        auto plate = runCli({QStringLiteral("--load"), model,
                             QStringLiteral("--plate"), QStringLiteral("abc")});
        QVERIFY(plate.exitCode != 0);
        QVERIFY(plate.stderr_.contains(QLatin1String("--plate")));

        auto cut = runCli({QStringLiteral("--load"), model,
                           QStringLiteral("--cut"), QStringLiteral("z:nan"),
                           QStringLiteral("--export-stl")});
        QVERIFY(cut.exitCode != 0);
        QVERIFY(cut.stderr_.contains(QLatin1String("finite number")));

        auto scale = runCli({QStringLiteral("--load"), model,
                             QStringLiteral("--scale-to-fit"), QStringLiteral("10,inf,10"),
                             QStringLiteral("--export-stl")});
        QVERIFY(scale.exitCode != 0);
        QVERIFY(scale.stderr_.contains(QLatin1String("positive volume")));
    }

    void testRepairTransform()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--repair"),
            QStringLiteral("--export-stl"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("Repaired")));
    }

    void testExport3mf()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--export-3mf"), QStringLiteral("proj.3mf"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("3MF written")));
        QVERIFY(QFileInfo::exists(tmpDir.path() + QStringLiteral("/proj.3mf")));
    }

    void testExportSlicedataRequiresSlice()
    {
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--export-slicedata"), QStringLiteral("sd_out")
        }, 60000);
        QVERIFY(r.exitCode != 0);
        QVERIFY(r.stderr_.contains(QLatin1String("--export-slicedata requires --slice")));
    }

    void testExportSlicedataAfterSlice()
    {
        // AU-slicedata: the per-plate .gcode.3mf bundle behavior moved to
        // --export-gcode3mf (accurate name); --export-slicedata now carries
        // upstream cached_data semantics (covered by the round-trip test).
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString sdDir = tmpDir.path() + QStringLiteral("/sd");
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--slice"),
            QStringLiteral("--export-gcode3mf"), sdDir,
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 180000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("Sliced data written")));
        const QString bundle = sdDir + QStringLiteral("/hotend_plate1.gcode.3mf");
        QVERIFY2(QFileInfo::exists(bundle),
                 qPrintable(QStringLiteral("missing sliced-data bundle: ") + bundle));
    }

    void testUnknownConfigKeyRejected()
    {
        // Phase 241 (CLI-02): unknown --key overrides are a hard error
        // (upstream CLI semantics).
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--definitely_not_a_config_option"), QStringLiteral("1")
        }, 60000);
        QVERIFY(r.exitCode != 0);
        QVERIFY(r.stderr_.contains(QLatin1String("unknown option")));
    }

    void testInvalidConfigValueRejected()
    {
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--layer_height"), QStringLiteral("notanumber")
        }, 60000);
        QVERIFY(r.exitCode != 0);
        QVERIFY(r.stderr_.contains(QLatin1String("invalid value")));
    }

    void testArrangeAndSliceShareBedOverride()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath(QStringLiteral("bed.json")));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const QByteArray json = R"({"bed_shape":[-10,-15,230,-15,230,205,-10,205]})";
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        const auto result = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--load-settings"), settings.fileName(),
            QStringLiteral("--export-3mf"), QStringLiteral("bed.3mf"),
            QStringLiteral("--arrange"), QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), dir.path()
        }, 120000);
        QVERIFY2(result.exitCode == 0, qPrintable(result.stderr_));
        QVERIFY2(result.stdout_.contains(QStringLiteral("Arrange bed: -10,-15,230,-15,230,205,-10,205")),
                 qPrintable(result.stdout_));
        QFile file(findGcodeInDir(dir.path()));
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const auto lines = file.readAll().split('\n');
        QVERIFY(lines.contains("; printable_area = -10x-15,230x-15,230x205,-10x205"));
        QTemporaryDir reload;
        QVERIFY(reload.isValid());
        const auto restored = runCli({
            QStringLiteral("--load"), dir.filePath(QStringLiteral("bed.3mf")),
            QStringLiteral("--arrange"), QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), reload.path()
        }, 120000);
        QVERIFY2(restored.exitCode == 0, qPrintable(restored.stderr_));
        QVERIFY2(restored.stdout_.contains(QStringLiteral("Arrange bed: -10,-15,230,-15,230,205,-10,205")),
                 qPrintable(restored.stdout_));
        QFile roundTrip(findGcodeInDir(reload.path()));
        QVERIFY(roundTrip.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(roundTrip.readAll().split('\n').contains("; printable_area = -10x-15,230x-15,230x205,-10x205"));
    }

    void testConfigOverrideReachesGcode()
    {
        // Phase 241 (CLI-02): a validated --key value override layers onto
        // the merged preset config and reaches the emitted G-code config
        // block ("; wall_loops = 3").
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--wall_loops"), QStringLiteral("3"),
            QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 180000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("Config override: wall_loops=3")));
        const QString gcode = findGcodeInDir(tmpDir.path());
        QVERIFY2(!gcode.isEmpty(), "No .gcode file found in output dir");
        QFile gf(gcode);
        QVERIFY(gf.open(QIODevice::ReadOnly));
        const QString content = QString::fromUtf8(gf.readAll());
        QVERIFY2(content.contains(QStringLiteral("; wall_loops = 3")),
                 "the wall_loops override must land in the gcode config block");
    }
};

QTEST_MAIN(CliTests)
#include "CliTests.moc"
