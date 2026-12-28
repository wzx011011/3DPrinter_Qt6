#include "core/services/VibeMeshRepair.h"
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/AABBTreeIndirect.hpp>
#include <Eigen/LU>
#include <QQuaternion>
#include <numeric>
#include <QCoreApplication>
#include <QHash>
#include <cmath>

namespace OWzx {
namespace {
using Slic3r::Vec3f;
using Slic3r::Vec3i32;

quint64 edge(int a, int b)
{
  return (quint64(std::min(a,b)) << 32) | quint32(std::max(a,b));
}

// Conforming red/green triangle subdivision. Only refine coarse picked
// faces. Their neighbours consume the same edge midpoints so that the
// untouched surface stays planar and no T-junctions are introduced.
bool refine(indexed_triangle_set &mesh, std::vector<int> &parent,
            std::vector<QVector3D> &screen, const std::vector<bool> &picked)
{
  const auto initial = parent.size();
  for (int level=0; level<8; ++level) {
    QHash<quint64,int> mids;
    for (size_t i=0; i<parent.size(); ++i) {
      if (!picked[parent[i]]) continue;
      const auto &f = mesh.indices[i];
      bool coarse = false;
      for (int j=0; j<3; ++j)
        coarse |= (screen[f[j]] - screen[f[(j+1)%3]]).toVector2D().lengthSquared() > 64;
      if (!coarse) continue;
      for (int j=0; j<3; ++j) {
        const int a = f[j], b = f[(j+1)%3];
        const auto key = edge(a,b);
        if (mids.contains(key)) continue;
        mids.insert(key, int(screen.size()));
        screen.push_back((screen[a]+screen[b])*.5f);
        const Vec3f mid = (mesh.vertices[a]+mesh.vertices[b])*.5f;
        mesh.vertices.push_back(mid);
      }
    }
    if (mids.isEmpty()) return true;
    if (parent.size()+2*mids.size() > initial+500000) return false;
    const auto count = parent.size();
    for (size_t i=0; i<count; ++i) {
      const Vec3i32 f = mesh.indices[i];
      int m[3], splits = 0;
      for (int j=0; j<3; ++j) {
        m[j] = mids.value(edge(f[j], f[(j+1)%3]), -1);
        splits += (m[j]>=0);
      }
      if (!splits) continue;
      const int id = parent[i];
      auto add = [&](int a, int b, int c) {
        mesh.indices.emplace_back(a,b,c);
        parent.push_back(id);
      };
      if (splits == 3) {
        mesh.indices[i] = Vec3i32(m[0],m[1],m[2]);
        for (int j=0; j<3; ++j) add(f[j], m[j], m[(j+2)%3]);
      } else {
        int j = 0;
        while (m[j] < 0 || m[(j+2)%3] >= 0) ++j;
        const int a=f[j], b=f[(j+1)%3], c=f[(j+2)%3], ab=m[j];
        mesh.indices[i] = Vec3i32(a,ab,c);
        if (splits == 1) add(ab,b,c);
        else {
          const int bc = m[(j+1)%3];
          add(ab,b,bc);
          add(ab,bc,c);
        }
      }
    }
  }
  return true;
}

// A preview pixel can cover many triangles on a high-resolution detail.
// Use the IDs for coarse refinement only. Test actual vertices toward the
// camera in each mesh's own frame, including subpixel sibling occluders.
void excludeHidden(const indexed_triangle_set &obstacle, const Eigen::Affine3d &fromLocal,
                   const indexed_triangle_set &mesh, const Slic3r::Vec3d &towardCamera,
                   std::vector<bool> &move)
{
  namespace Tree = Slic3r::AABBTreeIndirect;
  // On axis-aligned views a ray can start exactly on a slab edge.
  // Expand only the tree bounds to keep zero times infinity out of
  // the slab test. The ray still tests the original triangles.
  const auto tree = Tree::build_aabb_tree_over_indexed_triangle_set(obstacle.vertices, obstacle.indices, 1e-4f);
  const Slic3r::Vec3d ray = fromLocal.linear() * towardCamera;
  for (size_t i=0; i<move.size(); ++i) {
    if (!move[i]) continue;
    const Slic3r::Vec3d start = fromLocal * mesh.vertices[i].cast<double>() + ray * 1e-5;
    igl::Hit<float> hit;
    if (Tree::intersect_ray_first_hit(obstacle.vertices, obstacle.indices, tree, start, ray, hit))
      move[i] = false;
  }
}

// Two chamfer passes give a smooth zero-displacement boundary at every
// silhouette, including holes and occlusions. No blur across hidden faces.
std::vector<float> distanceField(const QImage &area)
{
  const int n = area.width();
  std::vector<float> d(n*n);
  for (int y=1; y<n-1; ++y)
    for (int x=1; x<n-1; ++x) {
      const int i = y*n+x;
      if (area.constScanLine(y)[x])
        d[i] = std::min({d[i-1]+1,d[i-n]+1,d[i-n-1]+1.4142f,d[i-n+1]+1.4142f});
    }
  for (int y=n-2; y>0; --y)
    for (int x=n-2; x>0; --x) {
      const int i = y*n+x;
      d[i] = std::min({d[i],d[i+1]+1,d[i+n]+1,d[i+n-1]+1.4142f,d[i+n+1]+1.4142f});
    }
  return d;
}
}

PartPreview sculptPart(const PartTarget &target, const SurfaceView &view, const SurfaceMask &mask,
                       int mode, double mm, const QString &name)
{
  auto reject = [] {
    PartPreview r;
    r.error = QCoreApplication::translate("VibeSculpt", "无法安全重塑，请扩大选区或减小幅度。");
    return r;
  };
  const int n=view.side;
  if (!target.selected.mesh || !target.selected.mesh->stats().manifold() ||
      n<=0 || n>46340 || mask.region.format()!=QImage::Format_Grayscale8 || view.faces.size()!=n*n || view.depth.size()!=n*n || mask.region.size()!=QSize(n,n) ||
      mode<0 || mode>6 || !(mode<5 ? mm>=.1 && mm<=10. : std::abs(mm)>=.1 && std::abs(mm)<=45.)) return reject();

  const auto &original = target.selected.mesh->its;
  const Eigen::Map<const Eigen::Matrix4d> transform(target.selected.matrix.data());
  QMatrix4x4 local;
  for (int i=0; i<4; ++i)
    for (int j=0; j<4; ++j) local(i,j) = float(transform(i,j));
  const auto matrix = view.projection * local;
  bool ok = false;
  const auto inverse = matrix.inverted(&ok);
  if (!ok) return reject();
  std::vector<bool> picked(original.indices.size());
  for (int i=0; i<n*n; ++i) {
    const int id = view.faces[i];
    if (id>=0 && size_t(id)<picked.size() && mask.region.constScanLine(i/n)[i%n])
      picked[id] = true;
  }
  auto field = distanceField(mask.region);
  const float radius = *std::max_element(field.begin(),field.end());
  if (radius < 4) return reject();

  try {
    if (!validEditSolid(*target.selected.mesh)) {
      PartPreview result;
      result.error = QCoreApplication::translate("VibeSculpt", "原部件存在自交，请先修复网格再重塑。");
      return result;
    }
  } catch (const std::exception &) {
    return reject();
  }
  indexed_triangle_set mesh = original;
  std::vector<int> parent(mesh.indices.size());
  std::iota(parent.begin(), parent.end(), 0);
  std::vector<QVector3D> screen;
  screen.reserve(mesh.vertices.size());
  for (const auto &v : mesh.vertices)
    screen.push_back(matrix.map(QVector3D(v.x(),v.y(),v.z())));
  if (!refine(mesh, parent, screen, picked)) return reject();

  // Interpolate from pixel centres so adjacent subpixel vertices do
  // not jump in steps of one pixel when the deformation falls off.
  std::vector<bool> move(screen.size());
  std::vector<float> weights(screen.size());
  const float pixelSize = 1.f / view.projection.row(0).toVector3D().length();
  for (size_t i=0; i<screen.size(); ++i) {
    const auto &p = screen[i];
    if (!(p.x()>=1 && p.y()>=1 && p.x()<n-1 && p.y()<n-1)) continue;
    const int x = int(p.x()-.5f), y = int(p.y()-.5f);
    const float dx = p.x()-.5f-x, dy = p.y()-.5f-y;
    const auto at = [&](int row) {
      return field[row*n+x]*(1-dx) + field[row*n+x+1]*dx;
    };
    const float d = at(y)*(1-dy) + at(y+1)*dy;
    if (d <= 1) continue;
    // Reject points behind the entire front-depth neighbourhood even
    // when an exact vertex ray grazes a seam between two occluders.
    float farthest = std::numeric_limits<float>::max();
    for (int dy=-1; dy<=1; ++dy)
      for (int dx=-1; dx<=1; ++dx) {
        const int pixel = (int(p.y())+dy)*n + int(p.x())+dx;
        if (view.faces[pixel] >= 0)
          farthest = std::min(farthest, view.depth[pixel]);
      }
    if (p.z() < farthest - 2*pixelSize) continue;
    const float u = (d-1)/(radius-1);
    weights[i] = u*u*(3-2*u);
    move[i] = true;
  }
  const auto eye = inverse.mapVector({0,0,1});
  const Slic3r::Vec3d ray = Slic3r::Vec3d(eye.x(),eye.y(),eye.z()).normalized();
  // Keep the silhouette and vertices shared with back faces fixed.
  for (const auto &f : mesh.indices) {
    if (!(move[f[0]] || move[f[1]] || move[f[2]])) continue;
    const auto &v = mesh.vertices;
    if ((v[f[1]]-v[f[0]]).cross(v[f[2]]-v[f[0]]).cast<double>().dot(ray) <= 0)
      for (int i : f) move[i] = false;
  }
  excludeHidden(mesh, Eigen::Affine3d::Identity(), mesh, ray, move);
  for (const auto &part : target.others) {
    if (!part.mesh) continue;
    const Eigen::Affine3d sibling(Eigen::Map<const Eigen::Matrix4d>(part.matrix.data()));
    if (std::abs(sibling.linear().determinant()) < 1e-12) return reject();
    excludeHidden(part.mesh->its, sibling.inverse()*Eigen::Affine3d(transform), mesh, ray, move);
  }

  QVector3D direction = mode<2 ? inverse.mapVector({0,0,1}) :
                         inverse.mapVector(mode==2 ? QVector3D(0,-1,0) : QVector3D(0,1,0));
  direction /= local.mapVector(direction).length();
  const Vec3f delta(direction.x(),direction.y(),direction.z());
  if (mode == 4) {
    // Jacobi smoothing along area-weighted normals. Tangential relaxation
    // would drift on flat, irregularly triangulated patches.
    struct Ring {
      Vec3f sum = Vec3f::Zero(), normal = Vec3f::Zero();
      int count = 0;
    };
    std::vector<Ring> rings(screen.size());
    bool changed = false;
    for (int pass=0; pass<mm; ++pass) {
      std::fill(rings.begin(), rings.end(), Ring{});
      const auto &v = mesh.vertices;
      for (const auto &f : mesh.indices) {
        if (!(move[f[0]] || move[f[1]] || move[f[2]])) continue;
        const Vec3f normal = (v[f[1]]-v[f[0]]).cross(v[f[2]]-v[f[0]]);
        for (int j=0; j<3; ++j) {
          auto &r = rings[f[j]];
          r.sum += v[f[(j+1)%3]] - v[f[j]];
          r.normal += normal;
          ++r.count;
        }
      }
      for (size_t i=0; i<rings.size(); ++i) {
        const auto &r = rings[i];
        if (!move[i] || !r.count) continue;
        const Vec3f normal = r.normal.normalized();
        const Vec3f step = normal * (.45f * weights[i] * float(std::min(1.,mm-pass))
                                    * normal.dot(r.sum) / r.count);
        const Vec3f next = v[i] + step;
        if (!next.allFinite()) return reject();
        changed |= next != v[i];
        mesh.vertices[i] = next;
      }
    }
    if (!changed) return reject();
  } else {
    // Rotate in object space so scaled and mirrored volume frames retain
    // the same apparent angle. The screen-space falloff pins the rim.
    QVector3D pivot, axis;
    QMatrix4x4 fromObject;
    if (mode>=5) {
      fromObject = local.inverted(&ok);
      if (!ok) return reject();
      axis = view.projection.row(mode==5 ? 2 : 0).toVector3D().normalized();
      if (axis.isNull()) return reject();
      double mass = 0;
      Eigen::Vector3d sum = Eigen::Vector3d::Zero();
      for (size_t i=0; i<move.size(); ++i) {
        if (!move[i]) continue;
        sum += mesh.vertices[i].cast<double>() * weights[i];
        mass += weights[i];
      }
      if (!(mass>0)) return reject();
      sum /= mass;
      pivot = local.map(QVector3D(sum.x(),sum.y(),sum.z()));
    }
    bool changed = false;
    for (size_t i=0; i<screen.size(); ++i) {
      if (!move[i]) continue;
      auto &v = mesh.vertices[i];
      const Vec3f before = v;
      if (mode<4) {
        v += delta * float((mode==1 ? -mm : mm)*weights[i]);
      } else {
        const auto rotation = QQuaternion::fromAxisAndAngle(axis, float(mm*weights[i]));
        const auto offset = local.map(QVector3D(v.x(),v.y(),v.z())) - pivot;
        const auto step = fromObject.mapVector(rotation.rotatedVector(offset) - offset);
        v += Vec3f(step.x(),step.y(),step.z());
      }
      if (!v.allFinite()) return reject();
      changed |= before != v;
    }
    if (!changed) return reject();
  }
  for (size_t i=0; i<mesh.indices.size(); ++i) {
    const auto &f = mesh.indices[i];
    if (!(move[f[0]] || move[f[1]] || move[f[2]])) continue;
    const auto normal = [](const auto &v, const auto &t) -> Vec3f {
      return (v[t[1]]-v[t[0]]).cross(v[t[2]]-v[t[0]]);
    };
    if (normal(mesh.vertices, f).dot(normal(original.vertices, original.indices[parent[i]])) <= 0)
      return reject();
  }
  try {
    auto candidate = std::make_shared<Slic3r::TriangleMesh>(std::move(mesh));
    if (!validEditSolid(*candidate)) return reject();
    return comparePart(target, candidate, name);
  } catch (const std::exception &) {
    return reject();
  }
}
}
