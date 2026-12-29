#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/Exception.hpp>
#include <libslic3r/MultiMaterialSegmentation.hpp>
#include <libslic3r/Geometry/VoronoiUtils.hpp>
#include <libslic3r/Geometry/VoronoiUtilsCgal.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include "core/services/MixedSurfaceStudy.h"
#include <libslic3r/GCodeReader.hpp>
#include <libslic3r/miniz_extension.hpp>

#include "IsolatedTestProfile.h"
#include "core/services/MixedFilamentService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceService.h"

#include <QScopeGuard>
#include <QXmlStreamReader>
#include <QtTest>

#include <clocale>
#include <utility>

namespace
{
const QStringList colors{"#EF3322", "#20D840", "#2840EF", "#8B3989", "#68756A"};

struct Plate
{
  QSet<int> tools;               // Zero-based G-code tools.
  QMap<int, QString> recipes;    // One-based XML slot -> component IDs.
};

const Plate firstMix{{0, 2}, {{4, "3,1"}}};
const Plate secondMix{{0, 1, 2}, {{5, "1,2,3"}}};
const Plate plain{{0}, {}};

struct Scene
{
  ProjectService project;
  SliceService slice{&project};

  bool load(bool withRecipes)
  {
    const QString cube = QStringLiteral(QT_TESTCASE_SOURCEDIR "/third_party/OrcaSlicer/tests/data/20mm_cube.obj");
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    if (!project.loadFile(cube) || (loaded.isEmpty() && !loaded.wait(10000)) || !loaded.first().first().toBool())
      return false;
    // Keep the base of the shortened cube on the bed, as in E2EWorkflowTests.
    const auto pos = project.objectPosition(0);
    if (!project.setObjectScale(0, 1, 1, 0.1f)
        || !project.setObjectPosition(0, pos.x(), pos.y() * 0.1f, pos.z())
        || !project.setVolumeExtruderId(0, 0, withRecipes ? 4 : 1))
      return false;
    if (withRecipes && (!project.clonePlate(0) || !project.setVolumeExtruderId(1, 0, 5)))
      return false;

    configure(withRecipes);
    return true;
  }

  void configure(bool withRecipes, bool fuzzyPaint = false)
  {
    const int count = withRecipes ? 5 : 3;
    QStringList names;
    QList<QHash<QString, QVariant>> presets;
    QVariantList matrix;
    for (int i = 0; i < count; ++i) {
      names.append(QStringLiteral("PETG %1").arg(i + 1));
      presets.append(QHash<QString, QVariant>{{"filament_type", "PETG"}, {"filament_diameter", 1.75},
                                              {"filament_density",1.24},{"filament_cost",20.},{"nozzle_temperature", 240}});
      for (int j = 0; j < count; ++j)
        matrix.append(i == j ? 0. : 280.);
    }
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    QHash<QString, QVariant> config{{"printable_height", 250.}, {"nozzle_diameter", QVariantList{0.4}},
        {"single_extruder_multi_material", true}, {"enable_mixed_color_sublayer", true},
        {"layer_height", 0.2}, {"initial_layer_print_height", 0.2}, {"enable_prime_tower", false},
        {"enable_arc_fitting", false}, {"skirt_loops", 0}, {"use_relative_e_distances", true},
        {"flush_volumes_matrix", matrix}};
    if (fuzzyPaint) config.insert("fuzzy_skin", QStringLiteral("none"));
    slice.setMergedPresetConfig(config);
    slice.setFilamentSlots(names, presets, colors.mid(0, count));
    if (withRecipes) {
      slice.setMixedFilamentConfig({
          {"filament_is_mixed", QStringList{"0", "0", "0", "1", "1"}},
          {"filament_mixed_components", QStringList{"", "", "", "3,1", "1,2,3"}},
          {"filament_mixed_sublayer_ratios", QStringList{"", "", "", "50,50", "40,30,30"}}});
    }
  }

  bool sliceAll(int expectedCompletions)
  {
    QSignalSpy done(&slice, &SliceService::sliceAllCompleted);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    QSignalSpy plateFailed(&slice, &SliceService::plateSliceFailed);
    slice.startSliceAllPlates({0, 1});
    if (!QTest::qWaitFor([&] { return !done.isEmpty() || !failed.isEmpty(); }, 180000))
      return false;
    if (!plateFailed.isEmpty())
      qWarning() << plateFailed;
    return failed.isEmpty() && plateFailed.isEmpty() && done.size() == 1
        && done.first().at(0).toInt() == expectedCompletions && done.first().at(1).toInt() == 0;
  }

  bool exportAll(const QString &path)
  {
    QSignalSpy packed(&project, &ProjectService::gcode3mfExportFinished);
    const QMap<int, QString> files{{0, slice.plateOutputPath(0)}, {1, slice.plateOutputPath(1)}};
    return project.exportGcode3mfAsync(-2, path, files, slice.plateSliceInfos())
        && (!packed.isEmpty() || packed.wait(60000)) && packed.first().first().toBool();
  }
};

void checkGcode(const QByteArray &bytes, const QSet<int> &expectedTools)
{
  Slic3r::GCodeConfig config;
  config.use_relative_e_distances.value = true;
  Slic3r::GCodeReader reader;
  reader.apply_config(config);
  int tool = 0;
  QSet<int> deposited;
  QSet<int> selected;
  reader.parse_buffer(bytes.constData(), size_t(bytes.size()),
                      [&](Slic3r::GCodeReader &state, const Slic3r::GCodeReader::GCodeLine &line) {
    const auto cmd = line.cmd();
    if (!cmd.empty() && cmd.front() == 'T') {
      bool ok = false;
      tool = QByteArrayView(cmd.data() + 1, qsizetype(cmd.size() - 1)).toInt(&ok);
      QVERIFY(ok);
      selected.insert(tool);
    }
    if (line.extruding(state) && line.dist_XY(state) > 0.)
      deposited.insert(tool);
  });
  // Even a transient virtual tool selection with no deposition is invalid.
  for (int id : selected)
    QVERIFY2(expectedTools.contains(id), qPrintable(QStringLiteral("Unexpected T%1").arg(id)));
  QCOMPARE(deposited, expectedTools);
}

void checkArchive(const QString &path, const QMap<int, Plate> &expected)
{
  mz_zip_archive zip{};
  QVERIFY(Slic3r::open_zip_reader(&zip, QDir::toNativeSeparators(path).toStdString()));
  const auto close = qScopeGuard([&] { Slic3r::close_zip_reader(&zip); });
  QByteArray metadata;
  QMap<QString, QByteArray> gcodes;
  for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
    mz_zip_archive_file_stat entry{};
    QVERIFY(mz_zip_reader_file_stat(&zip, i, &entry));
    const QString name = QString::fromUtf8(entry.m_filename);
    const bool xml = name == QStringLiteral("Metadata/slice_info.config");
    if (!xml && !name.endsWith(".gcode"))
      continue;
    QVERIFY(entry.m_uncomp_size > 0);
    QByteArray bytes(qsizetype(entry.m_uncomp_size), Qt::Uninitialized);
    QVERIFY(mz_zip_reader_extract_to_mem(&zip, i, bytes.data(), size_t(bytes.size()), 0));
    if (xml) {
      QVERIFY(metadata.isEmpty());
      metadata = std::move(bytes);
    } else {
      QVERIFY(!gcodes.contains(name));
      gcodes.insert(name, std::move(bytes));
    }
  }
  QCOMPARE(gcodes.size(), expected.size());
  QXmlStreamReader xml(metadata);
  QVERIFY(xml.readNextStartElement() && xml.name() == u"config");
  QSet<int> seen;
  while (xml.readNextStartElement()) {
    if (xml.name() != u"plate") {
      xml.skipCurrentElement();
      continue;
    }
    int index = 0;
    QSet<int> tools;
    QMap<int, QString> recipes;
    while (xml.readNextStartElement()) {
      const auto attrs = xml.attributes();
      if (xml.name() == u"metadata" && attrs.value(u"key") == u"index") {
        QCOMPARE(index, 0);
        index = attrs.value(u"value").toInt();
        QVERIFY(expected.contains(index));
      } else if (xml.name() == u"filament" || xml.name() == u"mixed_filament") {
        const int id = attrs.value(u"id").toInt();
        QVERIFY(id >= 1 && id <= colors.size());
        QCOMPARE(attrs.value(u"type").toString(), QStringLiteral("PETG"));
        QCOMPARE(attrs.value(u"color").toString(), colors.at(id - 1));
        if (xml.name() == u"mixed_filament") {
          QVERIFY(!recipes.contains(id));
          recipes.insert(id, attrs.value(u"components").toString());
          QVERIFY(!attrs.hasAttribute(u"used_m") && !attrs.hasAttribute(u"used_g"));
        } else {
          QVERIFY(!tools.contains(id - 1));
          tools.insert(id - 1);
          QVERIFY(!attrs.hasAttribute(u"components"));
        }
      }
      xml.skipCurrentElement();
    }
    QVERIFY(index > 0 && !seen.contains(index));
    seen.insert(index);
    const auto &plate = expected.constFind(index).value();
    QCOMPARE(tools, plate.tools);
    QCOMPARE(recipes, plate.recipes);
    const auto code = gcodes.constFind(QStringLiteral("Metadata/plate_%1.gcode").arg(index));
    QVERIFY(code != gcodes.cend());
    checkGcode(*code, plate.tools);
  }
  while (!xml.atEnd())
    xml.readNext();
  QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
  QCOMPARE(seen.size(), expected.size());
}
} // namespace

class MixedFilamentArchiveTests : public QObject
{
  Q_OBJECT
  QTemporaryDir files;

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(files));
  }

  void disconnectedContourOrder()
  {
    using namespace Slic3r;
    // Equal bottom Y, reverse input order. The pinned Clipper2 sweep visits
    // minima by X, which is observable in later toolpath ordering.
    const auto square = [](int x) {
      return Polygon{{x, 0}, {x + 1000, 0}, {x + 1000, 1000}, {x, 1000}};
    };
    const Polygons islands{square(4000), square(2000), square(0)};
    const ExPolygons regions{ExPolygon(islands[0]), ExPolygon(islands[1]), ExPolygon(islands[2])};
    const auto checkOrder = [](const ExPolygons &result, int expansion) {
      QCOMPARE(result.size(), size_t(3));
      for (int i = 0; i < 3; ++i) {
        const int left = i * 2000 - expansion, right = i * 2000 + 1000 + expansion;
        const int top = 1000 + expansion;
        const Points expected{{right, top}, {left, top}, {left, -expansion}, {right, -expansion}};
        QVERIFY(result[i].contour.points == expected);
        QVERIFY(result[i].holes.empty());
      }
    };
    checkOrder(union_ex(islands), 0);
    checkOrder(offset_ex(islands, 10.f), 10);
    checkOrder(offset_ex(regions, 10.f), 10);
  }

  void disconnectedScanlineRounding()
  {
    using namespace Slic3r;
    // At Y=4999 the sloped edge rounds to X=10000. Clipper2 resolves
    // the crossing in the next scanbeam and clamps it to that beam.
    const Polygon slope{{9000, 0}, {15000, 0}, {15000, 10000}, {11000, 10000}};
    const Polygon remote{{20000, 1000}, {21000, 1000}, {21000, 4999}, {20000, 4999}};
    const Polygons clip{Polygon{{0, 0}, {10000, 0}, {10000, 12000}, {0, 12000}}};
    const ExPolygons alone{ExPolygon{{10000, 5000}, {9000, 0}, {10000, 0}}};
    const ExPolygons together{ExPolygon{{10000, 4999}, {9000, 0}, {10000, 0}}};
    QVERIFY(intersection_ex(Polygons{slope}, clip) == alone);
    QVERIFY(intersection_ex(Polygons{slope, remote}, clip) == together);
  }

  void paintedStraightEdge_data()
  {
    QTest::addColumn<int>("top");
    QTest::addColumn<int>("rotation");
    QTest::addColumn<bool>("reverse");
    for (int top : {2916297, 3610334})
      for (int rotation : {0, 1, 2})
        for (bool reverse : {false, true})
          QTest::addRow("y%d-r%d-%s", top, rotation, reverse ? "cw" : "ccw") << top << rotation << reverse;
  }

  void paintedStraightEdge()
  {
    using namespace Slic3r;
    QFETCH(int, top);
    QFETCH(int, rotation);
    QFETCH(bool, reverse);
    // Reproduce both 35-edge contours captured in segmentation_by_painting.
    // Rotate the split edge on the integer lattice, without jittering its joins.
    const auto mapPoint = [rotation](int x, int y) -> Point {
      if (rotation == 1) return {-y, x};
      if (rotation == 2) return {(3.*x-4.*y)/5., (4.*x+3.*y)/5.};
      return {x,y};
    };
    Points pts;
    for (int i = 0; i <= 32; ++i) pts.push_back(mapPoint((16-i)*1000000, top));
    pts.push_back(mapPoint(-16000000, -9000000));
    pts.push_back(mapPoint(16000000, -9000000));
    ColoredLines edges;
    for (int i = 0; i < 35; ++i)
      edges.push_back({Line(pts[i], pts[(i+1)%35]), i < 32 ? (i%2 ? 3 : 1) : 0, 0, i});
    if (reverse) {
      std::reverse(edges.begin(), edges.end());
      for (auto &edge : edges) edge.line.reverse();
    }
    if (rotation) std::rotate(edges.begin(), edges.begin()+13, edges.end());
    for (int i = 0; i < 35; ++i) edges[i].local_line_idx = i;

    // The raw diagram must be consumable in the original frame. A successful
    // rotation (or a loose is_valid() on an UNKNOWN state) does not suffice.
    auto normalized = edges;
    if (reverse) {
      std::reverse(normalized.begin(), normalized.end());
      for (auto &e : normalized) e.line.reverse();
    }
    using VD = Geometry::VoronoiDiagram;
    VD vd;
    vd.construct_voronoi(normalized.cbegin(), normalized.cend());
    QCOMPARE(vd.get_state(), VD::State::REPAIR_NOT_NEEDED);
    QCOMPARE(vd.get_issue_type(), VD::IssueType::NO_ISSUE_DETECTED);
    QVERIFY(Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(vd, normalized.cbegin(), normalized.cend()));
    for (const auto &v : vd.vertices()) {
      QVERIFY(Geometry::VoronoiUtils::is_in_range<coord_t>(v));
      QVERIFY(v.incident_edge() && v.incident_edge()->vertex0() == &v);
    }
    QSet<int> sites;
    int incomplete = 0;
    for (const auto &cell : vd.cells()) {
      QVERIFY(cell.source_index() < normalized.size());
      if (!cell.contains_segment()) continue;
      QVERIFY(!cell.is_degenerate());
      sites.insert(int(cell.source_index()));
      if (!Geometry::VoronoiUtils::compute_segment_cell_range(cell, normalized.cbegin(), normalized.cend()).is_valid())
        ++incomplete;
    }
    QCOMPARE(sites.size(), 35);
    if (!rotation) QCOMPARE(incomplete, 32);
    for (const auto &e : vd.edges()) {
      QVERIFY(e.cell() && e.cell()->source_index() < normalized.size());
      QVERIFY(e.twin() && e.twin()->twin() == &e);
      QVERIFY(e.next() && e.next()->prev() == &e && e.next()->vertex0() == e.vertex1());
      QVERIFY(e.prev() && e.prev()->next() == &e);
    }

    auto result = segment_painted_island({edges}, 4);
    QCOMPARE(result.size(), size_t(4));
    QVERIFY(result[2].empty());
    const ExPolygons expected{ExPolygon(pts)};
    ExPolygons all;
    for (size_t c = 0; c < result.size(); ++c) {
      for (const auto &face : result[c]) {
        QVERIFY(face.is_valid());
        QVERIFY(face.area() > 0.);
        QVERIFY(intersection_ex(all, face).empty());
        all.push_back(face);
      }
    }
    const auto merged = union_ex(all);
    QVERIFY(diff_ex(expected, merged).empty());
    QVERIFY(diff_ex(merged, expected).empty());
    QVERIFY(std::abs(area(all) - area(expected)) < 1.);
    // Inside this convex rectangle a side owns precisely the points
    // closer to its supporting line than to any other side.
    for (int i = 0; i < 32; ++i) {
      const int x = 15500000 - i*1000000;
      const int depth = std::min(16000000 - std::abs(x), (top + 9000000)/2);
      for (int d : {100000, depth - 50000})
        QVERIFY(expolygons_contain(result[i%2 ? 3 : 1], mapPoint(x,top-d), false));
      QVERIFY(expolygons_contain(result[0], mapPoint(x,top-depth-50000), false));
    }
    QVERIFY_THROWS_EXCEPTION(SlicingError, segment_painted_island({edges}, 3));
    auto open = edges;
    open.pop_back();
    QVERIFY_THROWS_EXCEPTION(SlicingError, segment_painted_island({open}, 4));
    edges[0].line.b = edges[0].line.a;
    QVERIFY_THROWS_EXCEPTION(SlicingError, segment_painted_island({edges}, 4));
  }

  void rejectInvalidPaintGraph()
  {
    using namespace Slic3r;
    const ColoredLines line{{Line(Point(0,0), Point(1000000,0)), 1, 0, 0}};
    Geometry::VoronoiDiagram vd;
    vd.construct_voronoi(line.cbegin(), line.cend());
    QVERIFY(!vd.is_valid());
    QCOMPARE(vd.get_issue_type(), Geometry::VoronoiDiagram::IssueType::MISSING_VORONOI_VERTEX);
  }

  void paintedIslandHoleThreshold()
  {
    using namespace Slic3r;
    // Outer ring + 63 holes merges same-colour faces. Adding the next
    // hole crosses the upstream threshold. Keep the outer row of holes
    // unchanged so new interior holes can only remove colour 1.
    const auto ring = [](const Points &points, int color) {
      ColoredLines result;
      for (size_t i = 0; i < points.size(); ++i)
        result.push_back({Line(points[i], points[(i+1)%points.size()]), color});
      return result;
    };
    const Points outside{{-18000000,-18000000},{18000000,-18000000},
                         {18000000,18000000},{-18000000,18000000}};
    std::vector<Points> holes;
    for (bool perimeter : {true, false})
      for (int y = -4; y <= 4; ++y)
        for (int x = -4; x <= 4; ++x) {
          if ((std::max(std::abs(x), std::abs(y)) == 4) != perimeter) continue;
          const int a = x*4000000, b = y*4000000, r = 600000;
          holes.push_back({{a-r,b-r},{a-r,b+r},{a+r,b+r},{a+r,b-r}});
        }
    QCOMPARE(holes.size(), size_t(81));
    std::vector<ExPolygons> baseline;
    for (size_t count : {63u, 64u, 81u}) {
      std::vector<ColoredLines> input{ring(outside, 0)};
      ExPolygon expected(outside);
      ExPolygons added;
      for (size_t h = 0; h < count; ++h) {
        input.push_back(ring(holes[h], 1));
        expected.holes.emplace_back(holes[h]);
        if (h >= 63) {
          auto points = holes[h];
          std::reverse(points.begin(), points.end());
          added.emplace_back(points);
        }
      }
      auto result = segment_painted_island(std::move(input), 2);
      QCOMPARE(result.size(), size_t(2));
      QVERIFY(!result[0].empty() && !result[1].empty());
      ExPolygons faces;
      for (auto &region : result) {
        for (const auto &face : region) {
          QVERIFY(face.is_valid() && face.area() > 0.);
          faces.push_back(face);
        }
        region = union_ex(region);
      }
      QVERIFY(intersection_ex(result[0], result[1]).empty());
      const auto merged = union_ex(faces);
      QVERIFY(diff_ex(expected, merged).empty());
      QVERIFY(diff_ex(merged, expected).empty());
      QVERIFY(std::abs(area(faces) - expected.area()) < 1.);
      QVERIFY(expolygons_contain(result[0], Point(0,17900000), false));
      for (size_t h = 0; h < count; ++h) {
        const Point &corner = holes[h][0];
        QVERIFY(expolygons_contain(result[1], Point(corner.x()-100000,corner.y()+600000), false));
      }
      if (baseline.empty()) {
        baseline = result;
      } else {
        for (size_t color = 0; color < 2; ++color) {
          const auto target = color == 0 ? baseline[0] : diff_ex(baseline[1], added);
          QVERIFY(diff_ex(target, result[color]).empty());
          QVERIFY(diff_ex(result[color], target).empty());
        }
      }
    }
  }

  void paintedConcaveIsland()
  {
    using namespace Slic3r;
    // Two facet states as used by fuzzy skin. Exercise an ordinary
    // non-collinear re-entrant corner and a hole on the same island.
    const Points outer{{0,0},{14000000,0},{14000000,6000000},
                       {9000000,6000000},{9000000,12000000},{0,12000000}};
    const Points hole{{2000000,3000000},{2000000,5000000},
                      {4000000,5000000},{4000000,3000000}};
    std::vector<ColoredLines> contours(2);
    for (size_t i = 0; i < outer.size(); ++i)
      contours[0].push_back({Line(outer[i], outer[(i+1)%outer.size()]), int(i == 1 || i == 2)});
    for (size_t i = 0; i < hole.size(); ++i)
      contours[1].push_back({Line(hole[i], hole[(i+1)%hole.size()]), 1});
    auto result = segment_painted_island(contours, 2);
    const ExPolygon expected(outer, hole);
    QVERIFY(intersection_ex(result.at(0), result.at(1)).empty());
    ExPolygons all = result[0];
    all.insert(all.end(), result[1].begin(), result[1].end());
    const auto merged = union_ex(all);
    QVERIFY(diff_ex(expected, merged).empty());
    QVERIFY(diff_ex(merged, expected).empty());
    QVERIFY(std::abs(area(all) - expected.area()) < 1.);
    QVERIFY(expolygons_contain(result[1], Point(13900000,3000000), false));
    QVERIFY(expolygons_contain(result[1], Point(4100000,4000000), false));
    QVERIFY(expolygons_contain(result[0], Point(100000,6000000), false));
    QVERIFY(!expolygons_contain(all, Point(3000000,4000000)));
    QVERIFY(!expolygons_contain(all, Point(12000000,9000000)));
  }

  void rejectCrossingPaintGraph()
  {
    using namespace Slic3r;
    using VD = Geometry::VoronoiDiagram;
    const Points rect{{-16000000,-6000000},{16000000,-6000000},
                      {16000000,6000000},{-16000000,6000000}};
    ColoredLines lines;
    for (size_t i=0; i<rect.size(); ++i)
      lines.push_back({Line(rect[i], rect[(i+1)%rect.size()]), int(i%2)});
    VD vd;
    vd.construct_voronoi(lines.cbegin(), lines.cend());
    QCOMPARE(vd.get_state(), VD::State::REPAIR_NOT_NEEDED);
    QVERIFY(Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_intersection(vd));

    // Inject a geometric crossing in a real Boost diagram, without changing
    // any half-edge, endpoint identity, source index or segment half-plane.
    // The two middle vertices exchange positions. The two upper bisectors
    // now cross, as do the lower ones. The production API is read-only.
    int moved=0;
    for (const auto &v : vd.vertices()) {
      if (std::abs(v.y())>.5 || std::abs(std::abs(v.x())-10000000.)>.5) continue;
      auto &vertex = const_cast<VD::vertex_type &>(v);
      VD::vertex_type reflected(-v.x(),v.y());
      reflected.incident_edge(vertex.incident_edge());
      vertex = reflected;
      ++moved;
    }
    QCOMPARE(moved, 2);
    QVERIFY(!Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_intersection(vd));
    QVERIFY(!Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(vd, lines.cbegin(), lines.cend()));
    QCOMPARE(VD::detect_known_issues(vd, lines.cbegin(), lines.cend()), VD::IssueType::NON_PLANAR_VORONOI_DIAGRAM);
  }

  void paintedHoleFiniteJoin()
  {
    using namespace Slic3r;
    // OrcaSlicer test_voronoi.cpp, "Voronoi missing vertex 2". Here
    // the two coincident secondary edges are finite and cross a hole.
    const Points outer{{50000000,50000000},{-50000000,50000000},
                       {-50000000,-50000000},{50000000,-50000000}};
    const Points hole{{-45000000,-45000000},{-45000000,45000000},
                      {45000000,45000000},{45000000,8280000},{45000000,-45000000}};
    std::vector<ColoredLines> input(2);
    for (size_t i = 0; i < outer.size(); ++i)
      input[0].push_back({Line(outer[i], outer[(i+1)%outer.size()]), 0});
    for (size_t i = 0; i < hole.size(); ++i)
      input[1].push_back({Line(hole[i], hole[(i+1)%hole.size()]), i == 2 ? 1 : 3});
    ColoredLines lines = input[0];
    lines.insert(lines.end(), input[1].begin(), input[1].end());
    Geometry::VoronoiDiagram vd;
    vd.construct_voronoi(lines.cbegin(), lines.cend());
    QCOMPARE(vd.get_state(), Geometry::VoronoiDiagram::State::REPAIR_NOT_NEEDED);
    int crossings = 0;
    for (const auto &edge : vd.edges()) {
      if (!edge.is_finite() || !edge.is_secondary() || !edge.cell()->contains_segment()) continue;
      if (edge.cell()->source_index() != 6 && edge.cell()->source_index() != 7) continue;
      const auto *a = edge.vertex0(), *b = edge.vertex1();
      if (std::abs(a->y()-8280000)<.5 && std::abs(b->y()-8280000)<.5
          && std::min(a->x(), b->x()) < 45000000 && std::max(a->x(), b->x()) > 45000000)
        ++crossings;
    }
    QCOMPARE(crossings, 2);
    QVERIFY(Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(vd,lines.cbegin(),lines.cend()));
    // Reusing the same diagram after moving the paint joint by one grid
    // unit must not hide two coincident directions at a non-collinear kink.
    auto kink=lines;
    ++kink[6].line.b.x();
    ++kink[7].line.a.x();
    QVERIFY(!Geometry::VoronoiUtilsCgal::is_voronoi_diagram_planar_angle(vd,kink.cbegin(),kink.cend()));
    auto result = segment_painted_island(std::move(input), 4);
    ExPolygons all;
    for (const auto &faces : result) {
      QVERIFY(intersection_ex(all, faces).empty());
      all.insert(all.end(), faces.begin(), faces.end());
    }
    const ExPolygon expected(outer, hole);
    const auto merged = union_ex(all);
    QVERIFY(diff_ex(expected, merged).empty() && diff_ex(merged, expected).empty());
    QVERIFY(std::abs(area(all) - expected.area()) < 1.);
    QVERIFY(expolygons_contain(result[1], Point(45100000,8380000), false));
    QVERIFY(expolygons_contain(result[3], Point(45100000,8180000), false));
    QVERIFY(expolygons_contain(result[0], Point(49900000,8280000), false));
    QVERIFY(!expolygons_contain(all, Point(44900000,8280000)));
  }

  void calibrationSurfaces()
  {
    using namespace OWzx::MixedSurface;
    const Recipe recipe{4,{3,1},{50,50},.4,.2};
    auto base = coupon(recipe,false);
    QVERIFY(base);
    auto *part = base->objects[0]->volumes[0];
    QVERIFY(Slic3r::its_volume(part->mesh().its) > 0);
    QVERIFY(part->mmu_segmentation_facets.empty());
    const auto bands = plan(*part,recipe);
    QVERIFY(bands.paint);
    QCOMPARE(bands.cycles,16);
    QVERIFY(bands.areaXY >= 320.);
    QVERIFY(bands.areaZ >= 900.);
    auto hybrid = coupon(recipe,true);
    QVERIFY(hybrid);
    QVERIFY(!plan(*hybrid->objects[0]->volumes[0],recipe).paint);
    QVERIFY(!coupon({4,{1,1},{50,50},.4,.2},true));
    QVERIFY(!coupon({4,{1,2},{99,1},.8,.2},true));
    QVERIFY(coupon({5,{1,2,3},{40,30,30},.4,.2},true));
    QVERIFY(coupon({4,{3,1},{20,80},.4,.2},true));
    QVERIFY(coupon({32,{17,31},{60,40},.4,.2},true));
    auto *rotated = base->objects.front()->add_instance();
    rotated->set_rotation(Slic3r::Vec3d(0.,0.,1.));
    QVERIFY(!plan(*part,recipe).paint);
    base->objects.front()->delete_instance(1);
    Scene scene;
    QVERIFY(scene.project.mergeImportedModelIntoCurrentPlate(base.get()));
    QVERIFY(scene.project.addPlate());
    QVERIFY(scene.project.setCurrentPlateIndex(1));
    QVERIFY(scene.project.mergeImportedModelIntoCurrentPlate(hybrid.get()));
    scene.configure(true);
    QVERIFY2(scene.sliceAll(2), qPrintable(scene.slice.statusLabel()));
    for (int i=0; i<2; ++i) {
      QFile f(scene.slice.plateOutputPath(i));
      QVERIFY(f.open(QIODevice::ReadOnly));
      const auto bytes=f.readAll();
      checkGcode(bytes, firstMix.tools);
      Slic3r::GCodeConfig config;
      config.use_relative_e_distances.value=true;
      Slic3r::GCodeReader reader;
      reader.apply_config(config);
      int tool=0, changes=0, shortPaths=0, paths=0;
      std::map<int,QSet<int>> layers;
      QMap<int,double> edgeY;
      QMap<int,QSet<int>> stripes;
      QSet<int> leftEdge, rightEdge;
      // Probe both 0.5 mm passes in each 1 mm band, including near the
      // front wall and the rounded shoulder. A single pass per band still
      // satisfies the whole-band tool check but leaves a visible gap.
      const double probeY[] = {101.5, 107., 112.4};
      QMap<int,QSet<int>> crossings[3];
      QMap<int,QSet<int>> shoulder;
      const double section84[] = {103.5, 107., 111.};
      std::vector<std::array<int,5>> deposited84[2];
      std::vector<double> offsets84[2], hits84[2][3];
      int walls84[2][3][2]{};
      bool inside = true;
      reader.parse_buffer(bytes.constData(),size_t(bytes.size()),
          [&](Slic3r::GCodeReader &state,const Slic3r::GCodeReader::GCodeLine &line) {
        auto cmd=line.cmd();
        if (!cmd.empty() && cmd.front()=='T') {
          int next=QByteArrayView(cmd.data()+1,qsizetype(cmd.size()-1)).toInt();
          if (next!=tool) ++changes;
          tool=next;
        }
        if (!line.extruding(state) || line.dist_XY(state)<=0) return;
        ++paths;
        if (line.dist_XY(state)<.1) ++shortPaths;
        const int z=qRound(10*line.new_Z(state));
        const double x=line.new_X(state), y=line.new_Y(state);
        inside &= x>=94 && x<=126 && y>=101 && y<=119;
        edgeY[z]=std::max(edgeY.value(z),y);
        if (z % 2 == 0 && std::abs(line.new_Z(state) - .1*z) < .001) {
          if (std::min(double(state.x()),x) < 94.5) leftEdge.insert(z);
          if (std::max(double(state.x()),x) > 125.5) rightEdge.insert(z);
        }
        if (i == 1 && (z == 83 || z == 84)) {
          // Nominal layer 8.4 has two superimposed physical sublayers.
          // Compare undirected deposition paths, independent of travel order.
          const int sub = z-83;
          inside &= std::abs(line.new_Z(state) - .1*z) < .001;
          const double x0 = state.x(), y0 = state.y();
          std::array<int,2> a{qRound(x0*1000.), qRound(y0*1000.)};
          std::array<int,2> b{qRound(x*1000.), qRound(y*1000.)};
          if (b < a) std::swap(a,b);
          deposited84[sub].push_back({a[0],a[1],b[0],b[1],qRound(line.dist_E(state)*100000.)});
          if (std::abs(x-x0) > .5 && std::abs(y-y0) > .5) {
            // The sparse infill runs at -45 degrees. x+y indexes its lines.
            inside &= std::abs((x+y)-(x0+y0)) < .03;
            offsets84[sub].push_back((x+y+x0+y0)*.5);
          }
          for (int probe=0; probe<3; ++probe) {
            const double at = section84[probe];
            if ((y0 <= at) == (y <= at)) continue;
            const double hit = x0+(x-x0)*(at-y0)/(y-y0);
            if (std::abs(hit-94.225) < .02) ++walls84[sub][probe][0];
            if (std::abs(hit-125.775) < .02) ++walls84[sub][probe][1];
            if (std::abs(x-x0) > .5 && std::abs(y-y0) > .5)
              hits84[sub][probe].push_back(hit);
          }
        }
        // The preceding layer also splits the rounded shoulder into bands.
        // Probe the interior 30 bands, away from both unpainted side walls.
        if (i == 1 && z == 90 && (state.y() <= 113.25) != (y <= 113.25)) {
          const double hit = state.x() + (x-state.x())*(113.25-state.y())/(y-state.y());
          if (hit > 95. && hit < 125.) {
            const int lane = qRound((hit - 94.25) / .5);
            inside &= std::abs(hit - (94.25 + .5*lane)) < .05;
            shoulder[lane].insert(tool);
          }
        }
        if (i == 1 && z == 92) {
          const double x0 = state.x(), y0 = state.y();
          for (int probe = 0; probe < 3; ++probe) {
            const double at = probeY[probe];
            if ((y0 <= at) == (y <= at)) continue;
            const double hit = x0 + (x - x0) * (at - y0) / (y - y0);
            const int lane = qRound((hit - 94.25) / .5);
            inside &= std::abs(hit - (94.25 + .5 * lane)) < .05;
            crossings[probe][lane].insert(tool);
          }
        }
        layers[z].insert(tool);
        if (z==92 && std::abs(line.new_Y(state)-state.y())>10.)
          stripes[int(x-94)].insert(tool);
      });
      QVERIFY(!layers.empty());
      QVERIFY(inside);
      for (int z = 2; z <= 92; z += 2) {
        QVERIFY2(leftEdge.contains(z) && rightEdge.contains(z),
                 qPrintable(QStringLiteral("Incomplete width at Z=%1").arg(z * .1)));
      }
      // Probe the vertical wall, tangent ramp and rounded shoulder on
      // the actual extrusion envelope, excluding retractions and Z hops.
      QVERIFY(std::abs(edgeY.value(20)-118.775)<.1);
      QVERIFY(std::abs(edgeY.value(60)-116.875)<.1);
      QVERIFY(std::abs(edgeY.value(86)-114.165)<.1);
      QVERIFY(std::abs(edgeY.value(92)-112.68)<.1);
      QCOMPARE(layers.at(20).size(),size_t(1));
      QCOMPARE(layers.at(60).size(),size_t(1));
      if (i==1) {
        QCOMPARE(layers.at(83), QSet<int>{0});
        QCOMPARE(layers.at(84), QSet<int>{2});
        for (int sub=0; sub<2; ++sub) {
          auto &paths84 = deposited84[sub];
          std::sort(paths84.begin(), paths84.end());
          auto &offsets = offsets84[sub];
          std::sort(offsets.begin(), offsets.end());
          QCOMPARE(offsets.size(), size_t(13));
          QVERIFY(std::abs(offsets.front()-198.239) < .03);
          for (size_t k=1; k<offsets.size(); ++k)
            QVERIFY(std::abs(offsets[k]-offsets[k-1]-3.109) < .03);
          for (int probe=0; probe<3; ++probe) {
            QCOMPARE(walls84[sub][probe][0], 1);
            QCOMPARE(walls84[sub][probe][1], 1);
            auto &hits = hits84[sub][probe];
            std::sort(hits.begin(), hits.end());
            QCOMPARE(hits.size(), size_t(probe==2 ? 10 : 9));
            QVERIFY(hits.front()<98. && hits.back()>122.);
            for (size_t k=1; k<hits.size(); ++k)
              QVERIFY(std::abs(hits[k]-hits[k-1]-3.109) < .03);
          }
        }
        QVERIFY(deposited84[0] == deposited84[1]);
        QCOMPARE(shoulder.size(), 60);
        for (int lane = 2; lane < 62; ++lane)
          QCOMPARE(shoulder.value(lane), QSet<int>{(lane / 2) % 2 ? 0 : 2});
        for (const auto &section : crossings) {
          QCOMPARE(section.size(), 64);
          for (int lane = 0; lane < 64; ++lane)
            QCOMPARE(section.value(lane), QSet<int>{(lane / 2) % 2 ? 0 : 2});
        }
        QCOMPARE(stripes.size(),32);
        for (int band=0;band<32;++band)
          QCOMPARE(stripes.value(band),QSet<int>{band%2 ? 0 : 2});
      }
      QVERIFY(changes>0 && changes<=92);
      qInfo() << "mixed-coupon" << i << "top" << layers.rbegin()->first/10. << layers.rbegin()->second
              << "moves" << paths << "short" << shortPaths << "changes" << changes
              << scene.slice.plateWeight(i) << scene.slice.plateEstimatedTime(i);
      QVERIFY(paths>100);
      QVERIFY(shortPaths < paths/5);
      if (i==1) QCOMPARE(layers.rbegin()->second, firstMix.tools);
      else QCOMPARE(layers.rbegin()->second.size(), 1);
      const auto keep=qEnvironmentVariable("OWZX_MIX_OUTPUT_DIR");
      if (!keep.isEmpty()) QVERIFY(f.copy(QDir(keep).filePath(QString("coupon%1.gcode").arg(i))));
    }
  }

  void differentRecipesAndCachedReuse()
  {
    Scene scene;
    QVERIFY2(scene.load(true), qPrintable(scene.project.lastError()));
    QVERIFY2(scene.sliceAll(2), qPrintable(scene.slice.statusLabel()));
    const auto a = scene.slice.plateSliceInfo(0);
    const auto b = scene.slice.plateSliceInfo(1);
    QVERIFY(a && a->valid && a->usedMixedFilaments.contains(3));
    QVERIFY(b && b->valid && b->usedMixedFilaments.contains(4));

    // A later save overlay must never supply metadata for already sliced paths.
    scene.project.setProjectConfigOverlay({
        {"filament_type", QStringList(5, "PLA")}, {"filament_colour", QStringList(5, "#FFFF00")},
        {"filament_mixed_components", QStringList{"", "", "", "2,3", "1,2"}}});
    const QString all = files.filePath("both.gcode.3mf");
    QVERIFY2(scene.exportAll(all), qPrintable(scene.project.lastError()));
    checkArchive(all, {{1, firstMix}, {2, secondMix}});
    const auto keep = qEnvironmentVariable("OWZX_MIX_OUTPUT_DIR");
    if (!keep.isEmpty())
      QVERIFY(QFile::copy(all, QDir(keep).filePath(QFileInfo(all).fileName())));

    const auto firstId = scene.slice.plateResultId(0);
    const auto secondId = scene.slice.plateResultId(1);
    QVERIFY2(scene.sliceAll(2), qPrintable(scene.slice.statusLabel()));
    QCOMPARE(scene.slice.plateResultId(0), firstId);
    QCOMPARE(scene.slice.plateResultId(1), secondId);
    QVERIFY(scene.project.setCurrentPlateIndex(1));
    QSignalSpy done(&scene.slice, &SliceService::sliceFinished);
    QSignalSpy failed(&scene.slice, &SliceService::sliceFailed);
    const QString gcode = scene.slice.plateOutputPath(1);
    QVERIFY(scene.slice.loadGCodeFromPrevious(gcode));
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 60000);
    QVERIFY2(failed.isEmpty(), qPrintable(scene.slice.statusLabel()));
    QCOMPARE(scene.slice.plateResultSource(1), int(SliceService::ResultSource::PreviousGCode));
    const QString second = files.filePath("second.gcode.3mf");
    QVERIFY2(scene.project.exportGcode3mf(1, second, gcode, scene.slice.plateSliceInfos()),
             qPrintable(scene.project.lastError()));
    checkArchive(second, {{2, secondMix}});

    // The stable print identity moves with the plate. Both the XML index
    // and the embedded filename must use its new position.
    QVERIFY(scene.project.movePlate(1, 0));
    QCOMPARE(scene.slice.plateOutputPath(0), gcode);
    const QString moved = files.filePath("moved.gcode.3mf");
    QVERIFY2(scene.exportAll(moved), qPrintable(scene.project.lastError()));
    checkArchive(moved, {{1, secondMix}, {2, firstMix}});
  }

  void invalidateAndResliceAsPhysical()
  {
    Scene scene;
    QVERIFY2(scene.load(true), qPrintable(scene.project.lastError()));
    QVERIFY2(scene.sliceAll(2), qPrintable(scene.slice.statusLabel()));
    const auto oldInfos = scene.slice.plateSliceInfos();
    const QString oldPath = scene.slice.plateOutputPath(0);
    const auto keepAlive = scene.slice.retainOutput(oldPath);
    const auto secondId = scene.slice.plateResultId(1);
    const auto reuseCount = scene.slice.persistentSliceReuseCount();
    QVERIFY(scene.project.setVolumeExtruderId(0, 0, 1));
    scene.slice.invalidateResultsPreservePrints(0);
    QVERIFY(!scene.slice.plateSliceInfo(0));
    QVERIFY(!scene.slice.plateSliceInfos().contains(0));
    QVERIFY(keepAlive && QFileInfo::exists(oldPath));
    const QString stale = files.filePath("stale.gcode.3mf");
    QVERIFY(!scene.project.exportGcode3mf(0, stale, oldPath, oldInfos));
    QVERIFY(!QFileInfo::exists(stale));
    const QString remaining = files.filePath("remaining.gcode.3mf");
    QVERIFY2(scene.exportAll(remaining), qPrintable(scene.project.lastError()));
    checkArchive(remaining, {{2, secondMix}});

    // Slice All must reuse B and rebuild A with no mixed usage, even though
    // both recipes are still defined and A reuses its persistent Print.
    QSignalSpy sliced(&scene.slice, &SliceService::plateSliceCompleted);
    QVERIFY2(scene.sliceAll(1), qPrintable(scene.slice.statusLabel()));
    QCOMPARE(sliced.size(), 1);
    QCOMPARE(sliced.first().first().toInt(), 0);
    QCOMPARE(scene.slice.persistentSliceReuseCount(), reuseCount + 1);
    QCOMPARE(scene.slice.plateResultId(1), secondId);
    const auto a = scene.slice.plateSliceInfo(0);
    QVERIFY(a && a->valid && a->usedMixedFilaments.isEmpty());
    const QString refreshed = files.filePath("resliced.gcode.3mf");
    QVERIFY2(scene.exportAll(refreshed), qPrintable(scene.project.lastError()));
    checkArchive(refreshed, {{1, plain}, {2, secondMix}});
  }

  void paintedWallCallers_data()
  {
    QTest::addColumn<bool>("fuzzy");
    QTest::newRow("ordinary-two-filament") << false;
    QTest::newRow("fuzzy-painted-only") << true;
  }

  void paintedWallCallers()
  {
    QFETCH(bool, fuzzy);
    Scene scene;
    QVERIFY2(scene.load(false), qPrintable(scene.project.lastError()));
    if (fuzzy) scene.configure(false, true);
    auto mesh = scene.project.volumeMeshTriangleMesh(0, 0);
    QVERIFY(mesh);
    Slic3r::TriangleSelector selector(*mesh);
    // Paint one triangle of the +X wall. Each intermediate layer has a
    // moving colour change within a straight side, with no mixed slots.
    const auto &its = mesh->its;
    float right = its.vertices.front().x();
    for (const auto &p : its.vertices) right = std::max(right, p.x());
    int selected = -1;
    for (const auto &f : its.indices)
      if (its.vertices[f[0]].x() == right && its.vertices[f[1]].x() == right && its.vertices[f[2]].x() == right) {
        selected = int(&f - its.indices.data());
        break;
      }
    QVERIFY(selected >= 0);
    selector.set_facet(selected, fuzzy ? Slic3r::EnforcerBlockerType::FUZZY_SKIN : Slic3r::EnforcerBlockerType::Extruder2);
    const PaintKind kind = fuzzy ? PaintKind::FuzzySkin : PaintKind::Mmu;
    QVERIFY(scene.project.writePaintToModelVolume(0, 0, kind, selector));
    QVERIFY(scene.project.hasPaintOnModelVolume(0, 0, kind));
    QSignalSpy done(&scene.slice, &SliceService::sliceFinished);
    QSignalSpy failed(&scene.slice, &SliceService::sliceFailed);
    scene.slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 180000);
    QVERIFY2(failed.isEmpty(), qPrintable(scene.slice.statusLabel()));
    QFile f(scene.slice.plateOutputPath(0));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const auto bytes = f.readAll();
    checkGcode(bytes, fuzzy ? QSet<int>{0} : QSet<int>{0,1});
    if (!fuzzy) return;

    Slic3r::GCodeConfig config;
    config.use_relative_e_distances.value = true;
    Slic3r::GCodeReader reader;
    reader.apply_config(config);
    struct Move { double x0, y0, x1, y1; };
    std::vector<Move> strokes;
    reader.parse_buffer(bytes.constData(), size_t(bytes.size()),
        [&](Slic3r::GCodeReader &state, const Slic3r::GCodeReader::GCodeLine &line) {
      if (line.extruding(state) && line.dist_XY(state)>0 && std::abs(line.new_Z(state)-1.)<.001)
        strokes.push_back({state.x(),state.y(),line.new_X(state),line.new_Y(state)});
    });
    QVERIFY(!strokes.empty());
    double minX=strokes.front().x0, maxX=minX;
    for (const auto &m : strokes) {
      minX = std::min({minX,m.x0,m.x1});
      maxX = std::max({maxX,m.x0,m.x1});
    }
    int painted = 0, plain = 0;
    for (const auto &m : strokes) {
      const double dx = std::abs(m.x1-m.x0), dy = std::abs(m.y1-m.y0);
      if (dx < .005 || dx > .45 || dy < .08 || dy > 1.6) continue;
      painted += std::min(m.x0,m.x1) > maxX-.5;
      plain += std::max(m.x0,m.x1) < minX+.5;
    }
    QVERIFY2(painted >= 4 && painted > plain, qPrintable(QString("painted %1, plain %2").arg(painted).arg(plain)));
  }

  void noMixedSlots()
  {
    Scene scene;
    QVERIFY2(scene.load(false), qPrintable(scene.project.lastError()));
    QSignalSpy done(&scene.slice, &SliceService::sliceFinished);
    QSignalSpy failed(&scene.slice, &SliceService::sliceFailed);
    scene.slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 180000);
    QVERIFY2(failed.isEmpty(), qPrintable(scene.slice.statusLabel()));
    const QString path = files.filePath("plain.gcode.3mf");
    QVERIFY2(scene.project.exportGcode3mf(0, path, scene.slice.plateOutputPath(0), scene.slice.plateSliceInfos()),
             qPrintable(scene.project.lastError()));
    checkArchive(path, {{1, plain}});
  }

  void effectiveGradientCurveIsLocaleIndependent()
  {
    const char *prevLocale = std::setlocale(LC_NUMERIC, nullptr);
    const std::string savedLocale = prevLocale ? prevLocale : "C";
    const auto restoreLocale = qScopeGuard([&] {
      std::setlocale(LC_NUMERIC, savedLocale.c_str());
    });
    // Switch to a comma-decimal locale when installed on the host so any
    // locale-sensitive sscanf regression is caught directly.
    if (!std::setlocale(LC_NUMERIC, "de_DE.UTF-8"))
      std::setlocale(LC_NUMERIC, "fr_FR.UTF-8");

    const QVariantList anchors = OWzx::MixedFilamentService::effectiveGradientCurve(
        QString(), QStringLiteral("0.9,0.1"));
    QCOMPARE(anchors.size(), 2);
    QVERIFY(std::abs(anchors.at(0).toMap().value(QStringLiteral("y")).toDouble() - 0.9) < 1e-4);
    QVERIFY(std::abs(anchors.at(1).toMap().value(QStringLiteral("y")).toDouble() - 0.1) < 1e-4);
  }

  void findFixedMixedSlotRejectsGradientSlots()
  {
    const QStringList isMixed{QStringLiteral("1"), QStringLiteral("1")};
    const QStringList components{QStringLiteral("1,2"), QStringLiteral("1,2")};
    const QStringList ratios{QStringLiteral("0.5000,0.5000"), QStringLiteral("0.5000,0.5000")};
    const QStringList onlyGradient{QStringLiteral("1"), QStringLiteral("1")};
    const QStringList firstGradientSecondFixed{QStringLiteral("1"), QStringLiteral("0")};

    QCOMPARE(OWzx::MixedFilamentService::findFixedMixedSlot(
                 isMixed, components, ratios, {1, 2}, {50, 50}, onlyGradient),
             -1);
    QCOMPARE(OWzx::MixedFilamentService::findFixedMixedSlot(
                 isMixed, components, ratios, {1, 2}, {50, 50}, firstGradientSecondFixed),
             1);
  }
};

QTEST_MAIN(MixedFilamentArchiveTests)
#include "MixedFilamentArchiveTests.moc"
