// Exercise the streaming slicer hand-off and the external text reader on
// identical input. Keep libslic3r before Qt to avoid the emit macro.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/LocalesUtils.hpp>
#include <libslic3r/PrintConfig.hpp>

#include "core/services/PreviewRenderPackage.h"
#include "core/util/RuntimeResources.h"

#include <QScopedValueRollback>
#include <QTemporaryFile>
#include <QtTest>

#include <cstring>

using namespace OWzx;

namespace
{
const QStringList toolColors{"#db1436", "#111111", "#127ec7"};
const QString gray = "#404040";

std::shared_ptr<PreviewRenderPackage> fromText(const QByteArray &data,
                                               const PreviewPackOptions &options = {})
{
  QTemporaryFile file;
  if (!file.open() || file.write(data) != data.size() || !file.flush())
    return {};
  file.close();
  return PreviewGeometryBuilder::buildFromGCodeFile(file.fileName(), options);
}

std::shared_ptr<PreviewRenderPackage> fromProcessor(const QByteArray &data)
{
  // Use the same streaming entry as GCode::do_export. The compatible tag
  // table accepts ;LAYER_CHANGE, ;PAUSE_PRINT and ;COLOR_CHANGE.
  QScopedValueRollback<bool> tags(Slic3r::GCodeProcessor::s_IsBBLPrinter, false);
  Slic3r::CNumericLocalesSetter locale;
  Slic3r::FullPrintConfig config;
  config.gcode_flavor.value = Slic3r::gcfMarlinFirmware;
  config.filament_diameter.values = {1.75, 1.75, 1.75};
  config.filament_map.values = {1, 1, 1};
  Slic3r::GCodeProcessor processor;
  processor.initialize("preview-color-events.gcode");
  processor.initialize_result_moves();
  processor.apply_config(config);
  processor.process_buffer(data.constData(), size_t(data.size()));
  processor.finalize(false);
  return PreviewGeometryBuilder::buildFromProcessorResult(processor.get_result(), {});
}

QVector<PreviewPackedSegment> unpack(const PreviewPackOutput &packed)
{
  const auto &bytes = packed.gcv1Data;
  int count = 0;
  if (bytes.size() < 8 || !bytes.startsWith("GCV1"))
    return {};
  std::memcpy(&count, bytes.constData() + 4, sizeof(count));
  if (count <= 0 || bytes.size() != 8 + qsizetype(count) * qsizetype(sizeof(PreviewPackedSegment)))
    return {};
  QVector<PreviewPackedSegment> rows(count);
  std::memcpy(rows.data(), bytes.constData() + 8, size_t(bytes.size() - 8));
  return rows;
}

QString rgb(const PreviewPackedSegment &row)
{
  return PreviewStyle::colorHex({row.r, row.g, row.b});
}

QVector<PreviewPackedSegment> extrusions(const PreviewRenderPackage &pkg, int mode)
{
  PreviewPackOptions options;
  options.viewMode = mode;
  options.configuredExtruderColors = toolColors;
  options.showToolChanges = options.showSeamMarks = false;
  return unpack(PreviewGeometryBuilder::packSegments(pkg, options));
}

void verifySwitches(const PreviewRenderPackage &pkg, const QList<int> &targets)
{
  QCOMPARE(pkg.toolChangeCount, targets.size());
  QCOMPARE(pkg.toolChangePositions.size(), targets.size());
  QCOMPARE(pkg.kindCounts[PreviewKindToolChange], targets.size());
  for (int i = 0; i < targets.size(); ++i)
  {
    const auto &pos = pkg.toolChangePositions[i];
    QCOMPARE(pos.extruderId, targets[i]);
    QVERIFY(pos.moveIndex >= 0 && pos.moveIndex < pkg.moveCount);
    const auto &marker = pkg.segments.at(size_t(pos.moveIndex));
    QCOMPARE(marker.kind, int(PreviewKindToolChange));
    QCOMPARE(marker.move, pos.moveIndex);
    QCOMPARE(marker.extruder_id, targets[i]);
    QVERIFY(marker.gcodeLine > 0);
    if (!pkg.sourceIndex)
    {
      QCOMPARE(pkg.directMoveLineIndex.size(), pkg.segments.size());
      QCOMPARE(pkg.directMoveLineIndex[size_t(pos.moveIndex)], quint32(marker.gcodeLine));
    }
  }
}
} // namespace

class PreviewColorEventTests final : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase()
  {
    // This suite invokes GCodeProcessor directly without a project service.
    OWzx::initializeEnginePaths();
  }

  void processorMovesSurviveLargeBufferLifecycle()
  {
    using namespace Slic3r;
    using MoveVertex = GCodeProcessorResult::MoveVertex;
    constexpr size_t threshold = 4 * 1024 * 1024;
    constexpr size_t moveCount = threshold / sizeof(MoveVertex) + 1;
    const auto makeMove = [](size_t index) {
      MoveVertex move;
      move.type = EMoveType::Extrude;
      move.position = Vec3f(float(index), -0.5f * float(index), 1.25f);
      move.time = {0.25f * float(index), 0.5f * float(index)};
      move.gcode_id = static_cast<unsigned int>(index + 10);
      move.layer_id = static_cast<unsigned int>(index / 100);
      move.extruder_id = static_cast<unsigned char>(index % 3);
      return move;
    };
    const auto matchesMove = [&makeMove](const MoveVertex &actual, size_t index) {
      const auto expected = makeMove(index);
      return actual.type == expected.type && actual.position == expected.position &&
             actual.time == expected.time && actual.gcode_id == expected.gcode_id &&
             actual.layer_id == expected.layer_id && actual.extruder_id == expected.extruder_id;
    };

    GCodeProcessorResult source{};
    source.moves.push_back(makeMove(0));
    QVERIFY(source.moves.capacity() * sizeof(MoveVertex) < threshold);
    source.moves.reserve(moveCount);
    QCOMPARE(source.moves.size(), size_t(1));
    QVERIFY(matchesMove(source.moves.front(), 0));
    for (size_t i = 1; i < moveCount; ++i)
      source.moves.push_back(makeMove(i));

    GCodeProcessorResult copy{};
    copy.moves.push_back(makeMove(1));
    copy = source;
    QCOMPARE(source.moves.size(), moveCount);
    QCOMPARE(copy.moves.size(), moveCount);
    source.moves.front().gcode_id = 0;
    QVERIFY(matchesMove(copy.moves.front(), 0));
    QVERIFY(matchesMove(copy.moves[moveCount / 2], moveCount / 2));
    QVERIFY(matchesMove(copy.moves.back(), moveCount - 1));

    const auto *storage = copy.moves.data();
    source = std::move(copy);
    QCOMPARE(source.moves.data(), storage);
    QCOMPARE(source.moves.size(), moveCount);
    QVERIFY(matchesMove(source.moves.front(), 0));
    QVERIFY(matchesMove(source.moves[moveCount / 2], moveCount / 2));
    QVERIFY(matchesMove(source.moves.back(), moveCount - 1));

    for (auto *result : {&source, &copy}) {
      result->reset();
      QVERIFY(result->moves.empty());
      QCOMPARE(result->moves.capacity(), size_t(0));
      result->moves.push_back(makeMove(7));
      QCOMPARE(result->moves.size(), size_t(1));
      QVERIFY(matchesMove(result->moves.front(), 7));
    }
  }

  void estimatedStatisticsResetClearsEveryMode()
  {
    Slic3r::PrintEstimatedStatistics statistics;
    for (auto &mode : statistics.modes)
    {
      mode.time = 12.5;
      mode.prepare_time = 2.5f;
      mode.custom_gcode_times.push_back({Slic3r::CustomGCode::PausePrint, {3.f, 4.f}});
    }

    statistics.reset();
    for (const auto &mode : statistics.modes)
    {
      QCOMPARE(mode.time, 0.0);
      QCOMPARE(mode.prepare_time, 0.0f);
      QVERIFY(mode.custom_gcode_times.empty());
    }
  }

  void linearRunsRespectLiveLimits()
  {
    using namespace Slic3r;
    CNumericLocalesSetter locale;
    QScopedValueRollback<bool> tags(GCodeProcessor::s_IsBBLPrinter, false);
    for (auto flavor : {gcfMarlinFirmware, gcfMarlinLegacy, gcfKlipper}) {
      FullPrintConfig config;
      config.gcode_flavor.value = flavor;
      GCodeProcessor batch, split, preview;
      for (auto *p : {&batch, &split, &preview}) {
        p->initialize("limits.gcode");
        p->initialize_result_moves(p == &preview ? GCodeProcessor::Output::Preview
                                                : GCodeProcessor::Output::Export);
        p->apply_config(config);
      }
      std::string text = "G90\nM83\nG1 X10 Y10 Z.2 F1200\n";
      for (int n = 0; n < 8; ++n) {
        text += n % 2 == 0 ?
          "M201 X300 Y450\nM203 X15 Y20\nM204 S250\nM205 X2 Y3 J0\n" :
          "M201 X3000 Y4000\nM203 X180 Y200\nM204 S1800\nM205 X12 Y15 J0.02\n";
        if (flavor == gcfKlipper)
          text += n % 2 == 0 ? "SET_VELOCITY_LIMIT VELOCITY=15 ACCEL=250 SQUARE_CORNER_VELOCITY=2\n" :
                               "SET_VELOCITY_LIMIT VELOCITY=180 ACCEL=1800 SQUARE_CORNER_VELOCITY=12\n";
        for (int i = 0; i < 24; ++i)
          text += "G1 X110 E2 F7200\nG1 Y50 E1\nG1 X10 E2\nG0 Y10\nG1 E-.2\nG1 E.2\n";
      }
      batch.process_buffer(text);
      preview.process_buffer(text);
      preview.finalize(false);
      // A new input buffer on every line must produce the same machine state.
      for (size_t pos = 0; pos < text.size();) {
        const size_t newline = text.find('\n', pos);
        QVERIFY(newline != std::string::npos);
        const size_t end = newline + 1;
        split.process_buffer(text.data() + pos, end - pos);
        pos = end;
      }
      batch.finalize(false);
      split.finalize(false);
      const auto &moves = batch.get_result().moves;
      const auto &expected = split.get_result().moves;
      QCOMPARE(moves.size(), expected.size());
      const auto &replayed = preview.get_result().moves;
      QCOMPARE(replayed.size(), moves.size());
      size_t slow = 0, fast = 0;
      for (size_t i = 0; i < moves.size(); ++i) {
        const auto &v = moves[i], &ref = expected[i];
        const auto &fileMove = replayed[i];
        QVERIFY(fileMove.gcode_id == v.gcode_id && fileMove.position == v.position &&
                fileMove.time == v.time && fileMove.layer_duration == v.layer_duration &&
                fileMove.actual_feedrate == v.actual_feedrate && fileMove.type == v.type &&
                fileMove.internal_only == v.internal_only);
        QVERIFY(v.gcode_id == ref.gcode_id && v.position == ref.position && v.time == ref.time &&
                v.actual_feedrate == ref.actual_feedrate && v.jerk == ref.jerk &&
                v.acceleration == ref.acceleration && v.type == ref.type);
        if (v.type == EMoveType::Extrude && v.internal_only) {
          slow += v.actual_feedrate > 0 && v.actual_feedrate <= 20.f;
          fast += v.actual_feedrate > 50.f;
        }
      }
      QVERIFY(slow > 100 && fast > 100);
      for (auto mode : {PrintEstimatedStatistics::ETimeMode::Normal, PrintEstimatedStatistics::ETimeMode::Stealth}) {
        QCOMPARE(batch.get_time(mode), split.get_time(mode));
        QCOMPARE(preview.get_time(mode), batch.get_time(mode));
      }
    }
  }

  void plannerSpeedVertices()
  {
    using namespace Slic3r;
    CNumericLocalesSetter locale;
    QScopedValueRollback<bool> tags(GCodeProcessor::s_IsBBLPrinter, false);
    // Mix long runs (two ramp vertices), short strokes and direction changes
    // across multiple lookahead flushes, with an option at a batch boundary.
    std::string text = "G90\nM83\nG1 X10 Y10 Z.2 F1200\nM204 S700\n";
    for (int i = 0; i < 700; ++i) {
      text += "G1 X120 E3 F3600\nG1 Y10.02 E.001\nG1 X10 E2 F2400\nG1 Y10 E.002\n";
      if (i == 63)
        text += ";PAUSE_PRINT\nG1 Z.4 F600\n";
      if (i == 301)
        text += "M400\nM104 S212\nM106 S160\n";
    }
    for (auto flavor : {gcfMarlinFirmware, gcfMarlinLegacy, gcfKlipper}) {
      FullPrintConfig config;
      config.gcode_flavor.value = flavor;
      GCodeProcessor processor;
      processor.initialize("planner.gcode");
      processor.initialize_result_moves();
      processor.apply_config(config);
      processor.process_buffer(text);
      processor.finalize(false);
      const auto &moves = processor.get_result().moves;
      size_t ramps = 0, pairs = 0, pauses = 0, interpolated = 0;
      for (size_t i = 1; i < moves.size(); ++i) {
        const auto &v = moves[i];
        if (v.type == EMoveType::Pause_Print)
          ++pauses;
        if (!v.internal_only || v.type != EMoveType::Extrude)
          continue;
        ++ramps;
        size_t end = i + 1;
        while (end < moves.size() && moves[end].internal_only)
          ++end;
        QVERIFY(end < moves.size() && end - i <= 2);
        pairs += end - i == 2;
        const auto &target = moves[end];
        QCOMPARE(v.gcode_id, target.gcode_id);
        QCOMPARE(v.layer_id, target.layer_id);
        QCOMPARE(v.feedrate, target.feedrate);
        QCOMPARE(v.fan_speed, target.fan_speed);
        QCOMPARE(v.mm3_per_mm, target.mm3_per_mm);
        QCOMPARE(v.time[0], 0.f);
        QCOMPARE(v.time[1], 0.f);
        QVERIFY(v.actual_feedrate > 0.f);
        const auto &prev = moves[i - 1];
        QVERIFY((v.position - prev.position).dot(target.position - v.position) > 0.f);
        // Recover the interpolation fraction independently on long strokes.
        size_t begin = i - 1;
        while (begin > 0 && moves[begin].internal_only)
          --begin;
        const auto &start = moves[begin];
        const float dx = target.position.x() - start.position.x();
        if (start.type == target.type && std::abs(dx) > 100.f) {
          const float t = (v.position.x() - start.position.x()) / dx;
          const float expected = start.delta_extruder + t * (target.delta_extruder - start.delta_extruder);
          QVERIFY(std::abs(v.delta_extruder - expected) < 1e-5f);
          ++interpolated;
        }
      }
      QCOMPARE(pauses, size_t(1));
      QVERIFY(interpolated > 1000);
      QVERIFY(ramps > 1000);
      QVERIFY(pairs > 500);
    }
  }

  void decodedLayersMatchStreamingMotion()
  {
    using namespace Slic3r;
    CNumericLocalesSetter locale;
    QScopedValueRollback<bool> tags(GCodeProcessor::s_IsBBLPrinter, false);
    // Keep each buffer boundary identical. Include a small layer, a layer
    // longer than the decode budget, and an unterminated final move.
    std::string dense;
    for (int i = 0; i < 8500; ++i) {
      dense += "G1 X.003456789 Y-.000019 E.0002 F1500 ; travel text G1 X50\r\n";
      dense += "G1 Y.000019 X1 X-.003456789 E.0002\n";
      if (i == 8190)
        dense += "M204 S700\nG92 E0\n;LAYER_CHANGE\nG1 Z.2\n";
    }
    const std::vector<std::string> layers = {
      "G90\nM83\nG1 X10 Y10 Z.2 F1200\nG91\n",
      dense,
      std::string(4096, ';') + "\r\nG90\nG0 X12 Y12\nG1\tX13 Y14\nG1 X1e1 Y14 E.125\n"
        "G1 X15.5 F600\rG1 Y11.75\r\nG92 E0\nG1 X16 Y12 E.2",
    };
    for (auto flavor : {gcfMarlinFirmware, gcfMarlinLegacy, gcfKlipper}) {
      FullPrintConfig config;
      config.gcode_flavor.value = flavor;
      GCodeProcessor stream, decoded;
      for (auto *processor : {&stream, &decoded}) {
        processor->initialize("decoded-layers.gcode");
        processor->initialize_result_moves();
        processor->apply_config(config);
      }
      for (const auto &layer : layers) {
        GCodeProcessor::ParsedLayer prepared(layer);
        QVERIFY(prepared.text() == layer);
        stream.process_buffer(layer);
        decoded.process_layer(prepared);
      }
      stream.finalize(false);
      decoded.finalize(false);
      const auto &expected = stream.get_result().moves;
      const auto &actual = decoded.get_result().moves;
      QVERIFY(expected.size() > 17000);
      QCOMPARE(actual.size(), expected.size());
      for (size_t i = 0; i < actual.size(); ++i) {
        const auto &a = actual[i], &b = expected[i];
        QVERIFY2(a.gcode_id == b.gcode_id && a.type == b.type && a.position == b.position &&
                     a.delta_extruder == b.delta_extruder && a.feedrate == b.feedrate &&
                     a.actual_feedrate == b.actual_feedrate && a.time == b.time &&
                     a.layer_id == b.layer_id && a.internal_only == b.internal_only,
                 qPrintable(QStringLiteral("Move %1 differs").arg(i)));
      }
      for (auto mode : {PrintEstimatedStatistics::ETimeMode::Normal, PrintEstimatedStatistics::ETimeMode::Stealth})
        QCOMPARE(decoded.get_time(mode), stream.get_time(mode));
    }
  }

  void moveBoundsAndWipesAcrossPartitions()
  {
    using namespace Slic3r;
    for (size_t n : {65535u, 65536u, 131075u}) {
      GCodeProcessor processor;
      processor.initialize("move-partitions.gcode");
      processor.apply_config(FullPrintConfig{});
      auto &moves = processor.result().moves;
      moves.resize(n);
      auto extrude = [&](size_t i, int object, int tool, float x, float z) {
        auto &move = moves[i];
        move.type = EMoveType::Extrude;
        move.object_label_id = object;
        move.extruder_id = tool;
        move.position = Vec3f(x, 10.f, z);
        move.print_z = z;
      };
      extrude(0, 7, 0, 10, 1);
      extrude(3, 9, 1, 300, 300);
      moves[3].extrusion_role = erCustom;
      extrude(n / 2 - 2, 9, 1, 10, 1);
      extrude(n / 2, 7, 0, 11, 250);
      extrude(n - 2, 7, 0, -10, 1);
      extrude(n - 1, 2, 1, 250, 1);
      moves[n / 2 - 1].type = EMoveType::Wipe;
      moves[n / 2 + 1].type = EMoveType::Wipe;
      QVERIFY(!processor.check_multi_extruder_gcode_valid(
          1, {{0, 0}, {200, 0}, {200, 200}, {0, 200}}, 200., {}, {}, {}, {1, 1}, {}));
      const auto &errors = processor.get_result().gcode_check_result;
      QCOMPARE(errors.error_code, 12);
      using Errors = std::vector<std::pair<int, int>>;
      QVERIFY(errors.print_area_error_infos.at(0) == Errors({{1, 2}, {0, 7}}));
      QVERIFY(errors.print_height_error_infos.at(0) == Errors({{0, 7}}));
      processor.finalize(false);
      for (size_t i : {n / 2 - 1, n / 2 + 1}) {
        QCOMPARE(moves[i].width, 0.05f);
        QCOMPARE(moves[i].height, 0.05f);
      }
      QCOMPARE(moves[n / 2].width, 0.f);
    }
  }

  void objectMassBoundsIncludeAxisAlignedBeads()
  {
    using namespace Slic3r;
    CNumericLocalesSetter locale;
    QScopedValueRollback<bool> tags(GCodeProcessor::s_IsBBLPrinter, false);
    for (bool belt : {false, true}) {
      FullPrintConfig config;
      config.gcode_flavor.value = gcfMarlinFirmware;
      config.belt_printer.value = belt;
      config.belt_slice_rotation_angle.value = 45.;
      GCodeProcessor processor;
      processor.initialize("mass-bounds.gcode");
      processor.initialize_result_moves();
      processor.apply_config(config);
      processor.set_mass_locator([](const Vec3d &, bool support) {
        return GCodeProcessor::MassLocation{0, support ? -1 : 0};
      }, std::vector<GCodeProcessorResult::ObjectMass>(1));
      processor.process_buffer(
          "G90\nM83\nG1 X1 Y2 Z1 F1200\n"
          ";LAYER_CHANGE\n;HEIGHT:0.25\n;TYPE:Inner wall\nG1 X5 E1\n"
          ";LAYER_CHANGE\n;TYPE:Support\nG1 Y6 E1\n"
          ";TYPE:Brim\nG1 X9 E1\n"
          ";TYPE:Custom\nG1 X11 E1\n");
      processor.finalize(false);

      const auto &result = processor.get_result();
      const auto &plate = result.plate_mass;
      const auto &object = result.object_masses.at(0);
      const auto &body = result.body_masses.at(0);
      const auto &support = result.support_masses.at(0);
      QVERIFY(plate.box.defined && object.box.defined && body.box.defined && support.box.defined);
      QVERIFY(plate.box.min == Vec3d(1, 2, 0.75) && plate.box.max == Vec3d(9, 6, 1));
      QVERIFY(object.box.min == Vec3d(1, 2, 0.75) && object.box.max == Vec3d(5, 2, 1));
      QVERIFY(body.box.min == object.box.min && body.box.max == object.box.max);
      QVERIFY(support.box.min == Vec3d(5, 2, 0.75) && support.box.max == Vec3d(5, 6, 1));
      QCOMPARE(plate.belt_box.defined, belt);
      QCOMPARE(object.belt_box.defined, belt);
      QCOMPARE(body.belt_box.defined, belt);
      QCOMPARE(support.belt_box.defined, belt);
      QCOMPARE(plate.printed_up_to_layer.size(), size_t(2));
      QCOMPARE(plate.printed_up_to_layer.front().mass, object.total().mass);
      QCOMPARE(plate.total().mass, 3 * object.total().mass);
      QCOMPARE(body.total().mass, object.total().mass);
      QCOMPARE(support.total().mass, object.total().mass);
    }
  }

  void layerEvents_data()
  {
    QTest::addColumn<QByteArray>("second");
    QTest::addColumn<QByteArray>("third");
    QTest::addColumn<QStringList>("bands");
    QTest::addColumn<QList<int>>("neutral");
    QTest::addColumn<QStringList>("expected");
    const QByteArray change = ";COLOR_CHANGE,T0,#00FF88\n";
    const QByteArray again = ";COLOR_CHANGE,T0,#8822DD\n";
    const QByteArray pause = ";PAUSE_PRINT\n";
    const QByteArray custom = ";CUSTOM_GCODE\n";
    const QString base = toolColors[0];
    const QString green = "#00ff88";
    const QString violet = "#8822dd";
    QTest::newRow("no-events") << QByteArray{} << QByteArray{} << QStringList{}
        << QList<int>{} << QStringList{base, base, base, base};
    QTest::newRow("pause-only") << pause << QByteArray{} << QStringList{}
        << QList<int>{1} << QStringList{base, gray, base, base};
    QTest::newRow("custom-only") << custom << QByteArray{} << QStringList{}
        << QList<int>{1} << QStringList{base, gray, base, base};
    QTest::newRow("change-then-pause") << change << pause << QStringList{"#00FF88"}
        << QList<int>{2} << QStringList{base, green, gray, green};
    QTest::newRow("change-and-pause") << (change + pause) << QByteArray{} << QStringList{"#00FF88"}
        << QList<int>{1} << QStringList{base, gray, green, green};
    QTest::newRow("options-before-change") << (custom + pause + change) << again
        << QStringList{"#00FF88", "#8822DD"} << QList<int>{1}
        << QStringList{base, gray, violet, violet};
    QTest::newRow("two-changes-one-layer") << (change + again) << QByteArray{}
        << QStringList{"#00FF88", "#8822DD"} << QList<int>{}
        << QStringList{base, violet, violet, violet};
    QTest::newRow("missing-colors") << QByteArray(";COLOR_CHANGE,T0\n") << QByteArray(";COLOR_CHANGE,T0\n")
        << QStringList{"#0B2C7A", "#1C8891"} << QList<int>{}
        << QStringList{base, "#0b2c7a", "#1c8891", "#1c8891"};
  }

  void layerEvents()
  {
    QFETCH(QByteArray, second);
    QFETCH(QByteArray, third);
    QFETCH(QStringList, bands);
    QFETCH(QList<int>, neutral);
    QFETCH(QStringList, expected);
    const QByteArray code =
        "G90\nM83\nT0\n;LAYER_CHANGE\n;TYPE:Inner wall\nG1 Z0.2 F1200\nG1 X10 E1\n"
        ";LAYER_CHANGE\n" + second + "G1 Z0.4\nG1 X20 E1\n"
        ";LAYER_CHANGE\n" + third + "G1 Z0.6\nG1 X30 E1\n"
        ";LAYER_CHANGE\nG1 Z0.8\nG1 X40 E1\n";
    for (const auto &pkg : {fromProcessor(code), fromText(code)})
    {
      QVERIFY(pkg);
      QCOMPARE(pkg->layerCount, 4);
      QCOMPARE(pkg->tickMarks.size(), second.count('\n') + third.count('\n'));
      for (int i = 0; i < pkg->tickMarks.size(); ++i)
        QCOMPARE(pkg->tickMarks[i].tick, i < second.count('\n') ? 1 : 2);
      QCOMPARE(pkg->colorPrintBands, bands);
      QCOMPARE(pkg->colorPrintOptionLayers, neutral);
      QCOMPARE(pkg->hasColorPrintBands(), !bands.isEmpty() || !neutral.isEmpty());
      QCOMPARE(pkg->extruderUsedLength.keys(), QList<int>{0});
      QCOMPARE(pkg->extruderUsedLength.value(0), 4.);
      for (int mode : {PreviewVT_Filament, PreviewVT_Summary, PreviewVT_Tool})
      {
        const auto rows = extrusions(*pkg, mode);
        QCOMPARE(rows.size(), 4);
        for (int layer = 0; layer < rows.size(); ++layer)
        {
          QCOMPARE(rows[layer].layer, layer);
          QCOMPARE(rows[layer].extruder_id, 0);
          QCOMPARE(rgb(rows[layer]), mode == PreviewVT_Tool ? toolColors[0] : expected[layer]);
          const int band = pkg->colorPrintBandIdFor(layer, 0);
          if (neutral.contains(layer))
            QCOMPARE(band, pkg->colorPrintBandCount() - 1);
          if (!pkg->hasColorPrintBands())
            QCOMPARE(band, -1);
        }
      }
    }
  }

  void sparseToolsKeepIndependentChanges()
  {
    const QByteArray code =
        "G90\nM83\nT0\n;LAYER_CHANGE\n;TYPE:Inner wall\nG1 Z0.2 F1200\nG1 X10 E1\n"
        ";LAYER_CHANGE\n;COLOR_CHANGE,T0,#00FF88\nG1 Z0.4\nG1 X20 E1\n"
        "T2\n;COLOR_CHANGE,T2,#8822DD\nG1 X30 E2\n"
        "T0\nG1 X40 E1\n;LAYER_CHANGE\nG1 Z0.6\nT2\nG1 X50 E2\n";
    for (const auto &pkg : {fromProcessor(code), fromText(code)})
    {
      QVERIFY(pkg);
      verifySwitches(*pkg, {2, 0, 2});
      QCOMPARE(pkg->extruderUsedLength.keys(), (QList<int>{0, 2}));
      QCOMPARE(pkg->extruderUsedLength.value(0), 3.);
      QCOMPARE(pkg->extruderUsedLength.value(2), 4.);
      QCOMPARE(pkg->colorPrintExtruderCount, 3);
      QCOMPARE(pkg->colorPrintBandIdFor(1, 0), 3);
      QCOMPARE(pkg->colorPrintBandIdFor(1, 2), 4);
      QCOMPARE(pkg->colorPrintBandIdFor(2, 2), 4);
      const QList<int> layers{0, 1, 1, 1, 2};
      const QList<int> tools{0, 0, 2, 0, 2};
      const QStringList colors{toolColors[0], "#00ff88", "#8822dd", "#00ff88", "#8822dd"};
      for (int mode : {PreviewVT_Filament, PreviewVT_Summary, PreviewVT_Tool})
      {
        const auto rows = extrusions(*pkg, mode);
        QCOMPARE(rows.size(), layers.size());
        for (int i = 0; i < rows.size(); ++i)
        {
          QCOMPARE(rows[i].layer, layers[i]);
          QCOMPARE(rows[i].extruder_id, tools[i]);
          QCOMPARE(rgb(rows[i]), mode == PreviewVT_Tool ? toolColors[tools[i]] : colors[i]);
        }
      }
    }
  }

  void printZOnlyEventsAreSortedBeforeIndexing()
  {
    Slic3r::GCodeProcessorResult result{};
    for (int i = 1; i <= 4; ++i)
    {
      Slic3r::GCodeProcessorResult::MoveVertex move;
      move.type = Slic3r::EMoveType::Extrude;
      move.extrusion_role = Slic3r::erPerimeter;
      move.position = Slic3r::Vec3f(float(i), 0.f, 0.2f * i);
      move.delta_extruder = 1.f;
      move.extruder_id = 2;
      result.moves.push_back(move);
    }
    result.custom_gcode_per_print_z = {
        {0.8, Slic3r::CustomGCode::ColorChange, 3, "#123456", ""},
        {0.4, Slic3r::CustomGCode::ColorChange, 3, "#00FF88", ""},
        {0.6, Slic3r::CustomGCode::Custom, 3, "", "M117 hello"},
        {1.0, Slic3r::CustomGCode::PausePrint, 3, "", ""}};
    const auto pkg = PreviewGeometryBuilder::buildFromProcessorResult(result, {});
    QVERIFY(pkg);
    QCOMPARE(pkg->tickMarks.size(), 3);
    QCOMPARE(pkg->tickMarks.first().extruder, 2);
    QCOMPARE(pkg->colorPrintBands, (QStringList{"#00FF88", "#123456"}));
    QCOMPARE(pkg->colorPrintOptionLayers, QList<int>{2});
    const auto rows = extrusions(*pkg, PreviewVT_Filament);
    QCOMPARE(rows.size(), 4);
    QCOMPARE(rgb(rows[0]), toolColors[2]);
    QCOMPARE(rgb(rows[1]), "#00ff88");
    QCOMPARE(rgb(rows[2]), gray);
    QCOMPARE(rgb(rows[3]), "#123456");
  }

  void relocatedMarkerDoesNotReselectTool()
  {
    const QByteArray code =
        "G90\nM83\nT0\n;LAYER_CHANGE\n;TYPE:Inner wall\nG1 Z0.2 F1200\nG1 X10 E1\n"
        ";LAYER_CHANGE\n;COLOR_CHANGE,T0,#00FF88\nT2\nG1 Z0.4\nG1 X20 E1\n"
        "T0\nG1 X30 E1\n";
    for (const auto &pkg : {fromProcessor(code), fromText(code)})
    {
      QVERIFY(pkg);
      verifySwitches(*pkg, {2, 0});
      const auto rows = extrusions(*pkg, PreviewVT_Filament);
      QCOMPARE(rows.size(), 3);
      QCOMPARE(rgb(rows[0]), toolColors[0]);
      QCOMPARE(rgb(rows[1]), toolColors[2]);
      QCOMPARE(rgb(rows[2]), "#00ff88");
    }
  }

  void optionVertexWithoutMetadata()
  {
    Slic3r::GCodeProcessorResult result{};
    Slic3r::GCodeProcessorResult::MoveVertex move;
    move.type = Slic3r::EMoveType::Pause_Print;
    result.moves.push_back(move);
    move.type = Slic3r::EMoveType::Extrude;
    move.position = Slic3r::Vec3f(10.f, 0.f, 0.2f);
    move.delta_extruder = 1.f;
    result.moves.push_back(move);
    const auto pkg = PreviewGeometryBuilder::buildFromProcessorResult(result, {});
    QVERIFY(pkg);
    QCOMPARE(pkg->colorPrintOptionLayers, QList<int>{0});
    const auto rows = extrusions(*pkg, PreviewVT_Summary);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rgb(rows.first()), gray);
  }

  void invalidToolsLeaveNoTrace()
  {
    const QList<QByteArray> ignored{"T255", "T1000", "T1001", "T1100", "T65279", "T65535",
                                   "T-1", "T-0", "T256", "T99999999999999999999",
                                   "T?", "Tx", "Tc", "T1x", "T1.5", "T+1", "T 1"};
    QByteArray code = "G90\nM83\nT2 H0\nG1 Z0.2 F1200\nG1 X1 E1\n";
    for (int i = 0; i < ignored.size(); ++i)
      code += ignored[i] + " ; ignored\nG1 X" + QByteArray::number(i + 2) + " E1\n";
    code += ";COLOR_CHANGE,T255,#121212\n; MANUAL_TOOL_CHANGE T65535\n"
            "; machine_start_gcode = ;COLOR_CHANGE,T0,#111111\n"
            "; note PAUSE_PRINT or CUSTOM_GCODE\nT2\n";
    const auto pkg = fromText(code);
    QVERIFY(pkg);
    verifySwitches(*pkg, {2});
    QVERIFY(pkg->tickMarks.isEmpty());
    QVERIFY(!pkg->hasColorPrintBands());
    QCOMPARE(pkg->colorPrintExtruderCount, 3);
    QCOMPARE(pkg->extruderUsedLength.keys(), QList<int>{2});
    QCOMPARE(pkg->extruderUsedWeight.keys(), QList<int>{2});
    QCOMPARE(pkg->extruderSegmentCounts.keys(), QList<int>{2});
    QCOMPARE(pkg->extruderUsedLength.value(2), double(ignored.size() + 1));
    const auto rows = extrusions(*pkg, PreviewVT_Filament);
    QCOMPARE(rows.size(), ignored.size() + 1);
    for (const auto &row : rows)
    {
      QCOMPARE(row.extruder_id, 2);
      QCOMPARE(rgb(row), toolColors[2]);
    }
  }

  void externalFileDeterminesToolLimits()
  {
    const QByteArray moves = "M83\nT1\nG1 X10 Z0.2 E1 F1200\nT2\nG1 X20 E2\n";
    for (const auto &code : {
        "; HEADER_BLOCK_START\n; filament_diameter: 1.75,1.75\n; HEADER_BLOCK_END\n" + moves,
        moves + "; CONFIG_BLOCK_START\n; filament_diameter = 1.75,1.75\n; CONFIG_BLOCK_END\n"})
    {
      const auto pkg = fromText(code);
      QVERIFY(pkg);
      verifySwitches(*pkg, {1});
      QCOMPARE(pkg->extruderUsedLength.keys(), QList<int>{1});
      QCOMPARE(pkg->extruderUsedLength.value(1), 3.);
      QCOMPARE(pkg->colorPrintExtruderCount, 2);
    }
    PreviewPackOptions local;
    local.configuredExtruderColors = {"#ffffff"};
    const auto external = fromText(
        "; filament_diameter = 1.75\nM83\nT254\nG1 X10 Z0.2 E1 F1200\n"
        "T255\nG1 X20 E2\n; MANUAL_TOOL_CHANGE T2\nG1 X30 E1\n", local);
    QVERIFY(external);
    verifySwitches(*external, {254, 2});
    QCOMPARE(external->extruderUsedLength.keys(), (QList<int>{2, 254}));
    QCOMPARE(external->extruderUsedLength.value(254), 3.);
    QCOMPARE(external->extruderUsedLength.value(2), 1.);
    QCOMPARE(external->colorPrintExtruderCount, 255);
  }

  void optionAndMotionColors()
  {
    const auto pkg = fromText(
        "M83\nT2\n; PAUSE_PRINTING\n;TYPE:Outer wall\n;HEIGHT:0.2\n"
        "M204 S100\nM205 X1\nG1 X10 E1 F600\nG1 X0 E1\n"
        "M204 S200\nM205 X2\nG1 X20 F1200\n"
        "M204 S300\nM205 X3\n;WIPE_START\nG1 X30 F1800\n;WIPE_END\nG10\nG11\n");
    QVERIFY(pkg);
    for (int count : pkg->kindCounts)
      QVERIFY(count > 0);
    PreviewPackOptions options;
    options.configuredExtruderColors = toolColors;
    options.showTravelMoves = options.showWipeMoves = true;
    options.showRetractMoves = options.showUnretractMoves = true;
    const QStringList fixed{"", "#38489b", "#cd22d6", "#49adcf", "#ffff00", "#e6e6e6", "#c1be63"};
    for (int mode = 0; mode < PreviewVT_ModeCount; ++mode)
    {
      options.viewMode = mode;
      const auto packed = PreviewGeometryBuilder::packSegments(*pkg, options);
      const auto rows = unpack(packed);
      QCOMPARE(rows.size(), pkg->moveCount);
      const bool motion = mode == PreviewVT_Speed || mode == PreviewVT_ActualSpeed
          || mode == PreviewVT_Acceleration || mode == PreviewVT_Jerk;
      if (motion)
      {
        const float step = mode == PreviewVT_Acceleration ? 100.f : mode == PreviewVT_Jerk ? 1.f : 10.f;
        QCOMPARE(packed.minValue, step);
        QCOMPARE(packed.maxValue, 3.f * step);
      }
      for (int i = 0; i < rows.size(); ++i)
      {
        const auto &row = rows[i];
        const int kind = pkg->segments.at(size_t(i)).kind;
        QCOMPARE(row.move, i);
        QCOMPARE(row.extruder_id, 2);
        if (kind == PreviewKindExtrude)
          continue;
        if (motion && (kind == PreviewKindWipe || kind == PreviewKindTravel))
          QCOMPARE(rgb(row), PreviewStyle::colorHex(PreviewStyle::valueToGradient(
              kind == PreviewKindWipe ? 3.f : 2.f, 1.f, 3.f)));
        else if (kind == PreviewKindTravel && (mode == PreviewVT_Filament || mode == PreviewVT_Summary))
          QCOMPARE(rgb(row), gray);
        else if (kind == PreviewKindTravel && mode == PreviewVT_Tool)
          QCOMPARE(rgb(row), toolColors[2]);
        else if (kind != PreviewKindTravel || mode != PreviewVT_FilamentId)
          QCOMPARE(rgb(row), fixed[kind]);
      }
    }
    options = {};
    options.viewMode = PreviewVT_Speed;
    const auto defaults = PreviewGeometryBuilder::packSegments(*pkg, options);
    QCOMPARE(defaults.minValue, 10.f);
    QCOMPARE(defaults.maxValue, 10.f);
  }

  void manyChangesKeepExactIds()
  {
    QByteArray code = "M83\nT2\n";
    constexpr int count = 300;
    for (int i = 0; i < count; ++i)
    {
      code += ";COLOR_CHANGE,T2,#" + QByteArray::number(0x120000 + i, 16)
          + "\nG1 X" + QByteArray::number(i + 1) + " Z" + QByteArray::number((i + 1) * 0.2, 'f', 2)
          + " E1 F600\n";
    }
    const auto pkg = fromText(code);
    QVERIFY(pkg);
    QCOMPARE(pkg->colorPrintBandCount(), 3 + count + 1);
    const auto rows = extrusions(*pkg, PreviewVT_Summary);
    QCOMPARE(rows.size(), count);
    for (int i = 0; i < count; ++i)
    {
      QCOMPARE(rows[i].layer, i);
      QCOMPARE(pkg->colorPrintBandIdFor(i, 2), i + 3);
      QCOMPARE(pkg->colorPrintBandIdFor(i, 0), 0);
      QCOMPARE(rgb(rows[i]), "#" + QString::number(0x120000 + i, 16));
    }
  }
};

QTEST_GUILESS_MAIN(PreviewColorEventTests)
#include "PreviewColorEventTests.moc"
