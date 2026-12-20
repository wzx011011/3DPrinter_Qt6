#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Utils.hpp>

#include "IsolatedTestProfile.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/util/RuntimeResources.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"

#include <QtTest>
#include <cstring>

namespace
{
QList<int> toolIds(const QVariantList &rows)
{
  QList<int> ids;
  for (const QVariant &row : rows)
    ids.append(row.toMap().value("extruderId", -1).toInt());
  return ids;
}

QString colorAt(const QVariantList &rows, int i)
{
  return rows.value(i).toMap().value("color").toString();
}

void checkPackedTool(const PreviewViewModel &preview, int id, const QString &hex)
{
  const auto &data = preview.gcodePreviewData();
  QVERIFY(data.startsWith("GCV1"));
  QCOMPARE(data.size(), 8 + qsizetype(sizeof(OWzx::PreviewPackedSegment)));
  OWzx::PreviewPackedSegment segment;
  std::memcpy(&segment, data.constData() + 8, sizeof(segment));
  QCOMPARE(segment.extruder_id, id);
  QCOMPARE(QColor::fromRgbF(segment.r, segment.g, segment.b).name(), hex);
}

void showFilamentOnly(PreviewViewModel &preview)
{
  preview.setViewModeIndex(PreviewViewModel::VT_Filament);
  preview.setShowTravelMoves(false);
  preview.setShowToolChanges(false);
  preview.setShowSeamMarks(false);
}

const QStringList palette{"#ca230b", "#19b864", "#262fad"};
}

class MixedPreviewToolTests final : public QObject
{
  Q_OBJECT
  QTemporaryDir files_;

  QString gcode(const QString &name, const QByteArray &contents)
  {
    QFile file(files_.filePath(name + ".gcode"));
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.flush())
      return {};
    return file.fileName();
  }

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(files_));
  }

  void bareFileUsesImplicitToolZero()
  {
    ProjectService project;
    Slic3r::GCodeProcessor processor;
    for (const auto &selection : {QByteArray("T0\n"), QByteArray(), QByteArray("T0\nT0\n")}) {
      processor.reset();
      const auto path = gcode("bare-tool-" + QString::number(selection.size()),
          "G90\nM83\n" + selection +
          ";LAYER_CHANGE\n;Z:0.2\n;HEIGHT:0.2\n;WIDTH:0.4\nG1 X2 Y2 Z0.2 F1200\n"
          ";TYPE:Inner wall\nG1 X20 E1 F600\n");
      QVERIFY(!path.isEmpty());
      processor.process_file(path.toStdString());
      const auto &result = processor.get_result();
      QCOMPARE(result.filaments_count, size_t(1));
      QCOMPARE(result.print_statistics.total_filament_changes, 0);
      int extrusions = 0;
      for (const auto &move : result.moves) {
        QVERIFY(move.type != Slic3r::EMoveType::Tool_change);
        if (move.type == Slic3r::EMoveType::Extrude) {
          QCOMPARE(int(move.extruder_id), 0);
          ++extrusions;
        }
      }
      QVERIFY(extrusions > 0);
    }
  }

  void onePhysicalTool_data()
  {
    QTest::addColumn<int>("id");
    QTest::newRow("T0") << 0;
    QTest::newRow("T1") << 1;
    QTest::newRow("T16") << 16;
    QTest::newRow("T31") << 31;
    QTest::newRow("T63") << 63;
  }

  void onePhysicalTool()
  {
    QFETCH(int, id);
    // Preserve the gaps in a file palette, even with no project or presets.
    const QString color = "#144ad1";
    QStringList colors(id + 1, QString{});
    colors[id] = color;
    const QString path = gcode(QString::number(id),
        "; filament_colour = " + colors.join(';').toUtf8() + "\nG90\nM82\nG1 X2 Y2 Z0.2 F1200\nT"
        + QByteArray::number(id) + "\n;TYPE:Outer wall\nG1 X100 Y2 E25 F600\n");
    PreviewViewModel preview(nullptr, nullptr);
    showFilamentOnly(preview);
    QVERIFY(preview.loadGCodeForPreview(path));
    QVERIFY(preview.configuredTools().isEmpty());
    QCOMPARE(preview.extruderCount(), 1);
    QCOMPARE(toolIds(preview.extruderVisibilities()), QList<int>{id});
    QCOMPARE(toolIds(preview.legendItems()), QList<int>{id});
    QCOMPARE(preview.extruderUsedLength(id), 0.025);
    QCOMPARE(colorAt(preview.extruderVisibilities(), 0), color);
    QCOMPARE(colorAt(preview.legendItems(), 0), color);
    QCOMPARE(colorAt(preview.layerRailBands(), 0), color);
    checkPackedTool(preview, id, color);

    preview.toggleExtruderVisibility(id);
    QVERIFY(preview.previewReady());
    QCOMPARE(toolIds(preview.legendItems()), QList<int>{id});
    QVERIFY(!preview.legendItems().first().toMap().value("visible", true).toBool());
    QVERIFY(!preview.extruderVisibilities().first().toMap().value("visible", true).toBool());
    QVERIFY(preview.gcodePreviewData().isEmpty());
    preview.toggleExtruderVisibility(id);
    checkPackedTool(preview, id, color);
  }

  void sparseToolUsageAndExternalChanges()
  {
    ProjectService project;
    PresetService presets;
    ConfigViewModel config(&presets, &project);
    config.setExtruderCount(1);
    QVERIFY(config.setFilamentColourForSlot(0, "#ff00aa"));
    SliceService slice(&project);
    PreviewViewModel preview(&project, &slice);
    preview.setConfigViewModel(&config);
    showFilamentOnly(preview);
    const auto path = gcode("sparse",
        "; filament_colour = #CA230B;#19B864;#262FAD\n"
        "; filament_density = 1.24,1.30,1.04\n; filament_diameter = 1.75,1.75,2.85\n"
        "M82\nT0\nG1 X1 Y1 Z0.2 F1200\n;TYPE:Outer wall\nG1 X100 E100 F600\n"
        ";MANUAL_TOOL_CHANGE T2\nT2\nG1 Z0.4\nG1 X1 E300\n");
    auto package = preview.prepareExternalGcode(path);
    QVERIFY(package);
    QVERIFY(preview.applyPreparedExternalGcode(package, path));
    QCOMPARE(preview.extruderCount(), 2);
    QCOMPARE(toolIds(preview.extruderVisibilities()), (QList<int>{0, 2}));
    QCOMPARE(toolIds(preview.legendItems()), (QList<int>{0, 2}));
    QCOMPARE(preview.extruderUsedLength(0), 0.1);
    QCOMPARE(preview.extruderUsedLength(1), 0.);
    QCOMPARE(preview.extruderUsedLength(2), 0.2);
    const double grams = 0.2 * 3.141592653589793 * 2.85 * 2.85 / 4 * 1.04;
    QVERIFY(qAbs(preview.extruderUsedWeight(2) - grams) < 1e-6);
    QCOMPARE(preview.filamentUsedGrams(), preview.extruderUsedWeight(0) + preview.extruderUsedWeight(2));
    const auto row = preview.extruderVisibilities().last().toMap();
    QCOMPARE(row.value("lengthText").toString(), "0.20 m");
    QCOMPARE(row.value("weightText").toString(), "1.3 g");
    QCOMPARE(row.value("color").toString(), palette[2]);
    QCOMPARE(preview.toolChangePositionCount(), 1);
    QCOMPARE(preview.toolChangeExtruderIdAt(0), 2);
    QCOMPARE(preview.tickAtLayer(1).value("extruder", -1).toInt(), 2);
    QCOMPARE(toolIds(preview.configuredTools()), QList<int>{0});
    QSignalSpy fileRows(&preview, &PreviewViewModel::extruderRowsChanged);
    QVERIFY(config.setFilamentColourForSlot(0, "#0ab33d"));
    QCOMPARE(colorAt(preview.configuredTools(), 0), "#0ab33d");
    QVERIFY(fileRows.isEmpty());
    QCOMPARE(colorAt(preview.extruderVisibilities(), 0), palette[0]);
    QCOMPARE(colorAt(preview.layerRailBands(), 0), palette[0]);
    QCOMPARE(colorAt(preview.layerRailBands(), 1), palette[2]);
    preview.toggleExtruderVisibility(2);
    checkPackedTool(preview, 0, palette[0]);
    QCOMPARE(preview.extruderUsedLength(2), 0.2);
    preview.toggleExtruderVisibility(0);
    preview.toggleExtruderVisibility(2);
    checkPackedTool(preview, 2, palette[2]);

    QSignalSpy resets(preview.toolChangeBands(), &QAbstractItemModel::modelReset);
    QSignalSpy rows(&preview, &PreviewViewModel::extruderRowsChanged);
    preview.setCurrentMove(1);
    preview.setLayerRange(0, 0);
    QVERIFY(resets.isEmpty() && rows.isEmpty());
    QVERIFY(!preview.loadGCodeForPreview(files_.filePath("missing.gcode")));
    QCOMPARE(preview.toolChangeBands()->rowCount(), 0);
    QVERIFY(preview.extruderVisibilities().isEmpty());
    QVERIFY(preview.layerRailBands().isEmpty());
    QVERIFY(preview.applyPreparedExternalGcode(package, path));
    QCOMPARE(preview.toolChangeBands()->rowCount(), 1);
    QVERIFY(preview.isExtruderVisible(0));
    QCOMPARE(resets.count(), 2);
    QCOMPARE(rows.count(), 2);
  }

  void editableChangesRoundTrip()
  {
    const auto path = gcode("editable",
        "G90\nM82\nT0\nG1 X2 Y2 Z0.2 F1200\nG1 X20 E1 F600\n"
        "G1 Z0.4\nG1 X2 E2\nG1 Z0.6\nG1 X20 E3\nG1 Z0.8\nG1 X2 E4\n");
    QVERIFY(!path.isEmpty());
    ProjectService project;
    const auto root = OWzx::runtimeResources();
    QCOMPARE(QString::fromStdString(Slic3r::resources_dir()), root.absolutePath());
    QVERIFY(QFileInfo(root, "info/nozzle_info.json").isFile());
    Slic3r::GCodeProcessor processor;
    processor.apply_config(Slic3r::FullPrintConfig::defaults());
    processor.process_file(path.toStdString());
    project.setActiveFilamentColours(palette);
    SliceService slice(&project);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    PreviewViewModel preview(&project, &slice);
    QVERIFY(preview.loadFromProcessorResult(processor.get_result(), {}));
    QCOMPARE(preview.layerCount(), 4);
    preview.addFilamentChangeAtLayer(1, 1);
    QVERIFY(failed.isEmpty());
    QCOMPARE(colorAt(preview.layerRailBands(), 1), palette[1]);
    preview.editFilamentChangeAtLayer(1, 2);
    QCOMPARE(colorAt(preview.layerRailBands(), 1), palette[2]);
    preview.addColorChangeAtLayer(2, 2, "#FE02AA");
    preview.addFilamentChangeAtLayer(3, 0);
    const auto &byPlate = project.rawModel()->plates_custom_gcodes;
    const auto it = byPlate.find(project.currentPlateIndex());
    QVERIFY(it != byPlate.end());
    const auto &stored = it->second.gcodes;
    QCOMPARE(stored.size(), size_t(3));
    QCOMPARE(stored[0].type, Slic3r::CustomGCode::ToolChange);
    QCOMPARE(stored[0].extruder, 3);
    QCOMPARE(stored[1].type, Slic3r::CustomGCode::ColorChange);
    QCOMPARE(stored[1].extruder, 3);
    QCOMPARE(stored[2].extruder, 1);
    QVERIFY(preview.loadFromProcessorResult(processor.get_result(), {}));
    QCOMPARE(preview.tickAtLayer(1).value("extruder", -1).toInt(), 2);
    QCOMPARE(preview.tickAtLayer(2).value("extruder", -1).toInt(), 2);
    QCOMPARE(preview.tickAtLayer(3).value("extruder", -1).toInt(), 0);
    QCOMPARE(colorAt(preview.layerRailBands(), 1), palette[2]);
    QCOMPARE(colorAt(preview.layerRailBands(), 2), "#FE02AA");
    QCOMPARE(colorAt(preview.layerRailBands(), 3), palette[0]);
    preview.editFilamentChangeAtLayer(3, 2);
    QCOMPARE(colorAt(preview.layerRailBands(), 3), "#FE02AA");

    // An external file must never hydrate editor ticks left on this plate.
    QVERIFY(preview.loadGCodeForPreview(path));
    QCOMPARE(preview.tickMarkCount(), 0);
    QCOMPARE(preview.layerRailBands().size(), 1);
    preview.addFilamentChangeAtLayer(1, 2);
    QCOMPARE(preview.tickMarkCount(), 0);
    QCOMPARE(stored.size(), size_t(3));
  }

  void physicalMenuTracksConfigLifetime()
  {
    PresetService presets;
    ProjectService project;
    project.setActiveFilamentColours({"#510507"});
    ConfigViewModel first(&presets, &project);
    first.setExtruderCount(3);
    PreviewViewModel preview(&project, nullptr);
    preview.setConfigViewModel(&first);
    QCOMPARE(toolIds(preview.configuredTools()), (QList<int>{0, 1, 2}));
    QSignalSpy updates(&preview, &PreviewViewModel::configuredToolsChanged);
    {
      ConfigViewModel second(&presets, &project);
      second.setExtruderCount(3);
      preview.setConfigViewModel(&second);
      updates.clear();
      QVERIFY(first.setFilamentColourForSlot(2, "#010203"));
      QVERIFY(updates.isEmpty());
      QVERIFY(second.setFilamentColourForSlot(2, palette[2]));
      QCOMPARE(updates.count(), 1);
      QCOMPARE(colorAt(preview.configuredTools(), 2), palette[2]);
      auto state = second.filamentSlots();
      state.mixedFlags = {"0", "1", "0"};
      second.restoreFilamentSlots(state);
      QCOMPARE(toolIds(preview.configuredTools()), (QList<int>{0, 2}));
      QCOMPARE(colorAt(preview.configuredTools(), 1), palette[2]);
      QCOMPARE(preview.configuredExtruderCount(), 2);
    }
    QCOMPARE(toolIds(preview.configuredTools()), QList<int>{0});
    QCOMPARE(colorAt(preview.configuredTools(), 0), "#510507");
  }

  void mixedSliceAndPlateCache_data()
  {
    QTest::addColumn<QString>("towerType");
    QTest::newRow("no-tower") << QString();
    QTest::newRow("type1") << QStringLiteral("type1");
    QTest::newRow("type2") << QStringLiteral("type2");
  }

  void mixedSliceAndPlateCache()
  {
    QFETCH(QString, towerType);
    const bool tower = !towerType.isEmpty();
    // Same cube, slot setup and layer settings as mixedSublayerPlateIsolation.
    PresetService presets;
    ProjectService project;
    ConfigViewModel config(&presets, &project);
    SliceService slice(&project);
    PreviewViewModel preview(&project, &slice);
    preview.setConfigViewModel(&config);
    showFilamentOnly(preview);
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    QVERIFY(project.loadFile(QStringLiteral(QT_TESTCASE_SOURCEDIR "/third_party/OrcaSlicer/tests/data/20mm_cube.obj")));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    QVERIFY(loaded.first().first().toBool());
    const auto pos = project.objectPosition(0);
    QVERIFY(project.setObjectScale(0, 1, 1, 0.1f));
    QVERIFY(project.setObjectPosition(0, pos.x(), pos.y() * 0.1f, pos.z()));
    QVERIFY(project.clonePlate(0));
    config.setExtruderCount(3);
    for (int id = 0; id < 3; ++id)
      QVERIFY(config.setFilamentColourForSlot(id, palette[id]));
    const QVariantMap draft{{"components", QVariantList{1, 3}}, {"ratiosPercent", QVariantList{60, 40}}};
    QVERIFY(config.commitMixedFilamentSlot(-1, draft).value("ok").toBool());
    QCOMPARE(toolIds(preview.configuredTools()), (QList<int>{0, 1, 2}));
    QVERIFY(project.setVolumeExtruderId(0, 0, 2));
    QVERIFY(project.setVolumeExtruderId(1, 0, 4));
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    slice.setMergedPresetConfig({{"printable_height", 250.}, {"nozzle_diameter", QVariantList{0.4}},
        {"single_extruder_multi_material", true}, {"enable_mixed_color_sublayer", true},
        {"enable_prime_tower", tower}, {"wipe_tower_type", tower ? towerType : QStringLiteral("type1")},
        {"wipe_tower_x", QVariantList{25., 25.}}, {"wipe_tower_y", QVariantList{25., 25.}},
        {"enable_arc_fitting", false}, {"skirt_loops", 0},
        {"use_relative_e_distances", true}, {"layer_height", 0.1}, {"initial_layer_print_height", 0.2},
        {"min_layer_height", QVariantList{0.04}}});
    auto values=config.slotFilamentPresetValues();
    for (auto &row : values) {
      row["filament_density"] = 1.24;
      row["filament_cost"] = 20.;
      row["filament_diameter"] = 1.75;
    }
    slice.setFilamentSlots(config.slotFilamentPresetNames(), values,
                           config.slotFilamentColours());
    slice.setMixedFilamentConfig(config.mixedFilamentConfigOverlay());
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    const auto slicePlate = [&](int plate) {
      QVERIFY(project.setCurrentPlateIndex(plate));
      slice.startSlice("mixed preview");
      QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 90000);
      QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
      QVERIFY(preview.previewReady());
      QCOMPARE(slice.resultPlateIndex(), plate);
    };
    slicePlate(0);
    QVERIFY(preview.mixedRecipeRows().isEmpty());
    QCOMPARE(toolIds(preview.extruderVisibilities()), QList<int>{1});
    QCOMPARE(colorAt(preview.layerRailBands(), 0), palette[1]);
    QVERIFY(preview.canChangeColor());
    const double firstLength = preview.extruderUsedLength(1);
    QVERIFY(firstLength > 0);
    slicePlate(1);
    QCOMPARE(preview.mixedRecipeRows().size(),1);
    const auto mix=preview.mixedRecipeRows().first().toMap();
    QCOMPARE(mix["slot"].toInt(),4);
    QCOMPARE(mix["tools"].toString(),"T0 + T2");
    QCOMPARE(mix["color"].toString(),config.filamentColourForSlot(3).toUpper());
    QMap<int,double> towerLength;
    for (int plate=0;plate<2;++plate) {
      QFile f(slice.plateOutputPath(plate));
      QVERIFY(f.open(QIODevice::ReadOnly));
      const auto keep=qEnvironmentVariable("OWZX_MIX_OUTPUT_DIR");
      if (!keep.isEmpty())
        QVERIFY(QFile::copy(f.fileName(),QDir(keep).filePath(QString("usage-%1-%2.gcode").arg(towerType).arg(plate))));
      const auto bytes=f.readAll();
      if (plate && tower) {
        QVERIFY(bytes.contains(";TYPE:Prime tower"));
        QVERIFY(!bytes.contains("; FEATURE: Prime tower"));
        // Compute an independent reference from XY positions, without using
        // role tags. The entire cube is at x >= 100, the tower is at x < 90.
        Slic3r::GCodeConfig cfg;
        cfg.use_relative_e_distances.value = true;
        Slic3r::GCodeReader reader;
        reader.apply_config(cfg);
        int tool = 0;
        reader.parse_buffer(bytes.constData(), size_t(bytes.size()),
            [&](Slic3r::GCodeReader &state, const Slic3r::GCodeReader::GCodeLine &line) {
          const auto cmd = line.cmd();
          if (!cmd.empty() && cmd.front() == 'T')
            tool = QByteArrayView(cmd.data()+1, qsizetype(cmd.size()-1)).toInt();
          if (line.extruding(state) && line.dist_XY(state) > 0 && line.new_X(state) < 90)
            towerLength[tool] += line.dist_E(state);
        });
        QCOMPARE(towerLength.keys(), (QList<int>{0, 2}));
        // A pre-fix file can mix TYPE model tags with FEATURE tower tags.
        QTemporaryDir temp;
        QFile legacy(temp.filePath("legacy.gcode"));
        QVERIFY(legacy.open(QIODevice::WriteOnly));
        const auto old = QByteArray(bytes).replace(";TYPE:Prime tower", "; FEATURE: Prime tower");
        QCOMPARE(legacy.write(old), old.size());
        legacy.close();
        Slic3r::GCodeProcessor processor;
        processor.apply_config(Slic3r::FullPrintConfig::defaults());
        processor.process_file(legacy.fileName().toStdString());
        const auto &volumes = processor.get_result().print_statistics.wipe_tower_volumes_per_extruder;
        for (int id : towerLength.keys()) {
          QVERIFY(volumes.count(id));
          QVERIFY(std::abs(volumes.at(id) / (M_PI * 1.75 * 1.75 / 4) - towerLength[id]) < .01);
        }
      }
      auto values=[&](const QByteArray &tag){
        int off=bytes.indexOf(tag);
        return off<0 ? QList<QByteArray>{} : bytes.mid(off+tag.size()).split('\n').first().split(',');
      };
      auto grams=values("; filament used [g] = ");
      auto lengths=values("; filament used [mm] = ");
      QVERIFY(!grams.isEmpty());
      for (int id: (plate ? QList<int>{0,2} : QList<int>{1})) {
        QVERIFY(grams.value(id).toDouble()>0.);
        QCOMPARE(slice.plateExtruderWeightLabel(plate,id),QString::fromLatin1(grams.at(id).trimmed())+" g");
        QCOMPARE(slice.plateExtruderLengthLabel(plate,id),QString::number(lengths.value(id).toDouble()/1000.,'f',2)+" m");
      }
      qInfo() << "usage-check" << plate << slice.plateEstimatedTime(plate) << lengths << grams;
    }
    int changes=0;
    double towerGrams=0;
    for (const auto &item : preview.extruderVisibilities()) {
      const auto row=item.toMap();
      towerGrams+=row["towerG"].toDouble();
      const int id = row["extruderId"].toInt();
      const double expected = towerLength.value(id) * M_PI * 1.75 * 1.75 / 4 * .00124;
      QVERIFY(std::abs(row["towerG"].toDouble() - expected) < .0001);
      changes+=row["changes"].toInt();
      QVERIFY(row["motionSeconds"].toDouble()>0.);
      QVERIFY(row["modelG"].toDouble()>0.);
      QCOMPARE(row["materialCost"].toDouble(), preview.extruderUsedWeight(row["extruderId"].toInt())*.02);
    }
    qInfo() << "prime-tower-grams" << towerGrams;
    QCOMPARE(towerGrams>0.,tower);
    QCOMPARE(changes,preview.toolChangePositionCount());
    QCOMPARE(toolIds(preview.extruderVisibilities()), (QList<int>{0, 2}));
    QCOMPARE(toolIds(preview.legendItems()), (QList<int>{0, 2}));
    QVERIFY(!preview.canChangeColor());
    QVERIFY(preview.extruderUsedLength(0) > 0);
    const double thirdLength = preview.extruderUsedLength(2);
    QVERIFY(thirdLength > 0);
    QVERIFY(preview.toolChangePositionCount() > 0);
    for (int i = 0; i < preview.toolChangePositionCount(); ++i) {
      const int id = preview.toolChangeExtruderIdAt(i);
      QVERIFY(id == 0 || id == 2);
    }
    preview.toggleExtruderVisibility(2);
    QVERIFY(!preview.isExtruderVisible(2));
    QVERIFY(project.setCurrentPlateIndex(0));
    QVERIFY(slice.activatePlateResult(0));
    QVERIFY(preview.mixedRecipeRows().isEmpty());
    QCOMPARE(toolIds(preview.extruderVisibilities()), QList<int>{1});
    QCOMPARE(preview.extruderUsedLength(1), firstLength);
    QCOMPARE(colorAt(preview.layerRailBands(), 0), palette[1]);
    QVERIFY(project.setCurrentPlateIndex(1));
    QVERIFY(slice.activatePlateResult(1));
    QCOMPARE(preview.mixedRecipeRows().size(),1);
    QCOMPARE(preview.extruderUsedLength(2), thirdLength);
    QCOMPARE(colorAt(preview.extruderVisibilities(), 1), palette[2]);
    QVERIFY(preview.isExtruderVisible(2));
    QCOMPARE(preview.gcodeTextParseCount(), 0);
    slice.clearPlateResults();
    QVERIFY(preview.mixedRecipeRows().isEmpty());
    QVERIFY(preview.extruderVisibilities().isEmpty());
    QCOMPARE(preview.toolChangeBands()->rowCount(), 0);
    QVERIFY(preview.layerRailBands().isEmpty());
    QVERIFY(project.setVolumeExtruderId(1, 0, 1));
    slicePlate(1);
    QVERIFY(preview.mixedRecipeRows().isEmpty());
    QCOMPARE(toolIds(preview.extruderVisibilities()), QList<int>{0});
    QCOMPARE(colorAt(preview.layerRailBands(), 0), palette[0]);
  }
};

QTEST_MAIN(MixedPreviewToolTests)
#include "MixedPreviewToolTests.moc"
