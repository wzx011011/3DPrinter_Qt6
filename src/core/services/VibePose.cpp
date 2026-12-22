#include "core/services/VibePose.h"
#include "core/services/VibePoseBend.h"
#include "core/services/VibeMeshRepair.h"

#include <libslic3r/AABBTreeIndirect.hpp>
#include <libslic3r/TextureDisplacement.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <Eigen/Geometry>
#include <Eigen/LU>
#include <QCoreApplication>
#include <QHash>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace OWzx {
namespace {
using Slic3r::Vec3d;
using Slic3r::TriangleMesh;
using Rotation = Eigen::Quaterniond;
using Transform = Slic3r::Transform3d;
namespace Tree = Slic3r::AABBTreeIndirect;

PartPreview reject(const QString &message)
{
  PartPreview result;
  result.error = message;
  return result;
}

PartPreview unclear()
{
  return reject(QCoreApplication::translate("VibePose", "请在同一条清晰可见的手臂上依次标出肩、肘和腕。"));
}

PartPreview unsafe()
{
  return reject(QCoreApplication::translate("VibePose", "姿态可能导致网格折叠、自交或部件冲突，请调整关节或目标位置。"));
}

bool inView(const QPointF &p)
{
  return p.x() >= 0 && p.x() < 1 && p.y() >= 0 && p.y() < 1;
}

struct Joint {
  Vec3d front, back;
  Vec3d center() const { return (front + back) * .5; }
};

struct Picker {
  const SurfaceView &view;
  const indexed_triangle_set &mesh;
  Tree::Tree<3,float> tree;
  Transform objectFromScreen, localFromScreen;
  double width;

  // Unproject the whole thickness. A depth buffer alone would put
  // pivots on the skin and leave the opposite side of the arm behind.
  std::optional<Joint> joint(const QPointF &point, bool distal = false) const
  {
    if (!inView(point)) return {};
    const double x = point.x()*view.side, y = point.y()*view.side;
    const int pixel = int(y)*view.side + int(x);
    if (view.faces[pixel] < 0 || size_t(view.faces[pixel]) >= mesh.indices.size()
        || !std::isfinite(view.depth[pixel])) return {};
    const double start = view.depth[pixel] + width;
    const Vec3d origin = localFromScreen * Vec3d(x,y,start);
    const Vec3d ray = -localFromScreen.linear().col(2);
    std::vector<igl::Hit<float>> hits;
    if (!Tree::intersect_ray_all_hits(mesh.vertices,mesh.indices,tree,origin,ray,hits)) return {};
    hits.erase(std::unique(hits.begin(),hits.end(),[&](const auto &a, const auto &b) {
      return std::abs(a.t-b.t) < width*1e-6;
    }),hits.end());
    // Only the free end can be distinguished independently by a closed
    // transverse section. Keep ambiguous pivots and grazing rays out.
    const double pixelSize = width/view.side;
    if (hits.size()<2 || hits.size()%2 || (!distal && hits.size()!=2)
        || std::abs(hits[0].t-width)>2*pixelSize
        || hits[1].t-hits[0].t < 2*pixelSize) return {};
    if (hits.size()>2) {
      const double thickness = hits[1].t-hits[0].t;
      if (hits[2].t-hits[1].t < std::max(2*pixelSize,.25*thickness)) return {};
      for (size_t i=0; i<hits.size(); ++i) {
        const auto &f = mesh.indices[hits[i].id];
        const auto &v = mesh.vertices;
        const Vec3d n = (v[f[1]]-v[f[0]]).cross(v[f[2]]-v[f[0]]).cast<double>();
        if (!((i%2 ? 1 : -1)*n.dot(ray)>0)) return {};
      }
    }
    return Joint{objectFromScreen*Vec3d(x,y,start-hits[0].t),
                 objectFromScreen*Vec3d(x,y,start-hits[1].t)};
  }
};

double smooth(double x)
{
  x = std::clamp(x,0.,1.);
  return x*x*(3-2*x);
}

struct Arm {
  Vec3d shoulder, elbow, wrist;
  Vec3d upper, lower, bisector;
  double a, b, cut = 0;
  Rotation swing, bend;
  std::array<Vec3d,4> samples;
  std::optional<PoseInternal::WristBend> sleeve;

  // The elbow lies on the intersection circle of the two bone spheres.
  // Keep the point closest to the old elbow. If it is on the circle's
  // axis there is no preferred bend plane, so do not guess one.
  bool solve(const Vec3d &goal)
  {
    const Vec3d reach = goal-shoulder;
    const double d = reach.norm();
    if (!(d > std::abs(a-b) && d <= a+b) || (goal-wrist).norm() < 1e-5*(a+b)) return false;
    const Vec3d axis = reach/d;
    const double along = (a*a-b*b+d*d)/(2*d);
    const double radius = std::sqrt(std::max(0.,a*a-along*along));
    const Vec3d pole = upper-upper.dot(axis)*axis;
    if (radius > 1e-6*a && pole.norm() < .01) return false;
    const Vec3d next = shoulder + along*axis + radius*pole.normalized();
    const Vec3d u = (next-shoulder)/a, v = (goal-next)/b;
    if (!next.allFinite() || u.dot(upper)<-.99 || u.dot(v)<-.98) return false;
    swing = Rotation::FromTwoVectors(upper,u);
    bend = Rotation::FromTwoVectors(lower,swing.conjugate()*v);
    return true;
  }

  double length() const { return std::min(a,b); }

  // A smooth angular blend about each joint keeps the forearm rigid at
  // the wrist and avoids the radial shrink of linear matrix blending.
  Vec3d skin(const Vec3d &p, Rotation &rotation) const
  {
    const double s = (p-shoulder).dot(upper);
    const double e = (p-elbow).dot(bisector);
    const double half = .43*length();
    const double shoulderWeight = e>=0 ? 1. : smooth((s-cut)/(.55*a-cut));
    const Rotation root = Rotation::Identity().slerp(shoulderWeight,swing);
    const Rotation relative = Rotation::Identity().slerp(smooth(.5+.5*e/half),bend);
    rotation = root*relative;
    // Do not rotate a growing lever arm about the shoulder. Doing so
    // bows the upper arm past the bone direction and back again. Rotate
    // the section about its own centre on the new bone instead.
    const Vec3d along = (s-cut)*upper;
    return shoulder + root*(elbow-shoulder + relative*(p-elbow) - along) + swing*along;
  }

  bool nearChain(const Vec3d &p) const
  {
    const Vec3d left = p-shoulder, right = p-elbow;
    if (sleeve) {
      const double r = 1.7*sleeve->radius();
      return right.dot(lower)>0 &&
             (right-std::clamp(right.dot(lower),0.,b)*lower).squaredNorm()<r*r;
    }
    const double r = .65*length();
    if ((left-std::clamp(left.dot(upper),0.,a)*upper).squaredNorm() < r*r
        || (right-std::clamp(right.dot(lower),0.,b)*lower).squaredNorm() < r*r)
      return true;
    // Allow rigid distal end-effectors (open hands, fingers, mechanical claws)
    // attached past the wrist while keeping the root contour single-loop.
    const double tip = std::clamp(right.dot(lower),b,b+1.85*b);
    const double rHand = .75*length();
    return right.dot(lower)>=b && (right-tip*lower).squaredNorm() < rHand*rHand;
  }
};

// Only refine near the chain. Upstream longest-edge bisection shares
// midpoints with adjacent faces and retains original vertex indices.
indexed_triangle_set refine(const indexed_triangle_set &mesh, const Transform &world,
                            const std::vector<Arm> &arms)
{
  std::vector<Eigen::AlignedBox3d> zones;
  double size = std::numeric_limits<double>::max();
  for (const auto &arm : arms) {
    Eigen::AlignedBox3d box;
    box.extend(arm.shoulder).extend(arm.elbow).extend(arm.wrist);
    const double margin = arm.sleeve ? 1.7*arm.sleeve->radius() : .5*arm.length();
    box.min().array() -= margin;
    box.max().array() += margin;
    zones.push_back(box);
    size = std::min(size,arm.sleeve ? arm.sleeve->radius()/16 : arm.length()/12);
  }
  const double edge = size / world.linear().colwise().norm().maxCoeff();
  std::vector<uint8_t> region(mesh.indices.size());
  bool coarse = false;
  for (size_t i=0; i<mesh.indices.size(); ++i) {
    const auto &f = mesh.indices[i];
    Eigen::AlignedBox3d box;
    bool large = false;
    for (int j=0; j<3; ++j) {
      const auto &p = mesh.vertices[f[j]];
      box.extend(world*p.cast<double>());
      large |= (p-mesh.vertices[f[(j+1)%3]]).squaredNorm() > edge*edge;
    }
    if (!large) continue;
    for (size_t j=0; j<zones.size(); ++j) {
      if (!zones[j].intersects(box)) continue;
      // The box around the chain also encloses unrelated body geometry.
      // Only distal faces drive bisection. Splitting tiny, stationary
      // slivers at the neck can collapse their midpoints at STL precision.
      const Arm &arm = arms[j];
      const bool distal = std::any_of(f.data(),f.data()+3,[&](int id) {
        const Vec3d p = world*mesh.vertices[id].cast<double>();
        if (arm.sleeve) return arm.nearChain(p) && arm.sleeve->weight(p)>0;
        return (p-arm.shoulder).dot(arm.upper) > .5*size;
      });
      if (distal) {
        region[i] = Slic3r::REFINE_PAINTED;
        coarse = true;
        break;
      }
    }
  }
  if (!coarse) return mesh;
  const int budget = int(mesh.indices.size())+500000;
  auto output = Slic3r::subdivide_mesh_adaptive(mesh,region,float(edge),budget);
  if (int(output.indices.size()) >= budget-1) return {};
  return output;
}

// Walk the distal connected component across both sides of the mesh.
// The plane must cut exactly one closed contour. A second attachment
// (e.g. a hand resting on the hip) must never pull the torso along.
bool branch(const indexed_triangle_set &mesh, const Transform &world,
            const Slic3r::VertexFaceIndex &faces, Arm &arm, std::vector<int> &members)
{
  std::array<int,4> seed{};
  std::array<double,4> distances;
  distances.fill(std::numeric_limits<double>::max());
  std::vector<double> height(mesh.vertices.size());
  for (size_t i=0; i<mesh.vertices.size(); ++i) {
    const Vec3d p = world*mesh.vertices[i].cast<double>();
    height[i] = arm.sleeve ? (p-arm.elbow).dot(arm.lower) : (p-arm.shoulder).dot(arm.upper);
    for (int j=0; j<4; ++j) {
      const double d = (p-arm.samples[j]).squaredNorm();
      if (d < distances[j]) {
        seed[j] = int(i);
        distances[j] = d;
      }
    }
  }
  std::vector<bool> seen(height.size());
  const auto component = [&](double threshold, int witnesses) {
    if (height[seed[0]] <= threshold) return false;
    std::fill(seen.begin(),seen.end(),false);
    members.assign(1,seed[0]);
    seen[seed[0]] = true;
    bool escaped = false;
    QHash<quint64,quint64> contour;
    for (size_t i=0; i<members.size() && !escaped; ++i) {
      const int vertex = members[i];
      if (!arm.nearChain(world*mesh.vertices[vertex].cast<double>())) {
        escaped = true;
        break;
      }
      for (const auto face : faces[vertex]) {
        const auto &f = mesh.indices[face];
        int first = -1;
        for (int id : f) {
          if (height[id] <= threshold) continue;
          if (first < 0) first = id;
          if (!seen[id]) {
            seen[id] = true;
            members.push_back(id);
          }
        }
        if (first != vertex) continue;
        quint64 entry = 0, exit = 0;
        for (int j=0; j<3; ++j) {
          const int a = f[j], b = f[(j+1)%3];
          if ((height[a]>threshold) == (height[b]>threshold)) continue;
          const quint64 key = (quint64(std::min(a,b))<<32) | quint32(std::max(a,b));
          (height[a]>threshold ? exit : entry) = key;
        }
        if (entry) contour.insert(entry,exit);
      }
    }
    if (escaped || contour.isEmpty() ||
        !std::all_of(seed.begin(),seed.begin()+witnesses,[&](int id){ return seen[id]; })) return false;
    const quint64 start = contour.constBegin().key();
    quint64 edge = start;
    do {
      edge = contour.take(edge);
    } while (edge && edge!=start);
    return edge==start && contour.isEmpty();
  };
  if (arm.sleeve) {
    // A fused upper arm has no distinct root contour. Require a free
    // forearm first, then independently check the connected support of
    // the bend. Both tests include the front and back of the same hand.
    bool free = false;
    for (int step=0; step<=5 && !free; ++step) free = component(step*arm.b/8,2);
    if (!free) return false;
    for (size_t i=0; i<mesh.vertices.size(); ++i) {
      const Vec3d p = world*mesh.vertices[i].cast<double>();
      height[i] = arm.sleeve->weight(p);
    }
    return component(0,2) && !seen[seed[2]] && !seen[seed[3]];
  }
  for (double offset : {0.,.08,.16,.24}) {
    // The armpit may be slightly distal to the marked shoulder.
    arm.cut = offset*arm.a;
    if (component(arm.cut,4)) return true;
  }
  return false;
}

// Compare the changed area vector to the original normal transported by
// the bones. A world-space normal test would reject a rigid 90 degree turn.
bool oriented(const indexed_triangle_set &mesh, const Transform &world,
              const std::vector<Slic3r::Vec3f> &before, const std::vector<int> &owner,
              const std::vector<Arm> &arms, Eigen::AlignedBox3d &changed,
              std::vector<uint8_t> &refineFaces, double &edge)
{
  const auto vector = [&](const auto &vertices, const auto &f) -> Vec3d {
    const Vec3d u = world.linear()*(vertices[f[1]]-vertices[f[0]]).template cast<double>();
    const Vec3d v = world.linear()*(vertices[f[2]]-vertices[f[0]]).template cast<double>();
    return u.cross(v);
  };
  for (const auto &f : mesh.indices) {
    const int id = std::max({owner[f[0]],owner[f[1]],owner[f[2]]});
    if (id<0) continue;
    for (int v : f) {
      if (owner[v]>=0 && owner[v]!=id) return false;
      // Include stationary endpoints of the triangles at the shoulder.
      changed.extend(world*before[v].cast<double>());
      changed.extend(world*mesh.vertices[v].cast<double>());
    }
    const Vec3d centroid = (before[f[0]].cast<double>()+before[f[1]].cast<double>()
                            +before[f[2]].cast<double>())/3;
    Rotation rotation;
    if (arms[id].sleeve) {
      if (!arms[id].sleeve->transport(world*centroid,rotation)) return false;
    } else {
      arms[id].skin(world*centroid,rotation);
    }
    const Vec3d transported = rotation*vector(before,f);
    const Vec3d after = vector(mesh.vertices,f);
    if (!(transported.dot(after) > .05*transported.squaredNorm())) {
      // A chord across a tight bend or CAD feature seam may invert even when the continuous
      // deformation is regular. Bisect the original triangles, not the
      // inverted output, then run all contour and orientation checks anew.
      if (refineFaces.empty()) refineFaces.resize(mesh.indices.size());
      refineFaces[&f-mesh.indices.data()] = Slic3r::REFINE_PAINTED;
      double longest = 0;
      for (int j=0; j<3; ++j)
        longest = std::max(longest,double((before[f[j]]-before[f[(j+1)%3]]).norm()));
      edge = std::min(edge,.49*longest);
    }
  }
  return true;
}

// Existing stationary joints to other parts are safe when outside the
// changed bounds. Within them require both states to be disjoint solids.
bool clearOfSiblings(const PartTarget &target, const TriangleMesh &after,
                     const Transform &local, const Eigen::AlignedBox3d &changed)
{
  for (const auto &frame : target.others) {
    if (!frame.mesh) return false;
    const Transform other(Eigen::Map<const Eigen::Matrix4d>(frame.matrix.data()));
    if (!other.matrix().allFinite() || std::abs(other.linear().determinant())<1e-12) return false;
    const auto box = frame.mesh->transformed_bounding_box(other);
    if (!changed.intersects(Eigen::AlignedBox3d(box.min,box.max))) continue;
    TriangleMesh sibling = *frame.mesh;
    sibling.transform(local*other,true);
    for (const TriangleMesh *state : {target.selected.mesh.get(), &after}) {
      TriangleMesh pair = *state;
      pair.merge(sibling);
      if (!validEditSolid(pair)) return false;
    }
  }
  return true;
}

PartPreview pose(const PartTarget &target, const SurfaceView &view, const QVector<PoseArm> &requests,
                 const QString &name, const std::atomic_bool *cancelled)
{
  const auto stopped = [cancelled] { return cancelled && cancelled->load(); };
  if (stopped()) return {};
  const int side = view.side;
  if (!target.selected.mesh || side<=0 || side>46340 || view.faces.size()!=side*side
      || view.depth.size()!=side*side || requests.isEmpty() || requests.size()>2) return unclear();
  const Transform world(Eigen::Map<const Eigen::Matrix4d>(target.selected.matrix.data()));
  Transform screen;
  for (int i=0; i<4; ++i)
    for (int j=0; j<4; ++j) screen(i,j)=view.projection(i,j);
  if (!world.matrix().allFinite() || !screen.matrix().allFinite() ||
      std::abs(world.linear().determinant())<1e-12 || std::abs(screen.linear().determinant())<1e-12)
    return unclear();
  if (!validEditSolid(*target.selected.mesh)) return unsafe();
  if (stopped()) return {};
  const Transform local = world.inverse();
  const auto &source = target.selected.mesh->its;
  std::vector<Arm> arms;
  {
    const Picker picker{view,source,
      Tree::build_aabb_tree_over_indexed_triangle_set(source.vertices,source.indices,1e-4f),
      screen.inverse(),local*screen.inverse(),side/screen.linear().row(0).norm()};
    for (const auto &input : requests) {
      const auto s = picker.joint(input.shoulder);
      const auto e = picker.joint(input.elbow);
      const auto w = picker.joint(input.wrist,true);
      if (!s || !e || !w || !inView(input.target) || !(std::abs(input.towardCamera)<=1))
        return unclear();
      Arm arm;
      arm.shoulder=s->center();
      arm.elbow=e->center();
      arm.wrist=w->center();
      arm.samples={w->front,w->back,e->front,e->back};
      arm.a = (arm.elbow-arm.shoulder).norm();
      arm.b = (arm.wrist-arm.elbow).norm();
      if (!(arm.length()>6*picker.width/side) || std::max(arm.a,arm.b)>3*arm.length())
        return unclear();
      arm.upper = (arm.elbow-arm.shoulder)/arm.a;
      arm.lower = (arm.wrist-arm.elbow)/arm.b;
      if (arm.upper.dot(arm.lower)<-.4) return unclear();
      arm.bisector = (arm.upper+arm.lower).normalized();
      // A highlighted shoulder on another shell must not serve as a
      // remote pivot. Both bones have to stay inside the original solid.
      for (const Vec3d &joint : {arm.shoulder, arm.wrist}) {
        igl::Hit<float> hit;
        const Vec3d origin = local*arm.elbow, ray = local.linear()*(joint-arm.elbow);
        if (Tree::intersect_ray_first_hit(source.vertices,source.indices,picker.tree,origin,ray,hit)
            && hit.t<=1) return unclear();
      }
      const double depth = (screen*arm.wrist).z()+input.towardCamera*picker.width;
      const Vec3d goal = picker.objectFromScreen*Vec3d(input.target.x()*side,input.target.y()*side,depth);
      if (!arm.solve(goal))
        return reject(QCoreApplication::translate("VibePose", "目标超出手臂可达范围，或无法确定弯肘方向。"));
      // The thin-bone envelope cannot contain both witnesses on a
      // short, broad limb. Solve its independently attached distal end.
      if (std::max((w->front-w->back).norm(),(e->front-e->back).norm())>.96*arm.length()) {
        arm.sleeve = PoseInternal::WristBend::make(w->front,w->back,goal,arm.swing*arm.bend);
        if (!arm.sleeve) return unclear();
      }
      arms.push_back(arm);
    }
  }

  if (stopped()) return {};
  auto mesh = refine(source,world,arms);
  if (mesh.indices.empty()) return unsafe();
  Eigen::AlignedBox3d changed;
  for (int pass=0; ; ++pass) {
    if (stopped()) return {};
    std::vector<int> owner(mesh.vertices.size(),-1);
    const Slic3r::VertexFaceIndex faces(mesh);
    std::vector<int> members;
    for (size_t i=0; i<arms.size(); ++i) {
      if (!branch(mesh,world,faces,arms[i],members)) return unclear();
      for (int id : members) {
        if (owner[id]>=0) return unclear();
        owner[id]=int(i);
      }
    }
    std::vector<Slic3r::Vec3f> refined;
    if (mesh.vertices.size()!=source.vertices.size()) refined=mesh.vertices;
    const auto &before = refined.empty() ? source.vertices : refined;
    bool moved = false;
    for (size_t i=0; i<mesh.vertices.size(); ++i) {
      if (owner[i]<0) continue;
      const Vec3d p = world*before[i].cast<double>();
      Rotation rotation;
      const auto &arm = arms[owner[i]];
      const Vec3d q = arm.sleeve ? arm.sleeve->move(p) : arm.skin(p,rotation);
      if (!q.allFinite()) return unsafe();
      mesh.vertices[i] = (local*q).cast<float>();
      moved |= mesh.vertices[i]!=before[i];
    }
    std::vector<uint8_t> refineFaces;
    double edge = std::numeric_limits<double>::max();
    changed.setEmpty();
    if (!moved || !oriented(mesh,world,before,owner,arms,changed,refineFaces,edge)) return unsafe();
    if (refineFaces.empty()) break;
    if (pass>=4 || !(edge>0)) return unsafe();
    const int budget = int(source.indices.size())+500000;
    if (!refined.empty()) mesh.vertices.swap(refined);
    const auto &original = refined.empty() ? source : mesh;
    auto finer = Slic3r::subdivide_mesh_adaptive(original,refineFaces,float(edge),budget);
    if (finer.indices.size()<=mesh.indices.size() || int(finer.indices.size())>=budget-1) return unsafe();
    mesh = std::move(finer);
  }
  if (stopped()) return {};
  auto candidate = std::make_shared<TriangleMesh>(std::move(mesh));
  if (!validEditSolid(*candidate) || !clearOfSiblings(target,*candidate,local,changed)) return unsafe();
  if (stopped()) return {};
  return comparePart(target,candidate,name);
}
}

PartPreview posePart(const PartTarget &target, const SurfaceView &view, const QVector<PoseArm> &arms,
                     const QString &name, const std::atomic_bool *cancelled)
{
  try {
    return pose(target,view,arms,name,cancelled);
  } catch (const std::exception &) {
    return unsafe();
  }
}
}
