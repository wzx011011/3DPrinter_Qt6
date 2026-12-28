#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/IO/STL.h>
#include <CGAL/Polygon_mesh_processing/orientation.h>
#include <CGAL/Polygon_mesh_processing/repair_self_intersections.h>
#include <CGAL/Surface_mesh.h>
#include <CGAL/boost/graph/IO/STL.h>

#include "VehicleSolid.h"
#include <QDir>
#include <QFile>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace OWzx::VehicleFit
{
namespace
{
namespace PMP = CGAL::Polygon_mesh_processing;
using Point = CGAL::Exact_predicates_inexact_constructions_kernel::Point_3;
using Surface = CGAL::Surface_mesh<Point>;

bool readClosed(const QString &path, Surface &mesh)
{
  std::ifstream file(std::filesystem::path(path.toStdU16String()), std::ios::binary);
  CGAL::IO::set_mode(file, CGAL::IO::BINARY);
  std::vector<Point> points;
  std::vector<std::array<size_t, 3>> triangles;
  if (!CGAL::IO::read_STL(file, points, triangles) || triangles.empty())
    return false;
  mesh.reserve(points.size(), triangles.size() * 3 / 2, triangles.size());
  for (const auto &point : points) {
    if (!std::isfinite(point.x()) || !std::isfinite(point.y()) || !std::isfinite(point.z()))
      return false;
    mesh.add_vertex(point);
  }
  for (auto t : triangles) {
    if (CGAL::collinear(points[t[0]], points[t[1]], points[t[2]]) ||
        mesh.add_face(Surface::Vertex_index(t[0]), Surface::Vertex_index(t[1]), Surface::Vertex_index(t[2])) ==
            Surface::null_face())
      return false;
  }
  return CGAL::is_closed(mesh);
}
} // namespace

int finishSolid(const QString &folder)
{
  try {
    const QDir dir(folder);
    const auto dest = dir.filePath("print.stl");
    Surface mesh;
    if (!readClosed(dir.filePath("candidate.stl"), mesh))
      return -1;

    using Hit = std::pair<Surface::Face_index, Surface::Face_index>;
    std::vector<Hit> hits;
    constexpr size_t limit = 2048;
    PMP::self_intersections(mesh, std::back_inserter(hits), CGAL::parameters::maximum_number(limit));
    if (hits.size() >= limit)
      return -1;
    if (!hits.empty() &&
        !PMP::experimental::remove_self_intersections(mesh, CGAL::parameters::preserve_genus(true)))
      return -1;
    {
      std::ofstream file(std::filesystem::path(dest.toStdU16String()), std::ios::binary);
      CGAL::IO::set_mode(file, CGAL::IO::BINARY);
      if (!CGAL::IO::write_STL(file, mesh) || !file.flush())
        return -1;
    }
    // The float32 conversion itself can introduce intersections. Check the
    // exact exported file, before the worker compares its four projections.
    Surface readback;
    if (!readClosed(dest, readback) || PMP::does_self_intersect(readback) || !PMP::does_bound_a_volume(readback))
      return -1;
    return int(hits.size());
  } catch (const std::exception &) {
    return -1;
  }
}
} // namespace OWzx::VehicleFit
