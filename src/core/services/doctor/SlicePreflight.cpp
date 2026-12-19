#include "core/services/doctor/SlicePreflight.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <utility>

namespace OWzx::SlicePreflight {
namespace {

constexpr double kEps = 1e-9;
constexpr double kAreaEps = 1e-12;   // faces below this area are degenerate
constexpr double kNormalDownEps = 1e-6;
constexpr double kMaxLineWidthMultiplier = 5.0; // libslic3r.h:78
constexpr double kNozzleMin = 0.005;            // PrintConfig.cpp Slic3r::validate
constexpr double kFilamentDiameterMin = 1.0;    // PrintConfig.cpp Slic3r::validate
constexpr double kVolumetricSpeedFloor = 0.5;   // ConfigManipulation.cpp:200-215

bool isFinite(double v) { return std::isfinite(v); }

double rad2deg(double rad) { return rad * 180.0 / 3.14159265358979323846; }

// Locale-independent fixed-decimal formatting (snprintf would honor the C
// locale's decimal point; the findings must be byte-identical everywhere).
std::string fmt(double value, int decimals)
{
  if (!isFinite(value))
    return std::isnan(value) ? "nan" : (value < 0 ? "-inf" : "inf");
  const double scaled = value * std::pow(10.0, decimals);
  if (!isFinite(scaled) || std::fabs(scaled) >= 9.0e15)
    return "range";
  const long long rounded = std::llround(scaled);
  const bool negative = rounded < 0;
  const unsigned long long magnitude =
      negative ? static_cast<unsigned long long>(-rounded) : static_cast<unsigned long long>(rounded);
  unsigned long long whole = magnitude;
  std::string fraction;
  if (decimals > 0) {
    unsigned long long scale = 1;
    for (int i = 0; i < decimals; ++i)
      scale *= 10;
    whole = magnitude / scale;
    const unsigned long long rest = magnitude % scale;
    fraction = std::to_string(rest);
    while (fraction.size() < static_cast<std::size_t>(decimals))
      fraction.insert(fraction.begin(), '0');
  }
  std::string text = (negative && magnitude != 0 ? std::string("-") : std::string()) + std::to_string(whole);
  if (!fraction.empty())
    text += "." + fraction;
  return text;
}

std::string mm(double v) { return fmt(v, 3) + " mm"; }
std::string mm2(double v) { return fmt(v, 2) + " mm2"; }
std::string mm3s(double v) { return fmt(v, 3) + " mm3/s"; }
std::string deg_(double v) { return fmt(v, 1) + " deg"; }

Finding makeFinding(const char* id, Severity severity, const char* summary)
{
  Finding f;
  f.id = id;
  f.severity = severity;
  f.summary = summary;
  return f;
}

void pushMetric(Finding &f, const char* key, double value)
{
  f.metrics.emplace_back(key, value);
}

void pushSample(Finding &f, std::size_t cap, const Vec3 &point)
{
  if (f.samplePoints.size() < cap)
    f.samplePoints.push_back(point);
}

// ---------------- vector helpers ----------------

std::optional<double> minOf(const std::optional<std::vector<double>> &values)
{
  if (!values)
    return std::nullopt;
  std::optional<double> result;
  for (double v : *values)
    if (isFinite(v) && (!result || v < *result))
      result = v;
  return result;
}

std::optional<double> maxOf(const std::optional<std::vector<double>> &values)
{
  if (!values)
    return std::nullopt;
  std::optional<double> result;
  for (double v : *values)
    if (isFinite(v) && (!result || v > *result))
      result = v;
  return result;
}

// Smallest strictly positive finite entry, if any (zeros mean "no limit").
std::optional<double> minPositiveOf(const std::optional<std::vector<double>> &values)
{
  if (!values)
    return std::nullopt;
  std::optional<double> result;
  for (double v : *values)
    if (isFinite(v) && v > kEps && (!result || v < *result))
      result = v;
  return result;
}

double clampUnit(double v) { return std::max(-1.0, std::min(1.0, v)); }

double resolvedWidth(const Width &w, double nozzle)
{
  return w.percent ? w.value * 0.01 * nozzle : w.value;
}

double slopeFromHorizontalDeg(const Vec3 &unitNormal)
{
  // Angle between the face plane and the horizontal plane: 0 deg for a flat
  // ceiling, 90 deg for a vertical wall. Matches the upstream support rule
  // (faces flatter than the threshold need support, SupportMaterial.cpp:1614).
  return rad2deg(std::acos(clampUnit(std::fabs(unitNormal.z))));
}

// ---------------- mesh analysis ----------------

struct FaceInfo
{
  Vec3 normal = {0.0, 0.0, 1.0}; // unit, outward for correctly oriented soup
  double area = 0.0;
  Vec3 centroid = {0.0, 0.0, 0.0};
  double minZ = 0.0;
  double maxZ = 0.0;
  double slopeDeg = 90.0;
  bool degenerate = false;
};

struct MeshAnalysis
{
  bool valid = true;
  std::string problem;
  std::vector<FaceInfo> faces;
  std::size_t degenerateFaces = 0;
  Vec3 lo = {0.0, 0.0, 0.0};
  Vec3 hi = {0.0, 0.0, 0.0};
  double zMin = 0.0;
  double zMax = 0.0;
  double totalArea = 0.0;       // non-degenerate faces only
  double contactAreaXY = 0.0;   // downward faces fully inside the bed band
  std::vector<std::size_t> contactFaces;
};

MeshAnalysis analyzeMesh(const PreflightMesh &mesh, double bedBand)
{
  MeshAnalysis out;
  if (mesh.triangles.empty() || mesh.vertices.empty()) {
    out.valid = false;
    out.problem = mesh.vertices.empty() ? "no vertices" : "no triangles";
    return out;
  }
  if (mesh.triangles.size() % 3 != 0) {
    out.valid = false;
    out.problem = "triangle index count is not a multiple of 3";
    return out;
  }
  const std::size_t faceCount = mesh.triangles.size() / 3;
  out.faces.resize(faceCount);
  bool firstVertex = true;
  for (const Vec3 &v : mesh.vertices) {
    if (!isFinite(v.x) || !isFinite(v.y) || !isFinite(v.z)) {
      out.valid = false;
      out.problem = "non-finite vertex coordinate";
      return out;
    }
    if (firstVertex) {
      out.lo = out.hi = v;
      out.zMin = out.zMax = v.z;
      firstVertex = false;
    } else {
      out.lo.x = std::min(out.lo.x, v.x);
      out.lo.y = std::min(out.lo.y, v.y);
      out.lo.z = std::min(out.lo.z, v.z);
      out.hi.x = std::max(out.hi.x, v.x);
      out.hi.y = std::max(out.hi.y, v.y);
      out.hi.z = std::max(out.hi.z, v.z);
      out.zMin = std::min(out.zMin, v.z);
      out.zMax = std::max(out.zMax, v.z);
    }
  }
  for (std::size_t f = 0; f < faceCount; ++f) {
    const int32_t ia = mesh.triangles[3 * f + 0];
    const int32_t ib = mesh.triangles[3 * f + 1];
    const int32_t ic = mesh.triangles[3 * f + 2];
    if (ia < 0 || ib < 0 || ic < 0 ||
        static_cast<std::size_t>(ia) >= mesh.vertices.size() ||
        static_cast<std::size_t>(ib) >= mesh.vertices.size() ||
        static_cast<std::size_t>(ic) >= mesh.vertices.size()) {
      out.valid = false;
      out.problem = "triangle references a vertex out of range";
      return out;
    }
    const Vec3 &a = mesh.vertices[static_cast<std::size_t>(ia)];
    const Vec3 &b = mesh.vertices[static_cast<std::size_t>(ib)];
    const Vec3 &c = mesh.vertices[static_cast<std::size_t>(ic)];
    FaceInfo &info = out.faces[f];
    info.centroid = {(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0};
    info.minZ = std::min(a.z, std::min(b.z, c.z));
    info.maxZ = std::max(a.z, std::max(b.z, c.z));
    const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
    const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
    const double nx = uy * vz - uz * vy;
    const double ny = uz * vx - ux * vz;
    const double nz = ux * vy - uy * vx;
    const double norm = std::sqrt(nx * nx + ny * ny + nz * nz);
    info.area = 0.5 * norm;
    if (!isFinite(norm) || info.area <= kAreaEps) {
      info.degenerate = true;
      ++out.degenerateFaces;
      continue;
    }
    info.normal = {nx / norm, ny / norm, nz / norm};
    info.slopeDeg = slopeFromHorizontalDeg(info.normal);
    out.totalArea += info.area;
    const bool restsOnBed = info.maxZ <= out.zMin + bedBand;
    if (restsOnBed && info.normal.z < -kNormalDownEps) {
      out.contactAreaXY += info.area * std::fabs(info.normal.z);
      out.contactFaces.push_back(f);
    }
  }
  return out;
}

bool isContactFace(const MeshAnalysis &mesh, const FaceInfo &face, double bedBand)
{
  return face.maxZ <= mesh.zMin + bedBand;
}

// ---------------- evidence ordering ----------------

// Deterministic top-k: largest area first, ties broken by the smaller face
// index (partial_sort keeps the sequence independent of container order).
template <typename Container>
void orderFacesByAreaDesc(Container &list)
{
  std::partial_sort(list.begin(), list.begin() + std::min<std::size_t>(list.size(), 16), list.end(),
                    [](const auto &lhs, const auto &rhs) {
                      if (lhs.area != rhs.area)
                        return lhs.area > rhs.area;
                      return lhs.index < rhs.index;
                    });
}

// ---------------- 3D grid for thickness probes ----------------

struct TriGrid
{
  Vec3 lo = {0.0, 0.0, 0.0};
  double cell = 1.0;
  int nx = 1, ny = 1, nz = 1;
  std::vector<std::vector<int32_t>> cells;

  int index(int x, int y, int z) const { return (z * ny + y) * nx + x; }
};

TriGrid buildGrid(const PreflightMesh &mesh, const MeshAnalysis &analysis)
{
  TriGrid grid;
  grid.lo = analysis.lo;
  const double ex = std::max(analysis.hi.x - analysis.lo.x, 0.0);
  const double ey = std::max(analysis.hi.y - analysis.lo.y, 0.0);
  const double ez = std::max(analysis.hi.z - analysis.lo.z, 0.0);
  const double maxExtent = std::max(ex, std::max(ey, ez));
  grid.cell = std::max(maxExtent / 64.0, 1e-3);
  grid.nx = std::max(1, std::min(64, static_cast<int>(std::ceil(ex / grid.cell))));
  grid.ny = std::max(1, std::min(64, static_cast<int>(std::ceil(ey / grid.cell))));
  grid.nz = std::max(1, std::min(64, static_cast<int>(std::ceil(ez / grid.cell))));
  grid.cells.assign(static_cast<std::size_t>(grid.nx) * grid.ny * grid.nz, {});
  const std::size_t faceCount = analysis.faces.size();
  for (std::size_t f = 0; f < faceCount; ++f) {
    if (analysis.faces[f].degenerate)
      continue;
    Vec3 lo = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * f])];
    Vec3 hi = lo;
    for (int k = 1; k < 3; ++k) {
      const Vec3 &v = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * f + k])];
      lo.x = std::min(lo.x, v.x); hi.x = std::max(hi.x, v.x);
      lo.y = std::min(lo.y, v.y); hi.y = std::max(hi.y, v.y);
      lo.z = std::min(lo.z, v.z); hi.z = std::max(hi.z, v.z);
    }
    const int x0 = std::max(0, std::min(grid.nx - 1, static_cast<int>((lo.x - grid.lo.x) / grid.cell)));
    const int x1 = std::max(0, std::min(grid.nx - 1, static_cast<int>((hi.x - grid.lo.x) / grid.cell)));
    const int y0 = std::max(0, std::min(grid.ny - 1, static_cast<int>((lo.y - grid.lo.y) / grid.cell)));
    const int y1 = std::max(0, std::min(grid.ny - 1, static_cast<int>((hi.y - grid.lo.y) / grid.cell)));
    const int z0 = std::max(0, std::min(grid.nz - 1, static_cast<int>((lo.z - grid.lo.z) / grid.cell)));
    const int z1 = std::max(0, std::min(grid.nz - 1, static_cast<int>((hi.z - grid.lo.z) / grid.cell)));
    // Faces are visited in index order, so every cell's list stays index-sorted.
    for (int z = z0; z <= z1; ++z)
      for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
          grid.cells[static_cast<std::size_t>(grid.index(x, y, z))].push_back(static_cast<int32_t>(f));
  }
  return grid;
}

// Moller-Trumbore, double sided.
bool rayTriangle(const Vec3 &o, const Vec3 &d, const Vec3 &a, const Vec3 &b, const Vec3 &c, double &tOut)
{
  const double ex = b.x - a.x, ey = b.y - a.y, ez = b.z - a.z;
  const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
  const double px = d.y * vz - d.z * vy;
  const double py = d.z * vx - d.x * vz;
  const double pz = d.x * vy - d.y * vx;
  const double det = ex * px + ey * py + ez * pz;
  if (std::fabs(det) < 1e-15)
    return false;
  const double invDet = 1.0 / det;
  const double tx = o.x - a.x, ty = o.y - a.y, tz = o.z - a.z;
  const double u = (tx * px + ty * py + tz * pz) * invDet;
  if (u < -1e-9 || u > 1.0 + 1e-9)
    return false;
  const double qx = ty * ez - tz * ey;
  const double qy = tz * ex - tx * ez;
  const double qz = tx * ey - ty * ex;
  // Moller-Trumbore: v = dir . q and t = edge2 . q with q = tvec x edge1;
  // every dot in its natural component order (a swizzled dot silently shifts
  // distances or rejects valid hits, which is worse than a clean miss).
  const double v = (d.x * qx + d.y * qy + d.z * qz) * invDet;
  if (v < -1e-9 || u + v > 1.0 + 1e-9)
    return false;
  const double t = (vx * qx + vy * qy + vz * qz) * invDet;
  if (t <= 1e-6)
    return false;
  tOut = t;
  return true;
}

// March the ray cell by cell (Amanatides & Woo); returns the distance to the
// nearest triangle hit (excluding the source face), or nullopt if the ray
// leaves the mesh without a hit.
std::optional<double> probeThickness(const Vec3 &origin, const Vec3 &dir, const TriGrid &grid,
                                     const PreflightMesh &mesh, int32_t sourceFace)
{
  const double exitGuard = 1e9;
  int ix = std::max(0, std::min(grid.nx - 1, static_cast<int>((origin.x - grid.lo.x) / grid.cell)));
  int iy = std::max(0, std::min(grid.ny - 1, static_cast<int>((origin.y - grid.lo.y) / grid.cell)));
  int iz = std::max(0, std::min(grid.nz - 1, static_cast<int>((origin.z - grid.lo.z) / grid.cell)));
  const int stepX = dir.x > 0 ? 1 : (dir.x < 0 ? -1 : 0);
  const int stepY = dir.y > 0 ? 1 : (dir.y < 0 ? -1 : 0);
  const int stepZ = dir.z > 0 ? 1 : (dir.z < 0 ? -1 : 0);
  const double invAbsX = std::fabs(dir.x) > 1e-15 ? 1.0 / std::fabs(dir.x) : exitGuard;
  const double invAbsY = std::fabs(dir.y) > 1e-15 ? 1.0 / std::fabs(dir.y) : exitGuard;
  const double invAbsZ = std::fabs(dir.z) > 1e-15 ? 1.0 / std::fabs(dir.z) : exitGuard;
  const double tDeltaX = grid.cell * invAbsX;
  const double tDeltaY = grid.cell * invAbsY;
  const double tDeltaZ = grid.cell * invAbsZ;
  auto boundaryT = [&](double o, double d, double lo, double cell, int cur, int step) {
    if (step == 0)
      return exitGuard;
    const double next = (step > 0) ? lo + (cur + 1) * cell : lo + cur * cell;
    return (next - o) / d;
  };
  double tMaxX = boundaryT(origin.x, dir.x, grid.lo.x, grid.cell, ix, stepX);
  double tMaxY = boundaryT(origin.y, dir.y, grid.lo.y, grid.cell, iy, stepY);
  double tMaxZ = boundaryT(origin.z, dir.z, grid.lo.z, grid.cell, iz, stepZ);
  std::optional<double> best;
  const int maxSteps = 3 * (grid.nx + grid.ny + grid.nz) + 3;
  for (int step = 0; step < maxSteps; ++step) {
    // Any hit found so far that is closer than the entry of the next cell
    // cannot be beaten, because cells are visited in increasing distance.
    const double nextEntry = std::min(tMaxX, std::min(tMaxY, tMaxZ));
    if (best && *best <= nextEntry)
      break;
    const auto &cellFaces = grid.cells[static_cast<std::size_t>(grid.index(ix, iy, iz))];
    for (int32_t f : cellFaces) {
      if (f == sourceFace)
        continue;
      const Vec3 &a = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * static_cast<std::size_t>(f) + 0])];
      const Vec3 &b = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * static_cast<std::size_t>(f) + 1])];
      const Vec3 &c = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * static_cast<std::size_t>(f) + 2])];
      double t = 0.0;
      if (rayTriangle(origin, dir, a, b, c, t) && (!best || t < *best))
        best = t;
    }
    if (tMaxX < tMaxY && tMaxX < tMaxZ) {
      ix += stepX;
      if (ix < 0 || ix >= grid.nx)
        break;
      tMaxX += tDeltaX;
    } else if (tMaxY < tMaxZ) {
      iy += stepY;
      if (iy < 0 || iy >= grid.ny)
        break;
      tMaxY += tDeltaY;
    } else {
      iz += stepZ;
      if (iz < 0 || iz >= grid.nz)
        break;
      tMaxZ += tDeltaZ;
    }
  }
  return best;
}

// ---------------- 2D bed polygon ----------------

bool pointInPolygonXY(const std::vector<Vec3> &poly, double x, double y)
{
  bool inside = false;
  const std::size_t n = poly.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
    const double xi = poly[i].x, yi = poly[i].y;
    const double xj = poly[j].x, yj = poly[j].y;
    if (((yi > y) != (yj > y)) &&
        (x < (xj - xi) * (y - yi) / ((yj - yi) != 0.0 ? (yj - yi) : 1e-300) + xi))
      inside = !inside;
  }
  return inside;
}

double distancePointSegmentXY(double px, double py, double ax, double ay, double bx, double by)
{
  const double dx = bx - ax, dy = by - ay;
  const double length2 = dx * dx + dy * dy;
  double t = length2 > 1e-300 ? ((px - ax) * dx + (py - ay) * dy) / length2 : 0.0;
  t = std::max(0.0, std::min(1.0, t));
  const double cx = ax + t * dx, cy = ay + t * dy;
  return std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
}

double outsideDistanceXY(const std::vector<Vec3> &poly, double x, double y)
{
  double best = std::numeric_limits<double>::max();
  const std::size_t n = poly.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++)
    best = std::min(best, distancePointSegmentXY(x, y, poly[j].x, poly[j].y, poly[i].x, poly[i].y));
  return best;
}

// ---------------- role registry ----------------

enum class Role { OuterWall, InnerWall, SparseInfill, SolidInfill, TopSurface, InitialLayer, Bridge, Support };

const RoleFlow &roleFlow(const ConfigSnapshot &config, Role role)
{
  switch (role) {
  case Role::OuterWall: return config.outerWall;
  case Role::InnerWall: return config.innerWall;
  case Role::SparseInfill: return config.sparseInfill;
  case Role::SolidInfill: return config.solidInfill;
  case Role::TopSurface: return config.topSurface;
  case Role::InitialLayer: return config.initialLayer;
  case Role::Bridge: return config.bridge;
  case Role::Support: return config.support;
  }
  return config.outerWall;
}

const char* roleWidthKey(Role role)
{
  switch (role) {
  case Role::OuterWall: return "outer_wall_line_width";
  case Role::InnerWall: return "inner_wall_line_width";
  case Role::SparseInfill: return "sparse_infill_line_width";
  case Role::SolidInfill: return "internal_solid_infill_line_width";
  case Role::TopSurface: return "top_surface_line_width";
  case Role::InitialLayer: return "initial_layer_line_width";
  case Role::Bridge: return "bridge_line_width";
  case Role::Support: return "support_line_width";
  }
  return "line_width";
}

struct WidthRoleIter {
  std::vector<Role> roles;
  explicit WidthRoleIter(bool includeSupport, bool includeInitialLayer, bool includeBridge)
  {
    roles = {Role::OuterWall, Role::InnerWall, Role::SparseInfill, Role::SolidInfill, Role::TopSurface};
    if (includeInitialLayer)
      roles.push_back(Role::InitialLayer);
    if (includeBridge)
      roles.push_back(Role::Bridge);
    if (includeSupport)
      roles.push_back(Role::Support);
  }
};

bool roleAssessed(const ConfigSnapshot &config, Role role)
{
  // The support width only participates when supports are definitely on
  // (upstream gates it on has_support()/has_raft(), Print.cpp:2745).
  if (role == Role::Support)
    return config.enableSupport.value_or(false);
  return true;
}

// ---------------- config-level checks ----------------

void checkScalarPositive(std::optional<double> value, const char* id, const char* summary,
                         const char* metricKey, const char* label, std::vector<Finding> &out)
{
  if (!value)
    return;
  if (!isFinite(*value) || *value <= 0.0) {
    Finding f = makeFinding(id, Severity::Error, summary);
    pushMetric(f, metricKey, *value);
    f.detail = std::string(label) + "=" + fmt(*value, 6) +
               " mm is not a positive finite value; upstream Slic3r::validate rejects it (\"invalid value\").";
    out.push_back(std::move(f));
  }
}

void appendRoleUnresolved(std::string &text, const std::vector<Role> &roles, const char* reason = "not provided")
{
  for (Role role : roles) {
    if (!text.empty())
      text += "; ";
    text += std::string(roleWidthKey(role)) + " " + reason;
  }
}

} // namespace

// ---------------- config checks continued (need the helper above) ----------------

namespace {

void checkLayerHeightVersusNozzle(const ConfigSnapshot &config, bool layerHeightInvalidEmitted,
                                  std::vector<Finding> &out)
{
  const std::optional<double> nozzleMin = minOf(config.nozzleDiametersMm);
  const std::optional<double> nozzleMax = maxOf(config.nozzleDiametersMm);
  const bool hasLayer = config.layerHeightMm && isFinite(*config.layerHeightMm) && *config.layerHeightMm > 0.0;
  if (layerHeightInvalidEmitted)
    return; // the invalid-value finding already blocks; do not double-report

  if (!hasLayer) {
    Finding f = makeFinding(FindingId::layerHeightExceedsNozzle, Severity::Unknown,
                            "Layer height vs nozzle not assessable");
    f.detail = "layer_height is missing or invalid; provide layer_height and nozzle_diameter to assess "
               "the upstream rule \"Layer height cannot exceed nozzle diameter.\"";
    out.push_back(std::move(f));
    return;
  }
  if (!nozzleMin || !nozzleMax) {
    Finding f = makeFinding(FindingId::layerHeightExceedsNozzle, Severity::Unknown,
                            "Layer height vs nozzle not assessable");
    pushMetric(f, "layer_height_mm", *config.layerHeightMm);
    f.detail = "nozzle_diameter not provided; the upstream rule (Print::validate: layer_height > "
               "min(nozzle_diameter) refuses to slice) cannot be checked.";
    out.push_back(std::move(f));
    return;
  }
  if (*config.layerHeightMm > *nozzleMin + kEps) {
    Finding f = makeFinding(FindingId::layerHeightExceedsNozzle, Severity::Error,
                            "Layer height exceeds nozzle diameter");
    pushMetric(f, "layer_height_mm", *config.layerHeightMm);
    pushMetric(f, "nozzle_min_mm", *nozzleMin);
    pushMetric(f, "nozzle_max_mm", *nozzleMax);
    f.detail = "layer_height=" + mm(*config.layerHeightMm) + " exceeds the smallest nozzle_diameter=" +
               mm(*nozzleMin) + "; upstream Print::validate refuses to slice (\"Layer height cannot exceed "
               "nozzle diameter.\").";
    out.push_back(std::move(f));
  }
}

void checkMachineLayerLimits(const ConfigSnapshot &config, bool layerHeightInvalidEmitted,
                             std::vector<Finding> &out)
{
  if (layerHeightInvalidEmitted)
    return;
  const std::optional<double> lower = minOf(config.minLayerHeightsMm);
  const std::optional<double> upper = maxOf(config.maxLayerHeightsMm);
  if (!lower || !upper) {
    Finding f = makeFinding(FindingId::layerHeightOutsideMachineLimits, Severity::Unknown,
                            "Machine layer-height limits not assessable");
    f.detail = "min_layer_height / max_layer_height not provided; the machine-profile advisory "
               "(ConfigManipulation::check_layer_height) cannot be checked.";
    out.push_back(std::move(f));
    return;
  }
  if (!config.layerHeightMm || !isFinite(*config.layerHeightMm)) {
    Finding f = makeFinding(FindingId::layerHeightOutsideMachineLimits, Severity::Unknown,
                            "Machine layer-height limits not assessable");
    pushMetric(f, "machine_min_mm", *lower);
    pushMetric(f, "machine_max_mm", *upper);
    f.detail = "layer_height not provided; cannot compare against the machine limits "
               "(" + mm(*lower) + " .. " + mm(*upper) + ").";
    out.push_back(std::move(f));
    return;
  }
  // Upstream takes the outer limits across extruders: min element of the
  // minima, max element of the maxima (ConfigManipulation.cpp:286-295).
  const double layerHeight = *config.layerHeightMm;
  bool above = false;
  bool below = false;
  if (*upper > kEps && layerHeight > *upper + kEps)
    above = true;
  else if (*lower > kEps && layerHeight < *lower - kEps)
    below = true;
  if (!above && !below)
    return;
  Finding f = makeFinding(FindingId::layerHeightOutsideMachineLimits, Severity::Advice,
                          "Layer height outside machine limits");
  pushMetric(f, "layer_height_mm", layerHeight);
  pushMetric(f, "machine_min_mm", *lower);
  pushMetric(f, "machine_max_mm", *upper);
  f.detail = "layer_height=" + mm(layerHeight) + (above ? " is above max_layer_height=" : " is below min_layer_height=") +
             mm(above ? *upper : *lower) +
             "; upstream offers an adjustment because it \"may cause printing quality issues\" (advisory, "
             "machine-profile dependent).";
  out.push_back(std::move(f));
}

void checkWidthsBelowLayerHeight(const ConfigSnapshot &config, bool layerHeightInvalidEmitted,
                                 bool layerHeightValid, std::optional<double> layerHeight,
                                 const std::optional<double> &nozzleMin, std::vector<Finding> &out)
{
  if (layerHeightInvalidEmitted)
    return; // the invalid layer_height finding already blocks; do not double-report
  const WidthRoleIter iter(/*support*/ config.enableSupport.value_or(false), /*initial*/ false, /*bridge*/ false);
  std::vector<std::pair<const char*, double>> offenders; // resolved width per role
  std::vector<Role> unresolved;
  for (Role role : iter.roles) {
    if (!roleAssessed(config, role))
      continue;
    const RoleFlow &flow = roleFlow(config, role);
    if (!flow.lineWidth || !isFinite(flow.lineWidth->value) || flow.lineWidth->value < 0.0) {
      unresolved.push_back(role);
      continue;
    }
    const Width &w = *flow.lineWidth;
    if (w.value == 0.0)
      continue; // auto width is always accepted upstream
    if (w.percent && !nozzleMin) {
      unresolved.push_back(role);
      continue;
    }
    // Upstream resolves the too-small branch against the smallest nozzle
    // (Print.cpp validate_extrusion_width, basis min_nozzle_diameter).
    const double resolved = resolvedWidth(w, nozzleMin.value_or(0.0));
    if (layerHeightValid && resolved <= *layerHeight)
      offenders.emplace_back(roleWidthKey(role), resolved);
  }
  if (!offenders.empty()) {
    Finding f = makeFinding(FindingId::lineWidthBelowLayerHeight, Severity::Error,
                            "Line width not larger than layer height");
    std::string detail;
    for (const auto &offender : offenders) {
      if (!detail.empty())
        detail += "; ";
      detail += std::string(offender.first) + "=" + mm(offender.second) + " <= layer_height=" + mm(*layerHeight);
      pushMetric(f, offender.first, offender.second);
    }
    if (!unresolved.empty()) {
      detail += ". Not assessed: ";
      appendRoleUnresolved(detail, unresolved);
    }
    detail += ". Upstream Print::validate refuses to slice (\"Line width too small\").";
    f.detail = std::move(detail);
    pushMetric(f, "layer_height_mm", *layerHeight);
    out.push_back(std::move(f));
    return;
  }
  if (!layerHeightValid) {
    Finding f = makeFinding(FindingId::lineWidthBelowLayerHeight, Severity::Unknown,
                            "Line width vs layer height not assessable");
    f.detail = "layer_height is missing or invalid; the upstream rule \"Line width too small\" cannot be checked.";
    if (!unresolved.empty()) {
      f.detail += " Not provided: ";
      appendRoleUnresolved(f.detail, unresolved);
    }
    out.push_back(std::move(f));
    return;
  }
  if (!unresolved.empty()) {
    Finding f = makeFinding(FindingId::lineWidthBelowLayerHeight, Severity::Unknown,
                            "Line width vs layer height not assessable");
    f.detail = "Extrusion widths not provided: ";
    appendRoleUnresolved(f.detail, unresolved);
    out.push_back(std::move(f));
  }
}

void checkWidthsTooLarge(const ConfigSnapshot &config, const std::optional<double> &nozzleMax,
                         std::vector<Finding> &out)
{
  const WidthRoleIter iter(/*support*/ config.enableSupport.value_or(false), /*initial*/ true, /*bridge*/ false);
  std::vector<std::pair<const char*, double>> offenders;
  std::vector<Role> unresolved;
  for (Role role : iter.roles) {
    if (!roleAssessed(config, role))
      continue;
    const RoleFlow &flow = roleFlow(config, role);
    if (!flow.lineWidth || !isFinite(flow.lineWidth->value) || flow.lineWidth->value < 0.0 || !nozzleMax) {
      // The cap is defined against the largest nozzle even for absolute mm
      // widths, so nozzle_diameter participates for every width.
      unresolved.push_back(role);
      continue;
    }
    const Width &w = *flow.lineWidth;
    if (w.value == 0.0)
      continue;
    // Upstream resolves the too-large branch against the largest nozzle and
    // caps at MAX_LINE_WIDTH_MULTIPLIER * max nozzle
    // (PrintConfig.cpp Slic3r::validate "too large line width").
    const double resolved = resolvedWidth(w, *nozzleMax);
    if (resolved > kMaxLineWidthMultiplier * *nozzleMax)
      offenders.emplace_back(roleWidthKey(role), resolved);
  }
  if (!offenders.empty()) {
    Finding f = makeFinding(FindingId::lineWidthTooLarge, Severity::Error, "Line width too large");
    std::string detail;
    for (const auto &offender : offenders) {
      if (!detail.empty())
        detail += "; ";
      detail += std::string(offender.first) + "=" + mm(offender.second);
      pushMetric(f, offender.first, offender.second);
    }
    detail += " exceeds the upstream cap of 5x max nozzle_diameter=" + mm(*nozzleMax) +
              "; Slic3r::validate reports \"too large line width\".";
    if (!unresolved.empty()) {
      detail += " Not assessed: ";
      appendRoleUnresolved(detail, unresolved);
    }
    f.detail = std::move(detail);
    pushMetric(f, "nozzle_max_mm", *nozzleMax);
    pushMetric(f, "width_cap_mm", kMaxLineWidthMultiplier * *nozzleMax);
    out.push_back(std::move(f));
    return;
  }
  if (!unresolved.empty()) {
    Finding f = makeFinding(FindingId::lineWidthTooLarge, Severity::Unknown,
                            "Line width upper bound not assessable");
    f.detail = "The upstream cap (5x max nozzle_diameter) needs widths and nozzle_diameter: ";
    appendRoleUnresolved(f.detail, unresolved);
    out.push_back(std::move(f));
  }
}

void checkBridgeLineWidth(const ConfigSnapshot &config, bool layerHeightValid,
                          std::optional<double> layerHeight, const std::optional<double> &nozzleMin,
                          const std::optional<double> &nozzleMax, std::vector<Finding> &out)
{
  const RoleFlow &flow = config.bridge;
  const bool exemptThin =
      config.thickBridges.value_or(false) && config.thickInternalBridges.value_or(false);
  if (!flow.lineWidth || !isFinite(flow.lineWidth->value) || flow.lineWidth->value < 0.0) {
    Finding f = makeFinding(FindingId::bridgeLineWidthInvalid, Severity::Unknown,
                            "Bridge line width not assessable");
    f.detail = "bridge_line_width not provided; the upstream bridge width rules cannot be checked.";
    out.push_back(std::move(f));
    return;
  }
  const Width &w = *flow.lineWidth;
  if (w.value == 0.0)
    return; // auto
  if (w.percent && !nozzleMin) {
    Finding f = makeFinding(FindingId::bridgeLineWidthInvalid, Severity::Unknown,
                            "Bridge line width not assessable");
    f.detail = "bridge_line_width is a percentage but nozzle_diameter was not provided.";
    out.push_back(std::move(f));
    return;
  }
  const double resolvedMin = resolvedWidth(w, nozzleMin.value_or(0.0));
  const double resolvedMax = resolvedWidth(w, nozzleMax.value_or(0.0));
  const bool singleNozzle = nozzleMin && nozzleMax && *nozzleMax - *nozzleMin <= kEps;
  const bool exceedsEveryNozzle = nozzleMax && resolvedMax > *nozzleMax + kEps;
  // Upstream resolves the bridge width against the ASSIGNED extruder's nozzle
  // (Print.cpp:2759-2772), so with several distinct nozzles a percentage
  // width is only decidable when it violates every nozzle at once. Absolute
  // mm widths resolve the same against any nozzle (resolvedMin == resolvedMax).
  const bool tooThinSomeNozzle = layerHeightValid && !exemptThin && resolvedMin < *layerHeight - kEps;
  const bool tooThinEveryNozzle = layerHeightValid && !exemptThin && resolvedMax < *layerHeight - kEps;
  const bool decidable = singleNozzle || exceedsEveryNozzle;
  if (exceedsEveryNozzle || (singleNozzle && resolvedMin > *nozzleMin + kEps)) {
    Finding f = makeFinding(FindingId::bridgeLineWidthInvalid, Severity::Error,
                            "Bridge line width exceeds nozzle diameter");
    pushMetric(f, "bridge_width_mm", resolvedMin);
    pushMetric(f, "nozzle_min_mm", nozzleMin.value_or(0.0));
    pushMetric(f, "nozzle_max_mm", nozzleMax.value_or(0.0));
    f.detail = "bridge_line_width=" + mm(resolvedMin) + " exceeds the used nozzle_diameter=" +
               mm(singleNozzle ? *nozzleMin : *nozzleMax) +
               "; upstream refuses to slice (\"Bridge line width must not exceed nozzle diameter\").";
    out.push_back(std::move(f));
    return;
  }
  if (tooThinEveryNozzle || (singleNozzle && tooThinSomeNozzle)) {
    Finding f = makeFinding(FindingId::bridgeLineWidthInvalid, Severity::Error,
                            "Bridge line width below layer height");
    pushMetric(f, "bridge_width_mm", resolvedMin);
    pushMetric(f, "layer_height_mm", *layerHeight);
    f.detail = "bridge_line_width=" + mm(resolvedMin) + " < layer_height=" + mm(*layerHeight) +
               "; a bridge strand that thin is round instead of flat. Upstream refuses to slice unless "
               "thick_bridges and thick_internal_bridges are both enabled.";
    out.push_back(std::move(f));
    return;
  }
  if (!decidable || tooThinSomeNozzle) {
    Finding f = makeFinding(FindingId::bridgeLineWidthInvalid, Severity::Unknown,
                            "Bridge line width vs per-extruder nozzle not assessable");
    pushMetric(f, "bridge_width_mm", resolvedMin);
    f.detail = "bridge_line_width=" + mm(resolvedMin) + " lies between the smallest (" + mm(*nozzleMin) +
               ") and largest (" + mm(*nozzleMax) + ") nozzles" +
               (tooThinSomeNozzle ? ", and is thinner than layer_height=" + mm(*layerHeight) +
                                        " whenever it resolves against the smallest nozzle"
                                  : "") +
               "; the upstream rule applies per extruder, and the extruder assignment is not part of "
               "this snapshot.";
    out.push_back(std::move(f));
  }
}

void checkRoleVolumetricRates(const ConfigSnapshot &config, bool layerHeightInvalidEmitted,
                              std::vector<Finding> &out)
{
  if (layerHeightInvalidEmitted)
    return; // every rate estimate depends on layer height; skip to avoid double-reporting
  const std::optional<double> limit = minPositiveOf(config.filamentMaxVolumetricSpeeds);
  const std::optional<double> nozzleMax = maxOf(config.nozzleDiametersMm);
  const bool hasLimit = limit.has_value();
  struct RateRow {
    const char* key;
    double rate;
    double clampedSpeed;
  };
  std::vector<RateRow> rows;
  std::vector<Role> unresolved;
  for (int roleInt = static_cast<int>(Role::OuterWall); roleInt <= static_cast<int>(Role::Support); ++roleInt) {
    const Role role = static_cast<Role>(roleInt);
    if (!roleAssessed(config, role))
      continue;
    const RoleFlow &flow = roleFlow(config, role);
    if (!flow.lineWidth || flow.lineWidth->value <= 0.0 || !isFinite(flow.lineWidth->value) ||
        !flow.speedMmS || !isFinite(*flow.speedMmS) || *flow.speedMmS <= 0.0) {
      unresolved.push_back(role);
      continue;
    }
    // Height source: first layer uses initial_layer_print_height (falls back
    // to layer_height), every other role uses layer_height.
    double height = 0.0;
    if (role == Role::InitialLayer)
      height = config.initialLayerHeightMm.value_or(
          config.layerHeightMm.value_or(std::numeric_limits<double>::quiet_NaN()));
    else
      height = config.layerHeightMm.value_or(std::numeric_limits<double>::quiet_NaN());
    if (!isFinite(height) || height <= 0.0 || (flow.lineWidth->percent && !nozzleMax)) {
      unresolved.push_back(role);
      continue;
    }
    const double width = resolvedWidth(*flow.lineWidth, nozzleMax.value_or(0.0));
    // Flow::mm3_per_mm (Flow.cpp:226): rectangle with semicircular ends;
    // bridges extrude a round strand of the same width.
    const double areaMm2 =
        role == Role::Bridge ? width * width * 0.25 * 3.14159265358979323846
                             : height * (width - height * (1.0 - 0.25 * 3.14159265358979323846));
    if (areaMm2 <= 0.0) {
      unresolved.push_back(role);
      continue;
    }
    if (!hasLimit) {
      unresolved.push_back(role);
      continue;
    }
    // The upstream speed clamp uses the geometric flow without flow ratios
    // (GCode.cpp:766-777), so the estimate mirrors that exactly.
    const double rate = *flow.speedMmS * areaMm2;
    if (rate > *limit)
      rows.push_back({roleWidthKey(role), rate, *limit / areaMm2});
  }
  if (!rows.empty()) {
    Finding f = makeFinding(FindingId::roleRateExceedsMaxVolumetricSpeed, Severity::Advice,
                            "Extrusion rate above max volumetric speed");
    std::string detail;
    for (const RateRow &row : rows) {
      if (!detail.empty())
        detail += "; ";
      detail += std::string(row.key) + " deposits " + mm3s(row.rate) + " at the configured speed, above "
                "filament_max_volumetric_speed=" + mm3s(*limit) + " (upstream clamps to about " +
                fmt(row.clampedSpeed, 1) + " mm/s)";
      pushMetric(f, row.key, row.rate);
    }
    detail += ". Slower-than-configured regions change time estimates, not correctness.";
    if (!unresolved.empty()) {
      detail += " Not assessed: ";
      appendRoleUnresolved(detail, unresolved);
    }
    f.detail = std::move(detail);
    pushMetric(f, "max_volumetric_speed_mm3s", *limit);
    out.push_back(std::move(f));
    return;
  }
  if (!unresolved.empty()) {
    Finding f = makeFinding(FindingId::roleRateExceedsMaxVolumetricSpeed, Severity::Unknown,
                            "Volumetric rate not assessable");
    f.detail = "Volumetric rate needs line width, speed, layer height and filament_max_volumetric_speed. "
               "Not assessable: ";
    appendRoleUnresolved(f.detail, unresolved, "missing required inputs");
    out.push_back(std::move(f));
  }
}

void checkMaxVolumetricFloor(const ConfigSnapshot &config, std::vector<Finding> &out)
{
  if (!config.filamentMaxVolumetricSpeeds)
    return;
  std::optional<double> worst;
  for (double v : *config.filamentMaxVolumetricSpeeds)
    if (isFinite(v) && v < kVolumetricSpeedFloor && (!worst || v < *worst))
      worst = v;
  if (!worst)
    return;
  Finding f = makeFinding(FindingId::maxVolumetricSpeedBelowFloor, Severity::Advice,
                          "Max volumetric speed below upstream floor");
  pushMetric(f, "max_volumetric_speed_mm3s", *worst);
  f.detail = "filament_max_volumetric_speed=" + mm3s(*worst) + " is below 0.5 mm3/s; the upstream GUI resets "
             "such values to 0.5 (ConfigManipulation::check_filament_max_volumetric_speed).";
  out.push_back(std::move(f));
}

// ---------------- per-object geometry checks ----------------

struct AreaFaceRef {
  double area = 0.0;
  std::size_t index = 0;
  double slopeDeg = 90.0;
  Vec3 centroid = {0.0, 0.0, 0.0};
};

void checkOverhang(int objectIndex, const MeshAnalysis &mesh, const ConfigSnapshot &config,
                   const Thresholds &thresholds, std::vector<Finding> &out)
{
  double threshold = thresholds.autoSupportThresholdDeg;
  bool thresholdFromConfig = false;
  if (config.supportThresholdAngleDeg && isFinite(*config.supportThresholdAngleDeg) &&
      *config.supportThresholdAngleDeg > 0.0) {
    threshold = std::min(89.0, *config.supportThresholdAngleDeg + 1.0); // inclusive upstream (+1)
    thresholdFromConfig = true;
  }
  std::vector<AreaFaceRef> offending;
  for (std::size_t i = 0; i < mesh.faces.size(); ++i) {
    const FaceInfo &face = mesh.faces[i];
    if (face.degenerate || face.normal.z >= -kNormalDownEps)
      continue;
    if (isContactFace(mesh, face, thresholds.bedContactBandMm))
      continue;
    if (face.slopeDeg < threshold - 1e-9)
      offending.push_back({face.area, i, face.slopeDeg, face.centroid});
  }
  if (offending.empty())
    return;
  orderFacesByAreaDesc(offending);
  double area = 0.0;
  double worstSlope = 90.0;
  for (const AreaFaceRef &ref : offending) {
    area += ref.area;
    worstSlope = std::min(worstSlope, ref.slopeDeg);
  }
  Severity severity = Severity::Advice;
  const char* summary = "Overhangs within printable slope";
  std::string supportClause;
  if (!config.enableSupport) {
    severity = Severity::Unknown;
    summary = "Overhangs present; support setting unknown";
    supportClause = "enable_support was not provided, so the finding cannot be classified.";
  } else if (!*config.enableSupport) {
    severity = Severity::Warning;
    summary = "Unsupported overhangs with supports disabled";
    supportClause = "supports are disabled; these faces will print as raw overhangs";
    if (config.spiralMode && *config.spiralMode)
      supportClause += " (spiral vase mode cannot carry supports at all)";
    supportClause += ".";
  } else if (config.supportOnBuildPlateOnly && *config.supportOnBuildPlateOnly) {
    severity = Severity::Warning;
    summary = "Interior overhangs beyond build-plate-only supports";
    supportClause = "support_on_build_plate_only is on, and supports can only grow from the bed contact "
                    "area, so elevated overhangs stay unsupported.";
  } else {
    supportClause = "supports are enabled; verify the threshold covers these faces (tree supports treat "
                    "threshold 0 as 30 deg, Support/TreeSupport.cpp:769).";
  }
  Finding f = makeFinding(FindingId::unsupportedOverhang, severity, summary);
  pushMetric(f, "overhang_area_mm2", area);
  pushMetric(f, "assessed_area_mm2", mesh.totalArea);
  pushMetric(f, "overhang_faces", static_cast<double>(offending.size()));
  pushMetric(f, "worst_slope_deg", worstSlope);
  pushMetric(f, "threshold_deg", threshold);
  // Support context as data (0/1) so callers can classify without parsing the
  // prose detail.
  if (config.enableSupport) {
    pushMetric(f, "supports_enabled", *config.enableSupport ? 1.0 : 0.0);
    if (config.supportOnBuildPlateOnly)
      pushMetric(f, "support_on_build_plate_only", *config.supportOnBuildPlateOnly ? 1.0 : 0.0);
  }
  f.detail = std::to_string(offending.size()) + " downward face(s) totalling " + mm2(area) + " are flatter than " +
             deg_(threshold) + (thresholdFromConfig ? " (support_threshold_angle+1)" : " (auto threshold, assumed " +
                                                                         fmt(thresholds.autoSupportThresholdDeg, 0) + " deg)") +
             " from horizontal; " + supportClause;
  const std::size_t cap = thresholds.maxSamplePointsPerFinding;
  for (std::size_t i = 0; i < offending.size() && f.samplePoints.size() < cap; ++i)
    pushSample(f, cap, offending[i].centroid);
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkLongBridges(int objectIndex, const PreflightMesh &mesh, const MeshAnalysis &analysis,
                      const ConfigSnapshot &config, const Thresholds &thresholds, std::vector<Finding> &out)
{
  const double slopeLimit = thresholds.bridgeSlopeDeg;
  std::vector<std::size_t> candidates;
  for (std::size_t i = 0; i < analysis.faces.size(); ++i) {
    const FaceInfo &face = analysis.faces[i];
    if (face.degenerate || face.normal.z >= -kNormalDownEps)
      continue;
    if (isContactFace(analysis, face, thresholds.bedContactBandMm))
      continue;
    if (face.slopeDeg <= slopeLimit + 1e-9)
      candidates.push_back(i);
  }
  if (candidates.empty())
    return;
  // Union faces that share an undirected edge (ordered vertex pair key).
  std::vector<int> parent(candidates.size());
  for (std::size_t i = 0; i < parent.size(); ++i)
    parent[i] = static_cast<int>(i);
  auto find = [&parent](int x) {
    while (parent[x] != x) {
      parent[x] = parent[parent[x]]; // path halving
      x = parent[x];
    }
    return x;
  };
  auto unite = [&find, &parent](int a, int b) {
    a = find(a);
    b = find(b);
    if (a != b)
      parent[std::max(a, b)] = std::min(a, b);
  };
  std::map<std::pair<int32_t, int32_t>, std::size_t> edgeOwner;
  for (std::size_t listIndex = 0; listIndex < candidates.size(); ++listIndex) {
    const std::size_t faceIndex = candidates[listIndex];
    for (int k = 0; k < 3; ++k) {
      const int32_t va = mesh.triangles[3 * faceIndex + k];
      const int32_t vb = mesh.triangles[3 * faceIndex + (k + 1) % 3];
      const auto key = std::make_pair(std::min(va, vb), std::max(va, vb));
      auto it = edgeOwner.find(key);
      if (it == edgeOwner.end())
        edgeOwner.emplace(key, listIndex);
      else
        unite(static_cast<int>(it->second), static_cast<int>(listIndex));
    }
  }
  struct Cluster {
    bool initialized = false;
    double area = 0.0;
    double span = 0.0;
    double areaWeightedX = 0.0;
    double areaWeightedY = 0.0;
    double areaWeightedZ = 0.0;
    std::size_t faces = 0;
    std::size_t minFaceIndex = 0;
    Vec3 lo = {0.0, 0.0, 0.0};
    Vec3 hi = {0.0, 0.0, 0.0};
    Vec3 centroid = {0.0, 0.0, 0.0};
  };
  std::map<int, Cluster> clusters;
  for (std::size_t listIndex = 0; listIndex < candidates.size(); ++listIndex) {
    const std::size_t faceIndex = candidates[listIndex];
    const FaceInfo &face = analysis.faces[faceIndex];
    Cluster &cluster = clusters[find(static_cast<int>(listIndex))];
    if (!cluster.initialized) {
      cluster.initialized = true;
      cluster.minFaceIndex = faceIndex;
      cluster.lo = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
                    std::numeric_limits<double>::max()};
      cluster.hi = {-std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                    -std::numeric_limits<double>::max()};
    }
    cluster.minFaceIndex = std::min(cluster.minFaceIndex, faceIndex);
    cluster.area += face.area;
    cluster.areaWeightedX += face.centroid.x * face.area;
    cluster.areaWeightedY += face.centroid.y * face.area;
    cluster.areaWeightedZ += face.centroid.z * face.area;
    cluster.faces += 1;
    for (int k = 0; k < 3; ++k) {
      const Vec3 &v = mesh.vertices[static_cast<std::size_t>(mesh.triangles[3 * faceIndex + k])];
      cluster.lo.x = std::min(cluster.lo.x, v.x);
      cluster.lo.y = std::min(cluster.lo.y, v.y);
      cluster.lo.z = std::min(cluster.lo.z, v.z);
      cluster.hi.x = std::max(cluster.hi.x, v.x);
      cluster.hi.y = std::max(cluster.hi.y, v.y);
      cluster.hi.z = std::max(cluster.hi.z, v.z);
    }
  }
  std::vector<Cluster> longs;
  for (auto &entry : clusters) {
    Cluster &cluster = entry.second;
    if (cluster.faces == 0)
      continue;
    const double spanX = cluster.hi.x - cluster.lo.x;
    const double spanY = cluster.hi.y - cluster.lo.y;
    cluster.span = std::max(spanX, spanY);
    if (cluster.span > thresholds.bridgeSpanMm + 1e-9) {
      cluster.centroid = {cluster.areaWeightedX / cluster.area, cluster.areaWeightedY / cluster.area,
                          cluster.areaWeightedZ / cluster.area};
      longs.push_back(cluster);
    }
  }
  if (longs.empty())
    return;
  std::sort(longs.begin(), longs.end(), [](const Cluster &lhs, const Cluster &rhs) {
    if (lhs.span != rhs.span)
      return lhs.span > rhs.span;
    return lhs.minFaceIndex < rhs.minFaceIndex;
  });
  if (longs.size() > thresholds.maxBridgeClusters)
    longs.resize(thresholds.maxBridgeClusters);
  double largestSpan = longs.front().span;
  const bool severe = largestSpan > 2.0 * thresholds.bridgeSpanMm;
  Finding f = makeFinding(FindingId::longBridge, severe ? Severity::Warning : Severity::Advice,
                          severe ? "Long unsupported bridge" : "Unsupported bridge span");
  std::string detail;
  for (const Cluster &cluster : longs) {
    if (!detail.empty())
      detail += "; ";
    detail += "span " + mm(cluster.span) + ", area " + mm2(cluster.area) + ", " + std::to_string(cluster.faces) +
              " faces at z=" + mm(cluster.centroid.z);
  }
  std::string supportClause;
  if (config.enableSupport && *config.enableSupport)
    supportClause = " supports are enabled, but bridge_no_support may exclude bridges from support.";
  else if (config.enableSupport && !*config.enableSupport)
    supportClause = " supports are disabled.";
  else
    supportClause = " support setting not provided.";
  f.detail = "Near-horizontal underside region(s) exceeding " + mm(thresholds.bridgeSpanMm) +
             " of unsupported span (mesh heuristic, bed contact excluded): " + detail + "." + supportClause;
  pushMetric(f, "cluster_count", static_cast<double>(longs.size()));
  pushMetric(f, "largest_span_mm", largestSpan);
  pushMetric(f, "largest_area_mm2", longs.front().area);
  pushMetric(f, "largest_face_count", static_cast<double>(longs.front().faces));
  pushMetric(f, "span_threshold_mm", thresholds.bridgeSpanMm);
  const std::size_t cap = thresholds.maxSamplePointsPerFinding;
  for (const Cluster &cluster : longs) pushSample(f, cap, cluster.centroid);
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkThinWalls(int objectIndex, const PreflightMesh &mesh, const MeshAnalysis &analysis,
                    const ConfigSnapshot &config, const Thresholds &thresholds, std::vector<Finding> &out)
{
  // Reference width: outer wall, falling back to inner wall, both resolved
  // against the largest nozzle for percentages.
  std::optional<double> reference;
  const std::optional<double> nozzleMax = maxOf(config.nozzleDiametersMm);
  for (Role role : {Role::OuterWall, Role::InnerWall}) {
    const RoleFlow &flow = roleFlow(config, role);
    if (flow.lineWidth && flow.lineWidth->value > 0.0 && isFinite(flow.lineWidth->value)) {
      if (!flow.lineWidth->percent || nozzleMax) {
        reference = resolvedWidth(*flow.lineWidth, nozzleMax.value_or(0.0));
        break;
      }
    }
  }
  if (!reference) {
    Finding f = makeFinding(FindingId::thinWall, Severity::Unknown, "Thin-wall check not assessable");
    f.detail = "outer_wall_line_width (or inner_wall_line_width) not provided; thin-wall detection needs a "
               "reference extrusion width.";
    f.objectIndex = objectIndex;
    out.push_back(std::move(f));
    return;
  }
  const double thinLimit = thresholds.thinWallWidthFactor * *reference;
  const std::size_t faceCount = analysis.faces.size();
  std::vector<std::size_t> probeFaces;
  if (faceCount > 0 && thresholds.maxThicknessProbes > 0) {
    const std::size_t stride = (faceCount + thresholds.maxThicknessProbes - 1) / thresholds.maxThicknessProbes;
    for (std::size_t i = 0; i < faceCount && probeFaces.size() < thresholds.maxThicknessProbes; i += stride)
      probeFaces.push_back(i);
  }
  if (probeFaces.empty())
    return;
  const TriGrid grid = buildGrid(mesh, analysis);
  std::optional<double> best;
  Vec3 bestPoint {0.0, 0.0, 0.0};
  std::size_t used = 0;
  std::size_t misses = 0;
  for (std::size_t faceIndex : probeFaces) {
    const FaceInfo &face = analysis.faces[faceIndex];
    if (face.degenerate)
      continue;
    ++used;
    const Vec3 inward = {-face.normal.x, -face.normal.y, -face.normal.z};
    const std::optional<double> t =
        probeThickness(face.centroid, inward, grid, mesh, static_cast<int32_t>(faceIndex));
    if (!t) {
      ++misses;
      continue;
    }
    if (!best || *t < *best) {
      best = t;
      bestPoint = {face.centroid.x + inward.x * *t, face.centroid.y + inward.y * *t,
                   face.centroid.z + inward.z * *t};
    }
  }
  if (!best) {
    Finding f = makeFinding(FindingId::thinWall, Severity::Unknown, "Thin-wall check not assessable");
    pushMetric(f, "probes_missed", static_cast<double>(misses));
    f.detail = "None of " + std::to_string(used) +
               " inward probes hit an opposite surface; the mesh may not be watertight, so wall thickness "
               "cannot be measured.";
    f.objectIndex = objectIndex;
    out.push_back(std::move(f));
    return;
  }
  if (*best >= thinLimit - 1e-12)
    return;
  Finding f = makeFinding(FindingId::thinWall, Severity::Warning, "Thin wall detected");
  pushMetric(f, "min_thickness_mm", *best);
  pushMetric(f, "reference_width_mm", *reference);
  pushMetric(f, "thin_limit_mm", thinLimit);
  pushMetric(f, "probes_used", static_cast<double>(used));
  pushMetric(f, "probes_missed", static_cast<double>(misses));
  f.detail = "Smallest sampled wall thickness " + mm(*best) + " at (" + fmt(bestPoint.x, 2) + ", " +
             fmt(bestPoint.y, 2) + ", " + fmt(bestPoint.z, 2) + ") is below " +
             fmt(thresholds.thinWallWidthFactor, 1) + "x reference width " + mm(*reference) + " = " + mm(thinLimit) +
             "; such regions only carry a partial extrusion line.";
  const std::size_t cap = thresholds.maxSamplePointsPerFinding;
  pushSample(f, cap, bestPoint);
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

bool hasBedAdhesionMitigation(const ConfigSnapshot &config)
{
  return (config.brimWidthMm && isFinite(*config.brimWidthMm) && *config.brimWidthMm > kEps) ||
         (config.raftLayers && *config.raftLayers > 0);
}

void checkFootprint(int objectIndex, const MeshAnalysis &mesh, const ConfigSnapshot &config,
                    const Thresholds &thresholds, std::vector<Finding> &out)
{
  if (mesh.contactAreaXY >= thresholds.footprintAreaMm2 - 1e-9)
    return;
  const bool mitigated = hasBedAdhesionMitigation(config);
  Finding f = makeFinding(FindingId::footprintSmall,
                          mitigated ? Severity::Advice : Severity::Warning,
                          mitigated ? "Small bed contact (mitigated by brim/raft)" : "Small bed contact area");
  pushMetric(f, "contact_area_mm2", mesh.contactAreaXY);
  pushMetric(f, "threshold_mm2", thresholds.footprintAreaMm2);
  std::string mitigation;
  if (config.brimWidthMm && isFinite(*config.brimWidthMm) && *config.brimWidthMm > kEps)
    mitigation = " brim_width=" + mm(*config.brimWidthMm) + " widens the first layer footprint.";
  if (config.raftLayers && *config.raftLayers > 0)
    mitigation += " raft_layers=" + std::to_string(*config.raftLayers) + " provides a printed base.";
  f.detail = mesh.contactAreaXY <= 0.0
      ? std::string("No downward face rests inside the bed band (point or edge contact only); first-layer "
                    "adhesion is at risk.") + mitigation
      : "Bed contact area " + mm2(mesh.contactAreaXY) + " is below " + mm2(thresholds.footprintAreaMm2) +
            "; first-layer adhesion is at risk." + mitigation;
  const std::size_t cap = thresholds.maxSamplePointsPerFinding;
  std::vector<AreaFaceRef> refs;
  for (std::size_t faceIndex : mesh.contactFaces)
    refs.push_back({mesh.faces[faceIndex].area, faceIndex, mesh.faces[faceIndex].slopeDeg,
                    mesh.faces[faceIndex].centroid});
  orderFacesByAreaDesc(refs);
  for (const AreaFaceRef &ref : refs) pushSample(f, cap, ref.centroid);
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkTipOver(int objectIndex, const MeshAnalysis &mesh, const ConfigSnapshot &config,
                  const Thresholds &thresholds, std::vector<Finding> &out)
{
  const double height = mesh.zMax - mesh.zMin;
  const double extentX = mesh.hi.x - mesh.lo.x;
  const double extentY = mesh.hi.y - mesh.lo.y;
  const double minExtent = std::min(extentX, extentY);
  if (minExtent <= kEps)
    return;
  const double ratio = height / minExtent;
  if (ratio <= thresholds.tipOverRatio + 1e-9)
    return;
  const bool mitigated = hasBedAdhesionMitigation(config);
  Finding f = makeFinding(FindingId::tipOverRisk, Severity::Advice,
                          mitigated ? "Tall object with small footprint (brim/raft present)" : "Tall object with small footprint");
  pushMetric(f, "height_mm", height);
  pushMetric(f, "footprint_min_mm", minExtent);
  pushMetric(f, "ratio", ratio);
  pushMetric(f, "ratio_threshold", thresholds.tipOverRatio);
  std::string mitigation;
  if (config.brimWidthMm && isFinite(*config.brimWidthMm) && *config.brimWidthMm > kEps)
    mitigation = " brim_width=" + mm(*config.brimWidthMm) + " widens the base.";
  if (config.raftLayers && *config.raftLayers > 0)
    mitigation += " raft_layers=" + std::to_string(*config.raftLayers) + " anchors the base.";
  f.detail = "Height " + mm(height) + " vs smallest footprint extent " + mm(minExtent) + " gives a ratio of " +
             fmt(ratio, 1) + " (threshold " + fmt(thresholds.tipOverRatio, 0) + "); tall narrow parts detach or "
             "wobble more easily." + mitigation;
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkPrintableHeight(int objectIndex, const MeshAnalysis &mesh, double printableHeight,
                          std::vector<Finding> &out)
{
  if (mesh.zMax <= printableHeight + 1e-6)
    return;
  Finding f = makeFinding(FindingId::exceedsPrintableHeight, Severity::Error,
                          "Object exceeds maximum build volume height");
  pushMetric(f, "object_top_mm", mesh.zMax);
  pushMetric(f, "printable_height_mm", printableHeight);
  f.detail = "Object top z=" + mm(mesh.zMax) + " exceeds printable_height=" + mm(printableHeight) +
             "; upstream Print::validate refuses to slice (\"The object ... exceeds the maximum build volume "
             "height.\").";
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkPrintableArea(int objectIndex, const PreflightMesh &mesh,
                        const std::vector<Vec3> &polygon, const Thresholds &thresholds,
                        std::vector<Finding> &out)
{
  std::size_t sampled = 0;
  std::size_t outside = 0;
  double maxOutside = 0.0;
  Vec3 worstPoint {0.0, 0.0, 0.0};
  const std::size_t vertexCount = mesh.vertices.size();
  const std::size_t stride = std::max<std::size_t>(1, (vertexCount + 63) / 64);
  for (std::size_t i = 0; i < vertexCount && sampled < 64; i += stride) {
    const Vec3 &v = mesh.vertices[i];
    ++sampled;
    if (pointInPolygonXY(polygon, v.x, v.y))
      continue;
    ++outside;
    const double distance = outsideDistanceXY(polygon, v.x, v.y);
    if (distance > maxOutside) {
      maxOutside = distance;
      worstPoint = v;
    }
  }
  if (outside == 0)
    return;
  Finding f = makeFinding(FindingId::outsidePrintableArea, Severity::Warning,
                          "Object extends beyond the printable area");
  pushMetric(f, "outside_samples", static_cast<double>(outside));
  pushMetric(f, "sampled_vertices", static_cast<double>(sampled));
  pushMetric(f, "max_outside_mm", maxOutside);
  f.detail = std::to_string(outside) + " of " + std::to_string(sampled) +
             " sampled vertices lie outside the printable area polygon (worst " + mm(maxOutside) + " past the "
             "boundary near x=" + fmt(worstPoint.x, 2) + ", y=" + fmt(worstPoint.y, 2) +
             "); arrange or move the object back onto the plate.";
  const std::size_t cap = thresholds.maxSamplePointsPerFinding;
  pushSample(f, cap, worstPoint);
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkMeshIntegrity(int objectIndex, const MeshAnalysis &mesh, std::vector<Finding> &out)
{
  Finding f = makeFinding(FindingId::invalidMesh, Severity::Unknown, "Mesh not assessable");
  f.detail = "The provided mesh is not usable for geometric evidence (" + mesh.problem + "); all geometry "
             "checks for this object are unknown.";
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

void checkDegenerateFaces(int objectIndex, const MeshAnalysis &mesh, std::vector<Finding> &out)
{
  Finding f = makeFinding(FindingId::invalidMesh, Severity::Advice, "Degenerate faces excluded from evidence");
  pushMetric(f, "degenerate_faces", static_cast<double>(mesh.degenerateFaces));
  pushMetric(f, "total_faces", static_cast<double>(mesh.faces.size()));
  f.detail = std::to_string(mesh.degenerateFaces) + " of " + std::to_string(mesh.faces.size()) +
             " faces are degenerate (near-zero area) and are excluded from every geometric metric.";
  f.objectIndex = objectIndex;
  out.push_back(std::move(f));
}

} // namespace

// ---------------- report assembly ----------------

bool Finding::operator==(const Finding &other) const
{
  if (std::strcmp(id, other.id) != 0 || severity != other.severity || summary != other.summary ||
      detail != other.detail || objectIndex != other.objectIndex ||
      metrics.size() != other.metrics.size() || samplePoints.size() != other.samplePoints.size())
    return false;
  for (std::size_t i = 0; i < metrics.size(); ++i) {
    if (std::strcmp(metrics[i].first, other.metrics[i].first) != 0 || metrics[i].second != other.metrics[i].second)
      return false;
  }
  for (std::size_t i = 0; i < samplePoints.size(); ++i) {
    if (samplePoints[i].x != other.samplePoints[i].x || samplePoints[i].y != other.samplePoints[i].y ||
        samplePoints[i].z != other.samplePoints[i].z)
      return false;
  }
  return true;
}

bool Report::operator==(const Report &other) const
{
  return hasBlocking == other.hasBlocking && findings == other.findings;
}

Report run(const std::vector<PreflightObject> &objects, const ConfigSnapshot &config,
           const Thresholds &thresholds)
{
  Report report;
  std::vector<Finding> &out = report.findings;

  // An empty plate is silently fine: upstream Print::validate returns an empty
  // exception before any config check runs ("if (m_objects.empty()) return
  // {std::string()}", Print.cpp:2081-2083), so an empty snapshot must not
  // surface config-Unknown findings either.
  if (objects.empty())
    return report;

  // 1-2: hard positive values (Slic3r::validate, PrintConfig.cpp:12446/12455).
  const bool layerProvided = config.layerHeightMm.has_value();
  const bool layerInvalid =
      layerProvided && (!isFinite(*config.layerHeightMm) || *config.layerHeightMm <= 0.0);
  checkScalarPositive(config.layerHeightMm, FindingId::layerHeightInvalid, "Layer height invalid",
                      "layer_height_mm", "layer_height", out);
  checkScalarPositive(config.initialLayerHeightMm, FindingId::initialLayerHeightInvalid,
                      "Initial layer height invalid", "initial_layer_height_mm", "initial_layer_print_height", out);

  // 3-4: nozzle / filament diameter bounds.
  if (config.nozzleDiametersMm) {
    std::optional<double> worst;
    bool nonFinite = false;
    for (double v : *config.nozzleDiametersMm) {
      if (!isFinite(v))
        nonFinite = true;
      else if (!worst || v < *worst)
        worst = v;
    }
    if (nonFinite || (worst && *worst < kNozzleMin)) {
      Finding f = makeFinding(FindingId::nozzleDiameterInvalid, Severity::Error, "Nozzle diameter invalid");
      pushMetric(f, "nozzle_min_mm", worst.value_or(0.0));
      f.detail = "nozzle_diameter=" + mm(worst.value_or(0.0)) +
                 " is below the upstream floor of 0.005 mm (or non-finite); Slic3r::validate reports "
                 "\"invalid value\".";
      out.push_back(std::move(f));
    }
  }
  if (config.filamentDiametersMm) {
    std::optional<double> worst;
    bool nonFinite = false;
    for (double v : *config.filamentDiametersMm) {
      if (!isFinite(v))
        nonFinite = true;
      else if (!worst || v < *worst)
        worst = v;
    }
    if (nonFinite || (worst && *worst < kFilamentDiameterMin)) {
      Finding f = makeFinding(FindingId::filamentDiameterInvalid, Severity::Error,
                              "Filament diameter invalid");
      pushMetric(f, "filament_diameter_mm", worst.value_or(0.0));
      f.detail = "filament_diameter=" + mm(worst.value_or(0.0)) +
                 " is below the upstream floor of 1 mm (or non-finite); Slic3r::validate reports \"invalid value\".";
      out.push_back(std::move(f));
    }
  }

  // 5: filament flow ratio must be > 0 (Slic3r::validate + Print::validate).
  if (config.filamentFlowRatios) {
    for (std::size_t i = 0; i < config.filamentFlowRatios->size(); ++i) {
      const double ratio = (*config.filamentFlowRatios)[i];
      if (!isFinite(ratio) || ratio <= 0.0) {
        Finding f = makeFinding(FindingId::filamentFlowRatioNonPositive, Severity::Error,
                                "Filament flow ratio not positive");
        pushMetric(f, "flow_ratio", ratio);
        pushMetric(f, "slot", static_cast<double>(i));
        f.detail = "filament_flow_ratio of used slot " + std::to_string(i + 1) + " is " + fmt(ratio, 6) +
                   "; upstream refuses to slice (\"The flow ratio of filament N must be greater than 0.\").";
        out.push_back(std::move(f));
        break; // one finding; the first offending slot carries the evidence
      }
    }
  }

  // 6-7: bridge flow ratios (Slic3r::validate "invalid value").
  auto checkBridgeFlow = [&](const std::optional<double> &value, const char* id, const char* summary,
                             const char* metricKey, const char* optionName) {
    if (!value)
      return;
    if (!isFinite(*value) || *value <= 0.0) {
      Finding f = makeFinding(id, Severity::Error, summary);
      pushMetric(f, metricKey, *value);
      f.detail = std::string(optionName) + "=" + fmt(*value, 6) +
                 " is not a positive finite value; upstream Slic3r::validate reports \"invalid value\".";
      out.push_back(std::move(f));
    }
  };
  checkBridgeFlow(config.bridgeFlowRatio, FindingId::bridgeFlowNonPositive, "Bridge flow ratio not positive",
                  "bridge_flow", "bridge_flow");
  checkBridgeFlow(config.internalBridgeFlowRatio, FindingId::internalBridgeFlowNonPositive,
                  "Internal bridge flow ratio not positive", "internal_bridge_flow", "internal_bridge_flow");

  // 8-14: cross-parameter and volumetric checks.
  const std::optional<double> nozzleMin = minOf(config.nozzleDiametersMm);
  const std::optional<double> nozzleMax = maxOf(config.nozzleDiametersMm);
  const bool layerHeightValid = layerProvided && !layerInvalid;
  checkLayerHeightVersusNozzle(config, layerInvalid, out);
  checkMachineLayerLimits(config, layerInvalid, out);
  checkWidthsBelowLayerHeight(config, layerInvalid, layerHeightValid,
                              layerHeightValid ? config.layerHeightMm : std::nullopt, nozzleMin, out);
  checkWidthsTooLarge(config, nozzleMax, out);
  checkBridgeLineWidth(config, layerHeightValid, layerHeightValid ? config.layerHeightMm : std::nullopt,
                       nozzleMin, nozzleMax, out);
  checkRoleVolumetricRates(config, layerInvalid, out);
  checkMaxVolumetricFloor(config, out);

  // 15: plate-level unknowns for missing build-volume inputs (the plate is
  // non-empty here; empty plates returned above).
  if (!config.printableHeightMm || !isFinite(*config.printableHeightMm)) {
    Finding f = makeFinding(FindingId::exceedsPrintableHeight, Severity::Unknown,
                            "Build height not assessable");
    f.detail = "printable_height was not provided; the upstream build-volume height rule cannot be checked.";
    out.push_back(std::move(f));
  }
  const bool polygonUsable = config.printableAreaPolygonMm && config.printableAreaPolygonMm->size() >= 3;
  if (!polygonUsable) {
    Finding f = makeFinding(FindingId::outsidePrintableArea, Severity::Unknown,
                            "Printable area not assessable");
    f.detail = "printable_area polygon not provided (needs at least 3 points); XY fit cannot be checked.";
    out.push_back(std::move(f));
  }

  // 16: per-object geometry checks, objects in input order, checks in a fixed
  // order per object.
  for (std::size_t objectIndex = 0; objectIndex < objects.size(); ++objectIndex) {
    const int index = static_cast<int>(objectIndex);
    const PreflightObject &object = objects[objectIndex];
    const MeshAnalysis analysis = analyzeMesh(object.mesh, thresholds.bedContactBandMm);
    if (!analysis.valid) {
      checkMeshIntegrity(index, analysis, out);
      continue;
    }
    if (analysis.degenerateFaces > 0)
      checkDegenerateFaces(index, analysis, out);
    if (config.printableHeightMm && isFinite(*config.printableHeightMm))
      checkPrintableHeight(index, analysis, *config.printableHeightMm, out);
    if (config.printableAreaPolygonMm && config.printableAreaPolygonMm->size() >= 3)
      checkPrintableArea(index, object.mesh, *config.printableAreaPolygonMm, thresholds, out);
    checkOverhang(index, analysis, config, thresholds, out);
    checkLongBridges(index, object.mesh, analysis, config, thresholds, out);
    checkThinWalls(index, object.mesh, analysis, config, thresholds, out);
    checkFootprint(index, analysis, config, thresholds, out);
    checkTipOver(index, analysis, config, thresholds, out);
  }

  report.hasBlocking = std::any_of(out.begin(), out.end(),
                                  [](const Finding &f) { return f.severity == Severity::Error; });
  return report;
}

} // namespace OWzx::SlicePreflight
