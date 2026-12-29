#include <QtTest/QtTest>
#include <QProcess>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QTemporaryFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <miniz.h>

struct CliResult {
    int exitCode = -1;
    QString stdout_;
    QString stderr_;
    bool finished = false;
    QProcess::ExitStatus exitStatus = QProcess::CrashExit;
};

class CliTests : public QObject
{
    Q_OBJECT

    static QString cliExe()
    {
        return QCoreApplication::applicationDirPath() + QStringLiteral("/owzx-cli");
    }

    static CliResult runCli(const QStringList &args, int timeoutMs = 30000,
                            const QString &tempRoot = {}, const QString &seed = {})
    {
        QProcess proc;
        if (!tempRoot.isEmpty() || !seed.isEmpty()) {
            auto env = QProcessEnvironment::systemEnvironment();
            if (!tempRoot.isEmpty()) {
                env.insert("TMPDIR", tempRoot);
                env.insert("TEMP", tempRoot);
                env.insert("TMP", tempRoot);
            }
            if (!seed.isEmpty())
                env.insert("OWZX_SLICE_SEED", seed);
            proc.setProcessEnvironment(env);
        }
        proc.start(cliExe(), args);
        const bool started = proc.waitForStarted(qMin(timeoutMs, 10000));
        const bool finished = started && proc.waitForFinished(timeoutMs);
        if (!finished) {
            proc.kill();
            proc.waitForFinished(5000);
        }
        return {
            finished ? proc.exitCode() : -1,
            QString::fromLocal8Bit(proc.readAllStandardOutput()),
            QString::fromLocal8Bit(proc.readAllStandardError()),
            finished,
            finished ? proc.exitStatus() : QProcess::CrashExit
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

    static QList<QByteArray> readGcodeLines(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return {};
        return f.readAll().split('\n');
    }

    static QList<QByteArray> matchingLines(const QList<QByteArray> &lines, const QByteArray &prefix)
    {
        QList<QByteArray> result;
        for (const auto &line : lines) {
            if (line.startsWith(prefix))
                result.append(line);
        }
        return result;
    }

    static void verifySingleLine(const QList<QByteArray> &lines, const QByteArray &prefix, const QByteArray &expected)
    {
        const auto matches = matchingLines(lines, prefix);
        QCOMPARE(matches.size(), qsizetype(1));
        QCOMPARE(matches.first(), expected);
    }

    static void verifyConfigValue(const QList<QByteArray> &lines, const QByteArray &key, const QByteArray &value)
    {
        const QByteArray prefix = "; " + key + " = ";
        verifySingleLine(lines, prefix, prefix + value);
    }

    static void sliceToGcodeLines(const QStringList &args, const QString &outDir,
                                  QList<QByteArray> *lines, CliResult *outResult = nullptr,
                                  int timeoutMs = 120000)
    {
        QStringList fullArgs = args;
        fullArgs << QStringLiteral("--slice") << QStringLiteral("--output-dir") << outDir;
        const auto result = runCli(fullArgs, timeoutMs);
        if (outResult)
            *outResult = result;
        QVERIFY2(result.finished, "owzx-cli timed out");
        QCOMPARE(result.exitStatus, QProcess::NormalExit);
        QVERIFY2(result.exitCode == 0, qPrintable(result.stderr_));
        const QString gcode = findGcodeInDir(outDir);
        QVERIFY2(!gcode.isEmpty(), "No .gcode file found in output dir");
        QVERIFY2(validateGcode(gcode), qPrintable(QStringLiteral("Gcode validation failed: ") + gcode));
        *lines = readGcodeLines(gcode);
        QVERIFY(!lines->isEmpty());
    }

    // Measure deposited moves, not configuration comments. This fixture
    // disables arcs and uses G90 XY with M82/M83 extrusion.
    static QMap<int, QList<int>> deposits(const QList<QByteArray> &lines)
    {
        QMap<int, QList<int>> bounds;
        int x = 0, y = 0, z = 0;
        double e = 0.;
        bool relative = false;
        for (const auto &line : lines) {
            const auto words = line.split(';').first().simplified().split(' ');
            const auto &op = words.first();
            if (op == "M82" || op == "M83")
                relative = op == "M83";
            if (op != "G0" && op != "G1" && op != "G92")
                continue;
            const int px = x, py = y;
            double delta = 0.;
            for (const auto &word : words) {
                if (word.size() < 2)
                    continue;
                const double value = word.mid(1).toDouble();
                switch (word.front()) {
                case 'X': x = qRound(value * 1000); break;
                case 'Y': y = qRound(value * 1000); break;
                case 'Z': z = qRound(value * 1000); break;
                case 'E':
                    delta = relative && op != "G92" ? value : value - e;
                    e += delta;
                    break;
                }
            }
            if (op != "G1" || delta <= 0. || (px == x && py == y))
                continue;
            auto &box = bounds[z];
            if (box.isEmpty())
                box = {px, py, px, py};
            box[0] = qMin(box[0], qMin(px, x));
            box[1] = qMin(box[1], qMin(py, y));
            box[2] = qMax(box[2], qMax(px, x));
            box[3] = qMax(box[3], qMax(py, y));
        }
        return bounds;
    }

private slots:
    void replaySeedControlsFuzzyPathsAndMacros()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QFile settings(tmp.filePath("replay.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const auto json = QJsonDocument(QJsonObject{
            {"machine_start_gcode", "; replay={random(1,1000000)} {random(0.0,1.0)}"},
            {"fuzzy_skin", "external"}, {"fuzzy_skin_point_distance", "0.5"},
            {"fuzzy_skin_thickness", "0.2"}, {"wall_generator", "classic"}
        }).toJson();
        QCOMPARE(settings.write(json), json.size());
        settings.close();

        QList<QByteArray> probes, walls;
        for (const auto seed : {"0", "0", "4294967295"}) {
            QTemporaryDir output(tmp.filePath("job-XXXXXX"));
            QVERIFY(output.isValid());
            const auto result = runCli({"--load", testModelPath("Block20XY.stl"),
                                        "--load-settings", settings.fileName(),
                                        "--slice", "--output-dir", output.path()}, 120000, {}, seed);
            QVERIFY2(result.finished && result.exitCode == 0, qPrintable(result.stderr_));
            const auto lines = readGcodeLines(findGcodeInDir(output.path()));
            QByteArray probe, moves;
            for (const auto &line : lines) {
                if (line.startsWith("; replay="))
                    probe = line;
                if (line.startsWith("G1 ") && line.contains(" X") && line.contains(" E"))
                    moves += line.split(';').first().trimmed() + '\n';
            }
            QVERIFY2(!probe.isEmpty() && !probe.contains('{'), probe.constData());
            QVERIFY(!moves.isEmpty());
            probes.append(probe);
            walls.append(moves);
        }
        QCOMPARE(probes[0], probes[1]);
        QCOMPARE(walls[0], walls[1]);
        QVERIFY(probes[0] != probes[2]);
        QVERIFY(walls[0] != walls[2]);
    }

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
        QVERIFY2(r.exitCode == 0, qPrintable(QStringLiteral("exit %1: %2").arg(r.exitCode).arg(r.stderr_)));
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
        QVERIFY(r2.stdout_.contains("Verified cached layers"));
        QCOMPARE(deposits(readGcodeLines(gcode2)), deposits(readGcodeLines(gcode1)));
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

    void testSliceDataFreshness()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cache = dir.filePath("cache");
        const QDir plate(cache + "/1");
        QVERIFY(QDir().mkpath(plate.absolutePath()));
        QFile keep(plate.filePath("unrelated.txt"));
        QVERIFY(keep.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(keep.write("preserve"), qint64(8));
        keep.close();
        const QStringList args{"--load", testModelPath("Block20XY.stl"), "--enable_arc_fitting", "0"};
        QList<QByteArray> seed;
        sliceToGcodeLines(args + QStringList{"--export-slicedata", cache}, dir.filePath("seed"), &seed);
        const auto baseline = deposits(seed);
        QVERIFY(baseline.size() > 40);
        QCOMPARE(readGcodeLines(keep.fileName()), QList<QByteArray>{"preserve"});
        const auto ids = plate.entryList({"obj_*.json"}, QDir::Files);
        QCOMPARE(ids.size(), 1);

        // Re-run the same STL in a new process with unchanged instance IDs.
        // Confirm the changed job actually differs from the seed, then
        // compare every layer Z and XY extrusion envelope with a cold job.
        for (const QString &key : {QString("scale-to-fit"), QString("layer_height")}) {
            const auto changed = args + QStringList{"--" + key, key == "scale-to-fit" ? "12,12,12" : "0.16"};
            QList<QByteArray> fresh, loaded;
            const auto other = dir.filePath(key + "-cache");
            sliceToGcodeLines(changed + QStringList{"--export-slicedata", other}, dir.filePath(key), &fresh);
            QCOMPARE(QDir(other + "/1").entryList({"obj_*.json"}, QDir::Files), ids);
            const auto expected = deposits(fresh);
            QVERIFY(expected.size() > 20);
            QVERIFY(expected.keys() != baseline.keys());
            if (key == "scale-to-fit")
                QVERIFY(expected.last().at(2) - expected.last().at(0) <
                        baseline.last().at(2) - baseline.last().at(0));

            CliResult result;
            sliceToGcodeLines(changed + QStringList{"--load-slicedata", cache},
                              dir.filePath(key + "-loaded"), &loaded, &result);
            QCOMPARE(deposits(loaded), expected);
            QVERIFY(result.stdout_.contains("Cached slice data not usable"));
        }

        // A valid JSON from another job must not pass merely by having
        // the same ID, name and region hashes as the original file.
        const QString obj = plate.filePath(ids.first());
        QVERIFY(QFile::remove(obj));
        QVERIFY(QFile::copy(dir.filePath("scale-to-fit-cache/1/" + ids.first()), obj));
        QList<QByteArray> rebuilt;
        CliResult result;
        sliceToGcodeLines(args + QStringList{"--load-slicedata", cache}, dir.filePath("swapped"), &rebuilt, &result);
        QCOMPARE(deposits(rebuilt), baseline);
        QVERIFY(result.stdout_.contains("Cached slice data not usable"));

        // Without an owning manifest an existing obj_<id>.json is not
        // ours to replace. A failed export must leave the directory intact.
        QVERIFY(QFile::remove(plate.filePath("owzx-slicedata.json")));
        QFile collision(obj);
        QVERIFY(collision.open(QIODevice::WriteOnly));
        QCOMPARE(collision.write("other"), qint64(5));
        collision.close();
        const auto refused = runCli(args + QStringList{"--slice", "--export-slicedata", cache,
                                                       "--output-dir", dir.filePath("collision")}, 120000);
        QVERIFY(refused.finished && refused.exitStatus == QProcess::NormalExit && refused.exitCode != 0);
        QVERIFY(refused.stderr_.contains("--export-slicedata failed"));
        QCOMPARE(readGcodeLines(obj), QList<QByteArray>{"other"});
        QCOMPARE(readGcodeLines(keep.fileName()), QList<QByteArray>{"preserve"});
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
        // Count invocations outside the G-code so a second run on the
        // archive writer's private copy cannot go unnoticed.
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
#ifdef Q_OS_WIN
        QFile script(tmpDir.filePath("rename.cmd"));
        const QByteArray body = "@echo off\r\necho ran>>\"%~dp0calls.txt\"\r\n"
                                "echo renamed.gcode>\"%~1.output_name\"\r\n";
        const QString command = QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(script.fileName()));
#else
        QFile script(tmpDir.filePath("rename.sh"));
        const QByteArray body = "echo ran >> \"${0%/*}/calls.txt\"\n"
                                "echo renamed.gcode > \"$1.output_name\"\n";
        const QString command = QStringLiteral("/bin/sh '%1'").arg(
            script.fileName().replace("'", "'\\''"));
#endif
        QVERIFY(script.open(QIODevice::WriteOnly));
        QCOMPARE(script.write(body), body.size());
        script.close();
        QFile settings(tmpDir.filePath("post.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const auto json = QJsonDocument(QJsonObject{{"post_process", QJsonArray{command}}}).toJson();
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        const QString g3Dir = tmpDir.path() + QStringLiteral("/g3mf");
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--load-settings"), settings.fileName(),
            QStringLiteral("--slice"),
            QStringLiteral("--export-gcode3mf"), g3Dir,
            QStringLiteral("--output-dir"), tmpDir.path() + QStringLiteral("/out")
        }, 120000);
        QVERIFY2(r.finished && r.exitStatus == QProcess::NormalExit && r.exitCode == 0,
                 qPrintable(r.stderr_));
        const QString renamed = tmpDir.filePath("out/renamed.gcode");
        QVERIFY(validateGcode(renamed));
        QVERIFY2(r.stdout_.contains("G-code written: " + renamed), qPrintable(r.stdout_));
        QFile calls(tmpDir.filePath("calls.txt"));
        QVERIFY(calls.open(QIODevice::ReadOnly | QIODevice::Text));
        QCOMPARE(calls.readAll(), QByteArray("ran\n"));
        const QStringList files = QDir(g3Dir).entryList({QStringLiteral("*.gcode.3mf")}, QDir::Files);
        QVERIFY2(!files.isEmpty(), "export-gcode3mf must write per-plate .gcode.3mf files");
    }

    void testSliceTemplateStaysInOutputDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString out = dir.filePath("jobs");
        QVERIFY(QDir().mkpath(out));
        QFile outside(dir.filePath("model.3mf"));
        QFile existing(dir.filePath("jobs/model.gcode"));
        for (auto *file : {&outside, &existing}) {
            QVERIFY(file->open(QIODevice::WriteOnly));
            QCOMPARE(file->write("keep"), 4);
            file->close();
        }
        const auto result = runCli({"--load", testModelPath("Block20XY.stl"), "--slice",
                                    "--filename_format", "../model.3mf", "--output-dir", out}, 120000);
        QCOMPARE(result.exitCode, 0);
        for (auto *file : {&outside, &existing}) {
            QVERIFY(file->open(QIODevice::ReadOnly));
            QCOMPARE(file->readAll(), QByteArray("keep"));
        }
        QVERIFY(validateGcode(dir.filePath("jobs/model(1).gcode")));
    }

    void testSliceBlock20XY()
    {
        QFile metadata(QCoreApplication::applicationDirPath()
                       + QStringLiteral("/resources/info/nozzle_info.json"));
        QVERIFY2(metadata.open(QIODevice::ReadOnly), qPrintable(metadata.errorString()));
        QFile source(modelPath(QStringLiteral("info/nozzle_info.json")));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(metadata.readAll(), source.readAll());

        // Default factory preset (Creality K1C 0.4 nozzle -> Klipper):
        // upstream GCode.cpp emits EXCLUDE_OBJECT_DEFINE/START/END with a
        // checkout-independent object name and must not emit Marlin M486.
        QTemporaryDir klipperDir;
        QVERIFY(klipperDir.isValid());
        QList<QByteArray> klipperLines;
        sliceToGcodeLines({QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl"))},
                          klipperDir.path(), &klipperLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(klipperLines, "gcode_flavor", "klipper");
        const qsizetype klipperLayers = klipperLines.count(QByteArray(";LAYER_CHANGE"));
        QVERIFY(klipperLayers > 0);
        const auto defines = matchingLines(klipperLines, "EXCLUDE_OBJECT_DEFINE ");
        QCOMPARE(defines.size(), qsizetype(1));
        QVERIFY2(defines.first().startsWith("EXCLUDE_OBJECT_DEFINE NAME=Block20XY.stl_id_0_copy_0 CENTER=")
                     && defines.first().contains(" POLYGON="),
                 defines.first().constData());
        const auto starts = matchingLines(klipperLines, "EXCLUDE_OBJECT_START ");
        const auto ends = matchingLines(klipperLines, "EXCLUDE_OBJECT_END ");
        QCOMPARE(starts.size(), klipperLayers);
        QCOMPARE(ends.size(), klipperLayers);
        for (const auto &line : starts)
            QCOMPARE(line, QByteArray("EXCLUDE_OBJECT_START NAME=Block20XY.stl_id_0_copy_0"));
        for (const auto &line : ends)
            QCOMPARE(line, QByteArray("EXCLUDE_OBJECT_END NAME=Block20XY.stl_id_0_copy_0"));
        QVERIFY2(matchingLines(klipperLines, "M486").isEmpty(),
                 "Klipper output must not emit Marlin M486 object labels");

        // Explicit marlin2 flavor: upstream GCode.cpp emits M486 S/A/S-1 with
        // the exact portable M486 A object name and no Klipper EXCLUDE_OBJECT_*.
        QTemporaryDir marlinDir;
        QVERIFY(marlinDir.isValid());
        QList<QByteArray> marlinLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--gcode_flavor"), QStringLiteral("marlin2")
        }, marlinDir.path(), &marlinLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(marlinLines, "gcode_flavor", "marlin2");
        const qsizetype marlinLayers = marlinLines.count(QByteArray(";LAYER_CHANGE"));
        QCOMPARE(marlinLayers, klipperLayers);
        verifySingleLine(marlinLines, "M486 A", "M486 ABlock20XY.stl_id_0_copy_0");
        QCOMPARE(marlinLines.count(QByteArray("M486 S0")), marlinLayers + 1);
        QCOMPARE(marlinLines.count(QByteArray("M486 S-1")), marlinLayers + 1);
        QVERIFY2(matchingLines(marlinLines, "EXCLUDE_OBJECT_").isEmpty(),
                 "marlin2 output must not emit Klipper EXCLUDE_OBJECT_* commands");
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

        // Default factory preset (Creality K1C -> Klipper): upstream
        // GCode::print_machine_envelope() only emits Marlin M201/M203/M205 for
        // Marlin/RRF flavors; Klipper caps SET_VELOCITY_LIMIT ACCEL instead.
        QTemporaryDir klipperOutDir;
        QVERIFY(klipperOutDir.isValid());
        QList<QByteArray> klipperLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--load-settings"), jsonPath
        }, klipperOutDir.path(), &klipperLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(klipperLines, "gcode_flavor", "klipper");
        verifyConfigValue(klipperLines, "emit_machine_limits_to_gcode", "1");
        verifyConfigValue(klipperLines, "machine_max_acceleration_x", "1000");
        verifyConfigValue(klipperLines, "machine_max_acceleration_y", "1000");
        verifyConfigValue(klipperLines, "machine_max_speed_x", "500");
        verifyConfigValue(klipperLines, "machine_max_speed_y", "500");
        QVERIFY2(matchingLines(klipperLines, "M201").isEmpty(),
                 "Klipper output must not emit Marlin M201 machine limits");
        QVERIFY2(matchingLines(klipperLines, "M203").isEmpty(),
                 "Klipper output must not emit Marlin M203 machine limits");
        QVERIFY2(matchingLines(klipperLines, "M205").isEmpty(),
                 "Klipper output must not emit Marlin M205 machine limits");
        const auto klipperAccel = matchingLines(klipperLines, "SET_VELOCITY_LIMIT ACCEL=");
        QVERIFY2(!klipperAccel.isEmpty(),
                 "Klipper output must emit SET_VELOCITY_LIMIT ACCEL");
        for (const auto &line : klipperAccel) {
            QVERIFY2(line == "SET_VELOCITY_LIMIT ACCEL=1000"
                         || line.startsWith("SET_VELOCITY_LIMIT ACCEL=1000 "),
                     line.constData());
        }

        // Explicit marlin2 flavor: upstream GCode::print_machine_envelope()
        // emits M201 and M203 carrying the overridden XY machine limits.
        QTemporaryDir marlinOutDir;
        QVERIFY(marlinOutDir.isValid());
        QList<QByteArray> marlinLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--load-settings"), jsonPath,
            QStringLiteral("--gcode_flavor"), QStringLiteral("marlin2")
        }, marlinOutDir.path(), &marlinLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(marlinLines, "gcode_flavor", "marlin2");
        verifyConfigValue(marlinLines, "emit_machine_limits_to_gcode", "1");
        const auto m201Lines = matchingLines(marlinLines, "M201 ");
        QCOMPARE(m201Lines.size(), qsizetype(1));
        QVERIFY2(m201Lines.first().startsWith("M201 X1000 Y1000 "),
                 m201Lines.first().constData());
        const auto m203Lines = matchingLines(marlinLines, "M203 ");
        QCOMPARE(m203Lines.size(), qsizetype(1));
        QVERIFY2(m203Lines.first().startsWith("M203 X500 Y500 "),
                 m203Lines.first().constData());
        QVERIFY2(matchingLines(marlinLines, "SET_VELOCITY_LIMIT").isEmpty(),
                 "marlin2 output must not emit Klipper SET_VELOCITY_LIMIT");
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

    void testExportStlPreservesInputAndPreviousExport()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString input = dir.filePath(QStringLiteral("part.v1.stl"));
        QVERIFY(QFile::copy(testModelPath(QStringLiteral("Block20XY.stl")), input));
        const auto contents = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray original = contents(input);
        QVERIFY(!original.isEmpty());
        QByteArray firstExport;
        const QString first = dir.filePath(QStringLiteral("part.v1(1).stl"));
        for (int n : {1, 2}) {
            const auto result = runCli({
                QStringLiteral("--load"), input,
                QStringLiteral("--scale-to-fit"), n == 1 ? QStringLiteral("10,10,10")
                                                         : QStringLiteral("15,15,15"),
                QStringLiteral("--export-stl"), QStringLiteral("--output-dir"), dir.path()
            });
            QCOMPARE(result.exitStatus, QProcess::NormalExit);
            QCOMPARE(result.exitCode, 0);
            const QString path = dir.filePath(QStringLiteral("part.v1(%1).stl").arg(n));
            QVERIFY2(result.stdout_.contains(QStringLiteral("STL written: ") + path),
                     qPrintable(result.stdout_));
            QCOMPARE(contents(input), original);
            const auto reload = runCli({QStringLiteral("--load"), path});
            QCOMPARE(reload.exitCode, 0);
            QVERIFY(reload.stdout_.contains(QStringLiteral("Objects: 1")));
            if (n == 1)
                firstExport = contents(first);
            else {
                QCOMPARE(contents(first), firstExport);
                QVERIFY(contents(path) != firstExport);
            }
        }

        // A file cannot serve as the output directory. POSIX exposes only
        // the low byte of the CLI_DATA_FILE_ERROR (-6) process status.
        const auto failed = runCli({QStringLiteral("--load"), input, QStringLiteral("--export-stl"),
                                    QStringLiteral("--output-dir"), input});
        QCOMPARE(failed.exitStatus, QProcess::NormalExit);
        QCOMPARE(failed.exitCode & 0xff, -6 & 0xff);
        QVERIFY(failed.stderr_.contains(QStringLiteral("--export-stl failed to write")));
        QVERIFY(!failed.stdout_.contains(QStringLiteral("STL written:")));
        QCOMPARE(contents(input), original);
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

    void test3mfTemporaryFiles_data()
    {
        QTest::addColumn<bool>("failAfterLoad");
        QTest::newRow("slice") << false;
        QTest::newRow("settings-error") << true;
    }

    void test3mfTemporaryFiles()
    {
        QFETCH(bool, failAfterLoad);
        QTemporaryDir work;
        QVERIFY(work.isValid());
        const auto project = work.filePath("cube.3mf");
        const auto created = runCli({"--load", testModelPath("Block20XY.stl"),
                                     "--export-3mf", project, "--output-dir", work.path()});
        QVERIFY2(created.exitCode == 0 && QFileInfo::exists(project), qPrintable(created.stderr_));

        const QDir temp(work.filePath("shared temp"));
        QVERIFY(temp.mkpath("orcaslicer_model/peer"));
        QFile peer(temp.filePath("orcaslicer_model/peer/lock.txt"));
        const auto peerPid = QByteArray::number(QCoreApplication::applicationPid());
        QVERIFY(peer.open(QIODevice::WriteOnly));
        QCOMPARE(peer.write(peerPid), peerPid.size());
        peer.close();
        const auto entries = [&] {
            QStringList paths;
            QDirIterator it(temp.path(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                            QDirIterator::Subdirectories);
            while (it.hasNext())
                paths.append(temp.relativeFilePath(it.next()));
            paths.sort();
            return paths;
        };
        const auto before = entries();
        for (int i = 0; i < 2; ++i) {
            QTemporaryDir output;
            QVERIFY(output.isValid());
            QStringList args{"--load", project, "--slice", "--output-dir", output.path()};
            if (failAfterLoad)
                args << "--load-settings" << work.filePath("missing.json");
            const auto result = runCli(args, 60000, temp.path());
            QVERIFY(result.finished);
            QCOMPARE(result.exitStatus, QProcess::NormalExit);
            if (failAfterLoad) {
                QVERIFY(result.exitCode != 0);
                QVERIFY2(result.stderr_.contains("--load-settings"), qPrintable(result.stderr_));
                QVERIFY(findGcodeInDir(output.path()).isEmpty());
            } else {
                QVERIFY2(result.exitCode == 0, qPrintable(result.stderr_));
                QVERIFY(validateGcode(findGcodeInDir(output.path())));
            }
            QCOMPARE(entries(), before);
            QVERIFY(peer.open(QIODevice::ReadOnly));
            QCOMPARE(peer.readAll(), peerPid);
            peer.close();
        }
    }

    void testExport3mf()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        // Only serialize settings. Neither invocation slices or exports G-code,
        // even if a regression lets the project restore the marker.
        QFile settings(tmpDir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const QByteArray json = R"({"post_process":["external-project-marker"],"wall_loops":"3"})";
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        auto r = runCli({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--load-settings"), settings.fileName(),
            QStringLiteral("--export-3mf"), QStringLiteral("proj.3mf"),
            QStringLiteral("--output-dir"), tmpDir.path()
        }, 120000);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(r.stdout_.contains(QLatin1String("3MF written")));
        QVERIFY(QFileInfo::exists(tmpDir.path() + QStringLiteral("/proj.3mf")));

        const auto projectSettings = [](const QString &path) -> QJsonObject {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return {};
            const auto bytes = file.readAll();
            mz_zip_archive zip{};
            if (!mz_zip_reader_init_mem(&zip, bytes.constData(), size_t(bytes.size()), 0))
                return {};
            size_t size = 0;
            void *data = mz_zip_reader_extract_file_to_heap(&zip, "Metadata/project_settings.config", &size, 0);
            mz_zip_reader_end(&zip);
            if (!data)
                return {};
            const auto config = QJsonDocument::fromJson(QByteArray::fromRawData(
                static_cast<const char *>(data), qsizetype(size))).object();
            mz_free(data);
            return config;
        };
        const auto project = tmpDir.filePath("proj.3mf");
        const auto before = projectSettings(project);
        QCOMPARE(before.value("post_process").toArray(), QJsonArray{"external-project-marker"});
        const auto copy = tmpDir.filePath("reopened.3mf");
        const auto reopened = runCli({"--load", project, "--export-3mf", copy,
                                      "--output-dir", tmpDir.path()}, 120000);
        QVERIFY2(reopened.exitCode == 0, qPrintable(reopened.stderr_));
        const auto after = projectSettings(copy);
        QCOMPARE(after.value("wall_loops").toVariant().toInt(), 3);
        QVERIFY(!after.contains("post_process") || after.value("post_process") == QJsonArray{});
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

    void configOverridesConsumeAliasAndRejectNumericSuffix()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto model = testModelPath("Block20XY.stl");
        const auto project = dir.filePath("bad.3mf");
        const auto bad = runCli({"--load", model, "--layer_height", "0.28oops",
                                 "--slice", "--export-3mf", project, "--output-dir", dir.path()}, 30000);
        QVERIFY(bad.finished && bad.exitStatus == QProcess::NormalExit && bad.exitCode != 0);
        QVERIFY(bad.stderr_.contains("--layer_height"));
        QVERIFY(!QFileInfo::exists(project) && findGcodeInDir(dir.path()).isEmpty());

        QList<QByteArray> lines;
        sliceToGcodeLines({"--load", model, "--perimeter_feed_rate", "60",
                           "--bridge_line_width", "100%", "--layer_height", "2e-1"}, dir.path(), &lines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(lines, "inner_wall_speed", "60");
        verifyConfigValue(lines, "layer_height", "0.2");
        verifyConfigValue(lines, "bridge_line_width", "100%");
    }

    void settingsFileRejectsInvalidOverrides_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("diagnostic");
        QTest::newRow("unknown") << QByteArray(R"({"layer_heigth":"0.1"})") << QStringLiteral("layer_heigth");
        QTest::newRow("numeric") << QByteArray(R"({"layer_height":"abc"})") << QStringLiteral("layer_height");
        QTest::newRow("negative") << QByteArray(R"({"layer_height":-0.1})") << QStringLiteral("layer_height");
        QTest::newRow("machine retraction") << QByteArray(R"({"retraction_length":["abc"],"filament_retraction_length":["nil"]})")
                                             << QStringLiteral("retraction_length");
        QTest::newRow("nonfinite vector") << QByteArray(R"({"retraction_length":[1,"nan"]})")
                                          << QStringLiteral("retraction_length");
        QTest::newRow("scalar suffix") << QByteArray(R"({"layer_height":"0.28oops"})") << QStringLiteral("layer_height");
        QTest::newRow("scalar list") << QByteArray(R"({"layer_height":"0.2,0.3"})") << QStringLiteral("layer_height");
        QTest::newRow("invalid retract element") << QByteArray(R"({"filament_retraction_length":[1.3,"nil","abc"]})")
                                                  << QStringLiteral("filament_retraction_length");
        QTest::newRow("invalid wipe percent") << QByteArray(R"({"filament_retract_before_wipe":["12oops%"]})")
                                              << QStringLiteral("filament_retract_before_wipe");
        QTest::newRow("fractional count") << QByteArray(R"({"wall_loops":3.1})") << QStringLiteral("wall_loops");
        QTest::newRow("zero") << QByteArray(R"({"initial_layer_print_height":0})")
                              << QStringLiteral("initial_layer_print_height");
        QTest::newRow("null") << QByteArray(R"({"nozzle_temperature":[null]})")
                              << QStringLiteral("nozzle_temperature");
        QTest::newRow("enum") << QByteArray(R"({"dont_filter_internal_bridges":"enabled"})")
                              << QStringLiteral("dont_filter_internal_bridges");
        QTest::newRow("nested") << QByteArray(R"({"nozzle_temperature":[[217]]})")
                                << QStringLiteral("nozzle_temperature");
        QTest::newRow("bed") << QByteArray(R"({"bed_shape":[[0,0],[1,0],[2,0]]})")
                             << QStringLiteral("bed_shape");
        QTest::newRow("document") << QByteArray("[]") << QStringLiteral("JSON object");
    }

    void settingsFileRejectsInvalidOverrides()
    {
        QFETCH(QByteArray, json);
        QFETCH(QString, diagnostic);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        const auto project = dir.filePath("export.3mf");
        const auto result = runCli({"--load", testModelPath("Block20XY.stl"),
                                    "--load-settings", settings.fileName(), "--export-3mf", project,
                                    "--slice", "--output-dir", dir.path()}, 30000);
        QVERIFY(result.finished);
        QCOMPARE(result.exitStatus, QProcess::NormalExit);
        QVERIFY(result.exitCode != 0);
        QVERIFY2(result.stderr_.contains("--load-settings") && result.stderr_.contains(diagnostic),
                 qPrintable(result.stderr_));
        QVERIFY(!QFileInfo::exists(project));
        QVERIFY(findGcodeInDir(dir.path()).isEmpty());
    }

    void emptySettingsObjectPreservesDefaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        QCOMPARE(settings.write("{}"), 2);
        settings.close();
        QList<QByteArray> lines;
        sliceToGcodeLines({"--load", testModelPath("Block20XY.stl"),
                           "--load-settings", settings.fileName()}, dir.path(), &lines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(lines, "layer_height", "0.2");
        verifyConfigValue(lines, "printer_settings_id", "Creality K1C 0.4 nozzle");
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

    void factoryDefaultsMatchFirstRun()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto result = runCli({"--load", testModelPath("Block20XY.stl"),
                                    "--slice", "--output-dir", dir.path()}, 120000);
        QVERIFY2(result.exitCode == 0, qPrintable(result.stderr_));
        QFile file(findGcodeInDir(dir.path()));
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const auto lines = file.readAll().split('\n');
        QVERIFY(lines.contains("; printer_settings_id = Creality K1C 0.4 nozzle"));
        QVERIFY(lines.contains("; print_settings_id = 0.20mm Standard @Creality K1C"));
        QVERIFY(lines.contains("; filament_settings_id = \"Generic PLA @K1C-all\""));
        QVERIFY(lines.contains("; filament_type = PLA"));
        QVERIFY(lines.contains("; filament_colour = #F2754E"));
        QVERIFY(lines.contains("; nozzle_diameter = 0.4"));
        QVERIFY(lines.contains("; layer_height = 0.2"));
        QVERIFY(lines.contains("; printable_area = 0x0,220x0,220x220,0x220"));
        QVERIFY(lines.contains("; printable_height = 250"));
        QCOMPARE(lines.count(";LAYER_CHANGE"), 100);
    }

    void retractionUsesFilamentOverrides_data()
    {
        QTest::addColumn<QByteArray>("settingsJson");
        QTest::addColumn<QByteArray>("expected");
        QTest::newRow("factory") << QByteArray("{}") << QByteArray("G1 E-1 F2700");
        QTest::newRow("machine") << QByteArray(R"({"filament_retraction_length":["nil"],"filament_retraction_speed":["nil"]})")
                                 << QByteArray("G1 E-.8 F2400");
        QTest::newRow("explicit") << QByteArray(R"({"filament_retraction_length":[1.3],"filament_retraction_speed":[37]})")
                                  << QByteArray("G1 E-1.3 F2220");
    }

    void retractionUsesFilamentOverrides()
    {
        QFETCH(QByteArray, settingsJson);
        QFETCH(QByteArray, expected);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        QCOMPARE(settings.write(settingsJson), settingsJson.size());
        settings.close();
        const auto project = dir.filePath("saved.3mf");
        for (bool reopen : {false, true}) {
            const auto output = dir.filePath(reopen ? "after" : "before");
            QVERIFY(QDir().mkpath(output));
            const QStringList args = reopen
                ? QStringList{"--load", project}
                : QStringList{"--load", testModelPath("Block20XY.stl"), "--load-settings",
                              settings.fileName(), "--export-3mf", project};
            QList<QByteArray> lines;
            sliceToGcodeLines(args, output, &lines);
            if (QTest::currentTestFailed())
                return;
            // The initial retract is full length. Later wipes may split it.
            QByteArray first;
            for (const auto &line : lines)
                if (line.startsWith("G1 E-")) {
                    first = line.trimmed();
                    break;
                }
            QCOMPARE(first, expected);
            verifyConfigValue(lines, "retraction_length", "0.8");
            verifyConfigValue(lines, "retraction_speed", "40");
        }
    }

    void explicitInputsOverrideFactoryDefaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto model = dir.filePath("saved.3mf");
        const auto saved = runCli({"--load", testModelPath("Block20XY.stl"),
                                   "--wall_loops", "3", "--layer_height", "0.18",
                                   "--printable_height", "240", "--export-3mf", model}, 120000);
        QVERIFY2(saved.exitCode == 0, qPrintable(saved.stderr_));
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const QByteArray json = R"({"layer_height":"0.16","printable_height":"230"})";
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        const auto result = runCli({"--load", model, "--load-settings", settings.fileName(),
                                    "--layer_height", "0.15", "--slice",
                                    "--output-dir", dir.path()}, 120000);
        QVERIFY2(result.exitCode == 0, qPrintable(result.stderr_));
        QFile file(findGcodeInDir(dir.path()));
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const auto lines = file.readAll().split('\n');
        QVERIFY(lines.contains("; wall_loops = 3"));
        QVERIFY(lines.contains("; printable_height = 230"));
        QVERIFY(lines.contains("; layer_height = 0.15"));
    }

    void clearedMachineScriptsSurviveProjectRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const QByteArray json = R"({"change_filament_gcode":"","machine_end_gcode":""})";
        QCOMPARE(settings.write(json), json.size());
        settings.close();
        const auto archive = dir.filePath("cleared.3mf");
        QList<QByteArray> direct, reopened;
        sliceToGcodeLines({"--load", testModelPath("Block20XY.stl"),
                           "--load-settings", settings.fileName(), "--export-3mf", archive},
                          dir.filePath("direct"), &direct);
        if (QTest::currentTestFailed())
            return;
        sliceToGcodeLines({"--load", archive}, dir.filePath("reopened"), &reopened);
        if (QTest::currentTestFailed())
            return;
        for (const auto *lines : {&direct, &reopened}) {
            verifyConfigValue(*lines, "change_filament_gcode", "");
            verifyConfigValue(*lines, "machine_end_gcode", "");
        }
        const auto commands = [](const QList<QByteArray> &lines) {
            QList<QByteArray> result;
            for (const auto &line : lines) {
                const auto command = line.split(';').first().trimmed();
                if (!command.isEmpty())
                    result.append(command);
            }
            return result;
        };
        QCOMPARE(commands(reopened), commands(direct));
    }

    void arraySettingsSurviveProjectRoundTrip()
    {
        // PRESET-07: boolean, numeric, and string array settings from
        // --load-settings must apply on direct slice, survive --export-3mf,
        // and produce identical G-code values when reloaded without --load-settings.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile settings(dir.filePath(QStringLiteral("settings.json")));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        const QByteArray json =
            R"({"reduce_fan_stop_start_freq":[false],"enable_pressure_advance":[true],)"
            R"("filament_colour":["#0732EF"],"filament_settings_id":["Project PLA"],)"
            R"("filament_type":["PLA"],"machine_max_speed_x":[377,261],)"
            R"("nozzle_temperature":[217],"printable_height":"232",)"
            R"("printer_settings_id":"Project 0.4 nozzle","print_settings_id":"Custom Fast"})";
        QCOMPARE(settings.write(json), json.size());
        settings.close();

        const QString beforeDir = dir.filePath(QStringLiteral("before"));
        const QString afterDir = dir.filePath(QStringLiteral("after"));
        QVERIFY(QDir().mkpath(beforeDir));
        QVERIFY(QDir().mkpath(afterDir));
        const QString projectPath = dir.filePath(QStringLiteral("saved.3mf"));

        QList<QByteArray> directLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--load-settings"), settings.fileName(),
            QStringLiteral("--export-3mf"), projectPath
        }, beforeDir, &directLines);
        if (QTest::currentTestFailed())
            return;

        QList<QByteArray> reloadedLines;
        sliceToGcodeLines({QStringLiteral("--load"), projectPath}, afterDir, &reloadedLines);
        if (QTest::currentTestFailed())
            return;

        struct ExpectedConfig {
            QByteArray key;
            QByteArray value;
        };
        const QList<ExpectedConfig> expectedConfigs = {
            {"reduce_fan_stop_start_freq", "0"},
            {"enable_pressure_advance", "1"},
            {"nozzle_temperature", "217"},
            {"machine_max_speed_x", "377,261"},
            {"filament_settings_id", "\"Project PLA\""},
            {"filament_colour", "#0732EF"},
            {"filament_type", "PLA"},
            {"printable_height", "232"},
            {"printer_settings_id", "Project 0.4 nozzle"},
            {"print_settings_id", "Custom Fast"},
        };
        for (const auto &entry : expectedConfigs) {
            const QByteArray prefix = "; " + entry.key + " = ";
            const auto directMatches = matchingLines(directLines, prefix);
            const auto reloadedMatches = matchingLines(reloadedLines, prefix);
            QCOMPARE(directMatches.size(), qsizetype(1));
            QCOMPARE(reloadedMatches.size(), qsizetype(1));
            QCOMPARE(directMatches.first(), prefix + entry.value);
            QCOMPARE(reloadedMatches.first(), directMatches.first());
        }

        const auto directTemp = matchingLines(directLines, "M104 S217");
        const auto reloadedTemp = matchingLines(reloadedLines, "M104 S217");
        QCOMPARE(directTemp.size(), qsizetype(1));
        QCOMPARE(reloadedTemp, directTemp);
    }

    void projectSettingsSurviveAdditionalModelLoad()
    {
        // PRESET-08: loading a second STL after a project 3MF must keep both
        // objects and preserve the project's saved layer_height and wall_loops.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString projectPath = dir.filePath(QStringLiteral("block_016_w3.3mf"));
        const auto exported = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--layer_height"), QStringLiteral("0.16"),
            QStringLiteral("--wall_loops"), QStringLiteral("3"),
            QStringLiteral("--export-3mf"), projectPath
        }, 120000);
        QVERIFY2(exported.finished, "export-3mf timed out");
        QCOMPARE(exported.exitStatus, QProcess::NormalExit);
        QVERIFY2(exported.exitCode == 0, qPrintable(exported.stderr_));
        QVERIFY(QFileInfo::exists(projectPath));

        const QString outDir = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(outDir));
        CliResult sliceRun;
        QList<QByteArray> lines;
        sliceToGcodeLines({
            QStringLiteral("--load"), projectPath,
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--arrange")
        }, outDir, &lines, &sliceRun);
        if (QTest::currentTestFailed())
            return;

        QVERIFY2(sliceRun.stdout_.contains(QLatin1String("Objects: 2")), qPrintable(sliceRun.stdout_));
        const auto defines = matchingLines(lines, "EXCLUDE_OBJECT_DEFINE ");
        QCOMPARE(defines.size(), qsizetype(2));
        bool hasBlock = false;
        bool hasHotend = false;
        for (const auto &line : defines) {
            if (line.startsWith("EXCLUDE_OBJECT_DEFINE NAME=Block20XY.stl_"))
                hasBlock = true;
            if (line.startsWith("EXCLUDE_OBJECT_DEFINE NAME=hotend.stl_"))
                hasHotend = true;
        }
        QVERIFY2(hasBlock && hasHotend, "Both Block20XY.stl and hotend.stl must appear in EXCLUDE_OBJECT_DEFINE");
        verifyConfigValue(lines, "layer_height", "0.16");
        verifyConfigValue(lines, "wall_loops", "3");
    }

    void oversizedFilamentConfig_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("value");
        QTest::newRow("materials") << QString("filament_settings_id") << QString("Generic PLA @K1C-all");
        QTest::newRow("colours") << QString("filament_colour") << QString("#123456");
        QTest::newRow("nozzles") << QString("nozzle_diameter") << QString("0.4");
    }

    void oversizedFilamentConfig()
    {
        QFETCH(QString, key);
        QFETCH(QString, value);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // The pinned engine supports 64 extruders (including SEMM slots).
        QJsonArray entries;
        for (int i = 0; i < 65; ++i)
            entries.append(value);
        QFile file(dir.filePath("oversized.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto json = QJsonDocument(QJsonObject{{key, entries}}).toJson();
        QCOMPARE(file.write(json), json.size());
        file.close();
        const auto result = runCli({"--load", testModelPath("Block20XY.stl"),
                                    "--load-settings", file.fileName(), "--slice",
                                    "--output-dir", dir.path()});
        QVERIFY(result.finished);
        QCOMPARE(result.exitStatus, QProcess::NormalExit);
        QVERIFY(result.exitCode != 0);
        QVERIFY2(result.stderr_.contains(key + " has 65 entries, maximum is 64"),
                 qPrintable(result.stderr_));
        QVERIFY(findGcodeInDir(dir.path()).isEmpty());
    }

    void dualFilamentSliceAndProjectReload_data()
    {
        QTest::addColumn<bool>("overrideArrays");
        QTest::addColumn<bool>("incompatible");
        QTest::newRow("preset-values") << false << false;
        QTest::newRow("explicit-arrays") << true << false;
        QTest::newRow("incompatible-pla-petg") << false << true;
    }

    void dualFilamentSliceAndProjectReload()
    {
        QFETCH(bool, overrideArrays);
        QFETCH(bool, incompatible);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Route all six extrusion roles of the block to slot 2 so the K1C
        // start sequence must use its temperature. Both PLA presets allow
        // 190–240 °C, but their defaults differ by 10 °C.
        const QString second = incompatible ? QStringLiteral("CR-PETG @K1C-all")
                                            : QStringLiteral("HP Ultra PLA @K1C-all");
        QJsonObject settings{
            {"printer_settings_id", "Creality K1C 0.4 nozzle"},
            {"filament_settings_id", QJsonArray{"Generic PLA @K1C-all", second}},
            {"outer_wall_filament_id", 2}, {"inner_wall_filament_id", 2},
            {"sparse_infill_filament_id", 2}, {"internal_solid_filament_id", 2},
            {"bottom_surface_filament_id", 2}, {"top_surface_filament_id", 2}
        };
        if (overrideArrays) {
            settings.insert("filament_colour", QJsonArray{"#123456"});
            settings.insert("nozzle_temperature", QJsonArray{213, 227});
            settings.insert("nozzle_temperature_initial_layer", QJsonArray{215, 233});
            settings.insert("filament_flow_ratio", QJsonArray{0.97, 0.94});
        }
        QFile file(dir.filePath("dual.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto json = QJsonDocument(settings).toJson(QJsonDocument::Compact);
        QCOMPARE(file.write(json), json.size());
        file.close();

        QStringList args{"--load", testModelPath("Block20XY.stl"), "--arrange",
                         "--load-settings", file.fileName()};
        if (incompatible) {
            args << "--slice" << "--output-dir" << dir.path();
            const auto result = runCli(args, 120000);
            QVERIFY(result.finished);
            QCOMPARE(result.exitStatus, QProcess::NormalExit);
            QVERIFY(result.exitCode != 0);
            QVERIFY2(result.stderr_.contains("Selected nozzle temperatures are incompatible"),
                     qPrintable(result.stderr_));
            QVERIFY(findGcodeInDir(dir.path()).isEmpty());
            return;
        }
        const QString project = dir.filePath("dual.3mf");
        const auto checkSlice = [&](const QList<QByteArray> &lines) {
            verifyConfigValue(lines, "filament_settings_id",
                              "\"Generic PLA @K1C-all\";\"HP Ultra PLA @K1C-all\"");
            verifyConfigValue(lines, "filament_type", "PLA;PLA");
            if (overrideArrays)
                verifyConfigValue(lines, "filament_colour", "#123456;#F2754E");
            verifyConfigValue(lines, "nozzle_temperature", overrideArrays ? "213,227" : "220,230");
            verifyConfigValue(lines, "nozzle_temperature_initial_layer", overrideArrays ? "215,233" : "220,230");
            verifyConfigValue(lines, "filament_flow_ratio", overrideArrays ? "0.97,0.94" : "0.98,0.95");
            QVERIFY(lines.contains("T1"));
            QVERIFY(lines.contains(overrideArrays ? "M109 S233" : "M109 S230"));
        };
        QList<QByteArray> direct;
        args << "--export-3mf" << project;
        sliceToGcodeLines(args, dir.path(), &direct);
        if (QTest::currentTestFailed())
            return;
        checkSlice(direct);
        QVERIFY(QFileInfo::exists(project));

        const QString reloadDir = dir.filePath("reloaded");
        QVERIFY(QDir().mkpath(reloadDir));
        QList<QByteArray> reloaded;
        sliceToGcodeLines({"--load", project}, reloadDir, &reloaded);
        if (!QTest::currentTestFailed())
            checkSlice(reloaded);
    }

    void projectPresetIdsFollowActiveSelectionAndPreserveSlots()
    {
        // PRESET-08: when a 3MF carries both local preset IDs and stale
        // upstream *_settings_id values, reloaded G-code must report the
        // canonical active selection, canonicalize renamed aliases, preserve
        // multi-slot vectors (including empty slots, literal semicolons, and
        // unknown custom names), leave uninstalled self-contained project IDs
        // untouched, and still let explicit settings and CLI overrides win.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile dualSettings(dir.filePath(QStringLiteral("dual_ids.json")));
        QVERIFY(dualSettings.open(QIODevice::WriteOnly));
        const QByteArray dualJson = QJsonDocument(QJsonObject{
            {"printer_preset_id", "Creality CR-10 0.4 nozzle"},
            {"printer_settings_id", "Creality K1C 0.4 nozzle"},
            {"print_preset_id", "0.20mm Standard @Creality CR-10 0.4 nozzle"},
            {"print_settings_id", "0.20mm Standard @Creality K1C"},
            {"filament_presets", "Creality Generic PLA;;\"Custom;Semi\";Creality Generic PETG"},
            {"filament_settings_id", QJsonArray{"Generic PLA @K1C-all"}},
            {"layer_height", "0.16"}, {"wall_loops", "3"}
        }).toJson(QJsonDocument::Compact);
        QCOMPARE(dualSettings.write(dualJson), dualJson.size());
        dualSettings.close();

        const QString projectPath = dir.filePath(QStringLiteral("dual_ids.3mf"));
        const auto exported = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--load-settings"), dualSettings.fileName(),
            QStringLiteral("--export-3mf"), projectPath
        }, 120000);
        QVERIFY2(exported.finished, "dual-ID export-3mf timed out");
        QCOMPARE(exported.exitStatus, QProcess::NormalExit);
        QVERIFY2(exported.exitCode == 0, qPrintable(exported.stderr_));
        QVERIFY(QFileInfo::exists(projectPath));

        const QString reloadedDir = dir.filePath(QStringLiteral("reloaded"));
        QVERIFY(QDir().mkpath(reloadedDir));
        QList<QByteArray> reloadedLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), projectPath,
            QStringLiteral("--arrange")
        }, reloadedDir, &reloadedLines);
        if (QTest::currentTestFailed())
            return;

        verifyConfigValue(reloadedLines, "printer_settings_id", "Creality CR-10 0.4 nozzle");
        verifyConfigValue(reloadedLines, "print_settings_id", "0.20mm Standard @Creality CR-10 0.4 nozzle");
        verifyConfigValue(reloadedLines, "filament_settings_id",
                          "\"Generic PLA @Creality\";;\"Custom;Semi\";\"Generic PETG @Creality\"");
        verifyConfigValue(reloadedLines, "layer_height", "0.16");
        verifyConfigValue(reloadedLines, "wall_loops", "3");

        // Self-contained uninstalled custom IDs must not be overwritten by factory defaults,
        // while known tail aliases in the same slot vector still canonicalize.
        QFile customSettings(dir.filePath(QStringLiteral("custom_ids.json")));
        QVERIFY(customSettings.open(QIODevice::WriteOnly));
        const QByteArray customJson =
            R"({"printer_settings_id":"Uninstalled Custom Printer",)"
            R"("print_settings_id":"Uninstalled Custom Process",)"
            R"("filament_settings_id":["Uninstalled Custom PLA","","Custom;Semi","Creality Generic PLA"]})";
        QCOMPARE(customSettings.write(customJson), customJson.size());
        customSettings.close();

        const QString customProjectPath = dir.filePath(QStringLiteral("custom_ids.3mf"));
        const auto exportedCustom = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--load-settings"), customSettings.fileName(),
            QStringLiteral("--export-3mf"), customProjectPath
        }, 120000);
        QVERIFY2(exportedCustom.finished, "custom-ID export-3mf timed out");
        QCOMPARE(exportedCustom.exitStatus, QProcess::NormalExit);
        QVERIFY2(exportedCustom.exitCode == 0, qPrintable(exportedCustom.stderr_));
        QVERIFY(QFileInfo::exists(customProjectPath));

        const QString customReloadedDir = dir.filePath(QStringLiteral("custom_reloaded"));
        QVERIFY(QDir().mkpath(customReloadedDir));
        QList<QByteArray> customReloadedLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), customProjectPath,
            QStringLiteral("--arrange")
        }, customReloadedDir, &customReloadedLines);
        if (QTest::currentTestFailed())
            return;

        verifyConfigValue(customReloadedLines, "printer_settings_id", "Uninstalled Custom Printer");
        verifyConfigValue(customReloadedLines, "print_settings_id", "Uninstalled Custom Process");
        verifyConfigValue(customReloadedLines, "filament_settings_id",
                          "\"Uninstalled Custom PLA\";;\"Custom;Semi\";\"Generic PLA @Creality\"");

        // Explicit --load-settings and CLI overrides must still outrank the project layer.
        QFile overrideSettings(dir.filePath(QStringLiteral("override_ids.json")));
        QVERIFY(overrideSettings.open(QIODevice::WriteOnly));
        const QByteArray overrideJson = R"({"print_settings_id":"Settings Process"})";
        QCOMPARE(overrideSettings.write(overrideJson), overrideJson.size());
        overrideSettings.close();

        const QString overrideDir = dir.filePath(QStringLiteral("overridden"));
        QVERIFY(QDir().mkpath(overrideDir));
        const QString overriddenProject = dir.filePath(QStringLiteral("overridden.3mf"));
        QList<QByteArray> overrideLines;
        sliceToGcodeLines({
            QStringLiteral("--load"), projectPath,
            QStringLiteral("--load-settings"), overrideSettings.fileName(),
            QStringLiteral("--printer_settings_id"), QStringLiteral("Override Printer"),
            QStringLiteral("--export-3mf"), overriddenProject,
            QStringLiteral("--arrange")
        }, overrideDir, &overrideLines);
        if (QTest::currentTestFailed())
            return;

        verifyConfigValue(overrideLines, "printer_settings_id", "Override Printer");
        verifyConfigValue(overrideLines, "print_settings_id", "Settings Process");
        verifyConfigValue(overrideLines, "filament_settings_id",
                          "\"Generic PLA @Creality\";;\"Custom;Semi\";\"Generic PETG @Creality\"");

        // Reload the CLI export with no settings file or CLI overrides.
        // Old OWzx aliases must not resurrect the project's previous IDs.
        const QString reopenedDir = dir.filePath(QStringLiteral("overridden-reopened"));
        QVERIFY(QDir().mkpath(reopenedDir));
        QList<QByteArray> reopenedLines;
        sliceToGcodeLines({"--load", overriddenProject, "--arrange"}, reopenedDir, &reopenedLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(reopenedLines, "printer_settings_id", "Override Printer");
        verifyConfigValue(reopenedLines, "print_settings_id", "Settings Process");
        verifyConfigValue(reopenedLines, "filament_settings_id",
                          "\"Generic PLA @Creality\";;\"Custom;Semi\";\"Generic PETG @Creality\"");

        const QString materialProject = dir.filePath(QStringLiteral("material.3mf"));
        const auto materialExport = runCli({"--load", projectPath, "--filament_settings_id",
                                            "OverridePLA;;CustomPETG", "--export-3mf", materialProject});
        QVERIFY2(materialExport.finished && materialExport.exitStatus == QProcess::NormalExit
                 && materialExport.exitCode == 0, qPrintable(materialExport.stderr_));
        const QString materialDir = dir.filePath(QStringLiteral("material"));
        QVERIFY(QDir().mkpath(materialDir));
        QList<QByteArray> materialLines;
        sliceToGcodeLines({"--load", materialProject, "--arrange"}, materialDir, &materialLines);
        if (QTest::currentTestFailed())
            return;
        verifyConfigValue(materialLines, "filament_settings_id", "OverridePLA;;CustomPETG");
        verifyConfigValue(materialLines, "printer_settings_id", "Creality CR-10 0.4 nozzle");
        verifyConfigValue(materialLines, "printable_area", "0x0,300x0,300x300,0x300");
        verifyConfigValue(materialLines, "printable_height", "400");
        verifyConfigValue(materialLines, "gcode_flavor", "marlin");
    }

    void outOfBedProjectSliceFailsWithoutHanging_data()
    {
        QTest::addColumn<bool>("exceedsHeight");
        QTest::newRow("height") << true;
        QTest::newRow("footprint") << false;
    }

    void outOfBedProjectSliceFailsWithoutHanging()
    {
        QFETCH(bool, exceedsHeight);
        // CLI-03: synchronous slice failure on an out-of-bed project must exit
        // normally with a non-zero exit code and concrete stderr reason, never
        // hanging until timeout or false-passing on a crash.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString projectPath = dir.filePath(QStringLiteral("out_of_bed.3mf"));
        const auto exported = runCli({
            QStringLiteral("--load"), testModelPath(QStringLiteral("Block20XY.stl")),
            QStringLiteral("--scale-to-fit"), QStringLiteral("300,300,300"),
            QStringLiteral("--export-3mf"), projectPath
        }, 60000);
        QVERIFY2(exported.finished, "out-of-bed export-3mf timed out");
        QCOMPARE(exported.exitStatus, QProcess::NormalExit);
        QVERIFY2(exported.exitCode == 0, qPrintable(exported.stderr_));
        QVERIFY(QFileInfo::exists(projectPath));

        const QString outDir = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(outDir));
        const auto failed = runCli({
            QStringLiteral("--load"), projectPath,
            QStringLiteral("--printable_height"), exceedsHeight ? QStringLiteral("250") : QStringLiteral("450"),
            QStringLiteral("--slice"),
            QStringLiteral("--output-dir"), outDir
        }, 15000);
        QVERIFY2(failed.finished, qPrintable(QStringLiteral("Synchronous slice failure timed out: ")
                                            + failed.stderr_.right(1024)));
        QCOMPARE(failed.exitStatus, QProcess::NormalExit);
        QVERIFY2(failed.exitCode != 0, qPrintable(failed.stdout_ + failed.stderr_));
        if (exceedsHeight) {
            QVERIFY2(failed.stderr_.contains(QLatin1String("Error: slice failed on plate 1:"))
                         && failed.stderr_.contains(QLatin1String("exceeds the maximum build volume height")),
                     qPrintable(failed.stderr_));
        } else {
            // The engine may clip a partially printable model. The final
            // path check still rejects the job before any file is published.
            QVERIFY2(failed.stderr_.contains(QLatin1String("Error: plate 1: G-code exceeds the printable area or height")),
                     qPrintable(failed.stderr_));
        }
        QVERIFY2(findGcodeInDir(outDir).isEmpty(), "Failed out-of-bed slice must not write G-code");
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

    void testConfigOverrideEqualsSyntax()
    {
        QTemporaryDir eqDir;
        QTemporaryDir spaceDir;
        QVERIFY(eqDir.isValid());
        QVERIFY(spaceDir.isValid());

        QList<QByteArray> eqLines;
        CliResult eqResult;
        sliceToGcodeLines({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--layer_height=0.25")
        }, eqDir.path(), &eqLines, &eqResult, 180000);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(eqResult.stdout_.contains(QLatin1String("Config override: layer_height=0.25")));
        verifyConfigValue(eqLines, "layer_height", "0.25");

        QList<QByteArray> spaceLines;
        CliResult spaceResult;
        sliceToGcodeLines({
            QStringLiteral("--load"), modelPath(QStringLiteral("profiles/hotend.stl")),
            QStringLiteral("--layer_height"), QStringLiteral("0.25")
        }, spaceDir.path(), &spaceLines, &spaceResult, 180000);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(spaceResult.stdout_.contains(QLatin1String("Config override: layer_height=0.25")));
        verifyConfigValue(spaceLines, "layer_height", "0.25");

        const auto bad = runCli({QStringLiteral("--bogus=1")});
        QVERIFY(bad.exitCode != 0);
    }
};

QTEST_MAIN(CliTests)
#include "CliTests.moc"
