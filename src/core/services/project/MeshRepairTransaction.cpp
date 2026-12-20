#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Polygon_mesh_processing/measure.h>
#include <CGAL/Polygon_mesh_processing/orientation.h>
#include <CGAL/Polygon_mesh_processing/repair.h>
#include <CGAL/Polygon_mesh_processing/self_intersections.h>
#include <CGAL/Surface_mesh.h>

#include <libslic3r/MeshRepair.hpp>
#include <libslic3r/Model.hpp>

#include "core/services/project/MeshRepairTransaction.h"
#include "core/services/ProjectService.h"

#include <QSet>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace OWzx {
namespace {
using Mesh = Slic3r::TriangleMesh;
using MeshPtr = std::shared_ptr<const Mesh>;
using Volume = Slic3r::ModelVolume;
using Paint = Slic3r::TriangleSelector::TriangleSplittingData;
using Surface = CGAL::Surface_mesh<CGAL::Exact_predicates_inexact_constructions_kernel::Point_3>;
namespace PMP = CGAL::Polygon_mesh_processing;

// MeshRepair.cpp may deliberately leave widespread self-intersections
// and crossing shells to the slicer. Test the actual float output, even
// when the engine reports an unchanged mesh. Check every add_face: a
// conversion that silently drops non-manifold faces cannot certify a solid.
enum class Quality { Solid, Intersecting, Invalid };
Quality inspect(const Mesh &mesh)
{
  const auto &its = mesh.its;
  if (its.indices.size() < 4 || mesh.stats().open_edges != 0)
    return Quality::Invalid;
  Surface surface;
  surface.reserve(its.vertices.size(), its.indices.size() * 3 / 2, its.indices.size());
  for (const auto &v : its.vertices) {
    if (!v.allFinite())
      return Quality::Invalid;
    surface.add_vertex({v.x(), v.y(), v.z()});
  }
  using Vertex = Surface::Vertex_index;
  for (const auto &face : its.indices) {
    const Vertex a(face[0]), b(face[1]), c(face[2]);
    if (CGAL::collinear(surface.point(a), surface.point(b), surface.point(c))
        || surface.add_face(a, b, c) == Surface::null_face())
      return Quality::Invalid;
  }
  if (!CGAL::is_closed(surface))
    return Quality::Invalid;
  // The orientation predicate requires a halfedge at each vertex.
  if (PMP::remove_isolated_vertices(surface))
    surface.collect_garbage();
  if (PMP::does_self_intersect(surface))
    return Quality::Intersecting;
  const double volume = PMP::volume(surface);
  if (!std::isfinite(volume) || volume <= 0. || !PMP::does_bound_a_volume(surface))
    return Quality::Invalid;
  // Match repair_soup's flat-shell rejection on the single-shell fast path.
  if (mesh.stats().number_of_parts == 1
      && volume <= 1e-5 * mesh.stats().size.cast<double>().norm() * PMP::area(surface))
    return Quality::Invalid;
  return Quality::Solid;
}

struct Geometry {
  MeshPtr source, repaired, hull;
  bool checked = false;
};

constexpr int standardMasks = 4;
constexpr int maskCount = standardMasks + int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS);
Slic3r::FacetsAnnotation &mask(Volume &v, int i)
{
  switch (i) {
    case 0: return v.supported_facets;
    case 1: return v.seam_facets;
    case 2: return v.mmu_segmentation_facets;
    case 3: return v.fuzzy_skin_facets;
    default: return v.texture_displacement_facet(i - standardMasks);
  }
}

// IDs and annotation timestamps use non-atomic engine counters. Only
// allocate them during publication on the project thread.
struct GeometryId final : Slic3r::ObjectBase {
  GeometryId() = default;
  explicit GeometryId(const Volume &v) : ObjectBase(v.id()) {}
  void restore(Volume &v) const { v.ObjectBase::operator=(*this); }
};

struct Annotation {
  int slot;
  Paint before, after;
};

struct Target {
  int object, part;
  quint64 origin;
  std::shared_ptr<Geometry> geometry;
  GeometryId before;
  std::optional<GeometryId> after;
  MeshPtr oldHull;
  std::array<quint64, maskCount> timestamps;
  std::vector<Annotation> annotations;
  std::vector<Slic3r::Vec2f> uv;
  bool remap;
  Slic3r::ModelVolumeType type;
};

struct Host {
  std::vector<double> otherZ;
};

Volume *volumeAt(const ProjectService &project, int object, int part)
{
  auto *model = project.rawModel();
  if (!model || object < 0 || size_t(object) >= model->objects.size())
    return nullptr;
  auto *host = model->objects[size_t(object)];
  if (!host || part < 0 || size_t(part) >= host->volumes.size())
    return nullptr;
  return host->volumes[size_t(part)];
}

bool sameMesh(const MeshPtr &actual, const MeshPtr &expected)
{
  // Deleting then undoing a deletion may deserialize into a fresh allocation.
  return actual == expected || (actual && expected
      && actual->its.vertices == expected->its.vertices
      && actual->its.indices == expected->its.indices);
}

struct Cancelled {};
} // namespace

struct MeshRepairTransaction::State {
  std::vector<Target> targets;
  std::map<int, Host> hosts;
  QString error;
  int openEdges = 0;
  bool computed = false;
  bool published = false;
  bool applied = false;
  bool lostPaint = false;
};

MeshRepairTransaction::~MeshRepairTransaction() = default;

MeshRepairTransaction::MeshRepairTransaction(const ProjectService &project, const Targets &targets,
                                           bool keepPainting)
    : state_(std::make_unique<State>())
{
  auto &s = *state_;
  const std::set<QPair<int, int>> unique(targets.cbegin(), targets.cend());
  if (unique.empty() || project.loading()) {
    s.error = ProjectService::tr("Invalid repair target");
    return;
  }
  s.targets.reserve(unique.size());
  std::map<const Mesh *, std::shared_ptr<Geometry>> meshes;
  for (const auto &[obj, part] : unique) {
    auto *v = volumeAt(project, obj, part);
    if (!v || !v->mesh_ptr() || v->mesh().its.indices.empty()) {
      s.error = ProjectService::tr("Invalid repair target");
      return;
    }
    s.openEdges += v->mesh().stats().open_edges;
    auto &geometry = meshes[v->mesh_ptr().get()];
    if (!geometry)
      geometry = std::make_shared<Geometry>(Geometry{v->mesh_ptr(), {}, {}});
    Target target{obj, part, project.undoObjectId(obj), geometry, GeometryId(*v), {},
                  v->get_convex_hull_shared_ptr_if_ready(), {}, {}, {},
                  keepPainting && v->is_model_part(), v->type()};
    for (int i = 0; i < maskCount; ++i) {
      const auto &facet = mask(*v, i);
      target.timestamps[i] = facet.timestamp();
      if (!facet.empty())
        target.annotations.push_back({i, facet.get_data(), {}});
    }
    s.targets.push_back(std::move(target));
  }
}

int MeshRepairTransaction::openEdgesBefore() const { return state_->openEdges; }
bool MeshRepairTransaction::modified() const { return !state_->hosts.empty(); }
bool MeshRepairTransaction::paintingRemoved() const { return state_->lostPaint; }

void MeshRepairTransaction::compute()
{
  auto &s = *state_;
  if (!s.error.isEmpty() || s.computed || cancelled())
    return;
  const auto checkCancel = [this](int = 0) {
    if (cancelled())
      throw Cancelled{};
  };
  try {
    for (auto &target : s.targets) {
      checkCancel();
      auto &g = *target.geometry;
      if (!g.checked) {
        const auto &source = *g.source;
        for (const auto &f : source.its.indices) {
          if (f.minCoeff() < 0 || size_t(f.maxCoeff()) >= source.its.vertices.size()) {
            s.error = ProjectService::tr("Invalid repair target");
            return;
          }
        }
        // A certified single solid needs no mutable TriangleMesh copy.
        // Multi-shell input still needs the engine's winding-rule resolution.
        if (source.stats().number_of_parts != 1 || inspect(source) != Quality::Solid) {
          checkCancel();
          // ModelVolume::repair's actual engine, isolated from the live
          // volume. One mutable candidate per distinct mesh, never per copy
          // of the object, instance, annotation or undo snapshot.
          Mesh candidate = source;
          Slic3r::MeshRepairStats stats;
          std::string error;
          if (!Slic3r::repair_mesh(candidate, &stats, &error, checkCancel)) {
            if (error == "The mesh does not enclose any volume.")
              s.error = ProjectService::tr("The mesh does not enclose any volume.");
            else
              s.error = error.empty() ? ProjectService::tr("Repair failed") : QString::fromStdString(error);
            return;
          }
          checkCancel();
          const Quality quality = inspect(candidate);
          if (quality != Quality::Solid) {
            s.error = quality == Quality::Intersecting
                ? ProjectService::tr("The repaired mesh still has self-intersections.")
                : ProjectService::tr("The mesh does not enclose a valid solid.");
            return;
          }
          if (stats.modified) {
            g.hull = std::make_shared<const Mesh>(candidate.convex_hull_3d());
            g.repaired = std::make_shared<const Mesh>(std::move(candidate));
          }
        }
        g.checked = true;
      }
      if (!g.repaired)
        continue;
      s.hosts.try_emplace(target.object);
      // ModelVolume::restore_painting remaps only the four ordinary
      // masks. Topology-indexed texture masks and UVs have no remapper.
      for (auto &entry : target.annotations) {
        checkCancel();
        if (target.remap && entry.slot < standardMasks)
          entry.after = Slic3r::TriangleSelector::remap_painting(
              g.source->its, entry.before, g.repaired->its,
              Slic3r::Geometry::translation_transform(g.repaired->get_init_shift()), std::nullopt);
        s.lostPaint |= entry.after.bitstream.empty();
      }
    }
    s.computed = true;
  } catch (const Cancelled &) {
    return;
  } catch (const std::exception &e) {
    s.error = QString::fromUtf8(e.what());
  } catch (...) {
    s.error = ProjectService::tr("Repair failed");
  }
}

bool MeshRepairTransaction::exchange(ProjectService &project, QList<int> &plates, QString &error)
{
  auto &s = *state_;
  if (cancelled() || !s.computed) {
    error = s.error.isEmpty() ? ProjectService::tr("Repair failed") : s.error;
    return false;
  }
  const auto stale = [&error]() {
    error = ProjectService::tr("The repair target has changed.");
    return false;
  };
  if (project.loading())
    return stale();

  // Validate the entire binding and allocate all paint payloads before
  // changing even one mesh. An error must also leave redo history intact.
  struct Write {
    Target *target;
    Volume *volume;
    std::vector<Paint> paint;
  };
  std::vector<Write> writes;
  try {
    for (auto &t : s.targets) {
      auto *v = volumeAt(project, t.object, t.part);
      if (!v || project.undoObjectId(t.object) != t.origin || v->type() != t.type)
        return stale();
      if (!s.published) {
        if (v->id() != t.before.id() || v->mesh_ptr() != t.geometry->source)
          return stale();
        for (int i = 0; i < maskCount; ++i)
          if (mask(*v, i).timestamp() != t.timestamps[i])
            return stale();
      } else {
        if (!sameMesh(v->mesh_ptr(), s.applied ? t.geometry->repaired : t.geometry->source))
          return stale();
        // A restored volume may have a new engine ID. A sibling still
        // carrying the expected ID means the slot itself moved instead.
        const auto expected = s.applied ? t.after->id() : t.before.id();
        if (v->id() != expected) {
          for (const auto *other : project.rawModel()->objects[size_t(t.object)]->volumes)
            if (other && other->id() == expected)
              return stale();
        }
      }
      if (!t.geometry->repaired)
        continue;
      if (!s.published)
        t.after.emplace();
      Write w{&t, v, {}};
      w.paint.reserve(t.annotations.size());
      for (const auto &a : t.annotations)
        w.paint.push_back(s.applied ? a.before : a.after);
      writes.push_back(std::move(w));
    }

    QSet<int> affected;
    for (auto &[obj, host] : s.hosts) {
      const auto *object = project.rawModel()->objects[size_t(obj)];
      if (!s.published)
        host.otherZ.resize(object->instances.size());
      if (object->instances.size() != host.otherZ.size()
          || std::any_of(object->instances.begin(), object->instances.end(),
                         [](const auto *inst) { return !inst; }))
        return stale();
      for (int p : project.platesForObjectInstances(obj))
        affected.insert(p);
    }
    plates = affected.values();
    std::sort(plates.begin(), plates.end());
  } catch (const std::exception &e) {
    error = QString::fromUtf8(e.what());
    return false;
  }

  // set_mesh invalidates both cached hulls and the splittable flag. Keep
  // the original hull deferred if it had not been requested before repair.
  const auto replace = [](Write &w, bool repaired) {
    auto &t = *w.target;
    auto &mesh = repaired ? t.geometry->repaired : t.geometry->source;
    const auto &hull = repaired ? t.geometry->hull : t.oldHull;
    w.volume->set_mesh(mesh);
    if (hull)
      w.volume->set_convex_hull(hull);
  };
  size_t started = 0;
  try {
    for (auto &w : writes) {
      ++started;
      replace(w, !s.applied);
    }
  } catch (const std::exception &e) {
    while (started)
      replace(writes[--started], s.applied);
    error = QString::fromUtf8(e.what());
    return false;
  }

  for (auto &w : writes) {
    auto &t = *w.target;
    (s.applied ? t.before : *t.after).restore(*w.volume);
    for (size_t i = 0; i < t.annotations.size(); ++i)
      mask(*w.volume, t.annotations[i].slot).set_data(std::move(w.paint[i]));
    w.volume->texture_uv.swap(t.uv);
  }
  for (auto &[obj, host] : s.hosts) {
    auto *object = project.rawModel()->objects[size_t(obj)];
    object->invalidate_bounding_box();
    for (size_t i = 0; i < object->instances.size(); ++i) {
      auto *instance = object->instances[i];
      const double current = instance->get_offset(Slic3r::Z);
      if (s.published)
        instance->set_offset(Slic3r::Z, host.otherZ[i]);
      host.otherZ[i] = current;
    }
    if (!s.published && !object->instances.empty() && object->parts_count() > 0)
      object->ensure_on_bed();
  }
  if (!s.published) {
    // The no-op targets were needed for stale checks, not for history.
    s.targets.erase(std::remove_if(s.targets.begin(), s.targets.end(),
                                   [](const Target &t) { return !t.geometry->repaired; }),
                    s.targets.end());
  }
  s.applied = !s.applied;
  s.published = true;
  error.clear();
  return true;
}

} // namespace OWzx
