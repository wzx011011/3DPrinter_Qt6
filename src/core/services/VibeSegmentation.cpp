#include "core/services/VibeMeshRepair.h"
#include "core/services/VibeSemanticGeometry.h"
#include <libslic3r/AABBTreeIndirect.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <QCoreApplication>
#include <QFileInfo>
#include <algorithm>
#include <cmath>

namespace OWzx {
using Mesh = Slic3r::TriangleMesh;
using Slic3r::Vec3f;
namespace Boolean = Slic3r::MeshBoolean::cgal;

namespace {
struct Joint {
  int axis;
  int outward;
  Vec3f point;
};

// A detachable lobe must have one waist, wider material on both sides,
// and all visible lasso samples on its smaller-volume side. Scan in the
// three local principal coordinate directions. Cyclic permutation keeps
// winding while evaluating the profiles in each direction.
std::optional<Joint> neck(const Mesh &source, const Vec3f &low, const Vec3f &high,
                          Mesh &body, Mesh &part)
{
  constexpr int count = 96;
  std::optional<Joint> best;
  indexed_triangle_set oriented = source.its;
  for (int axis=0; axis<3; ++axis) {
    const int x=(axis+1)%3, y=(axis+2)%3;
    for (size_t i=0; i<oriented.vertices.size(); ++i) {
      const auto &p = source.its.vertices[i];
      oriented.vertices[i] = Vec3f(p[x],p[y],p[axis]);
    }
    std::vector<float> zs;
    const float step = source.stats().size[axis]/count;
    for (int i=0; i<count; ++i)
      zs.push_back(source.stats().min[axis]+(i+.5f)*step);
    const auto slices = Slic3r::slice_mesh_ex(oriented,zs);
    if (slices.size()!=count) return {};
    std::array<double,count> area{};
    for (int i=0; i<count; ++i) area[i]=Slic3r::area(slices[i]);
    double total=0, before=0;
    for (double a : area) total+=a;
    for (int i=0; i<count; ++i) {
      before += area[i];
      if (i<4 || i>=count-4 || slices[i].size()!=1 || !slices[i][0].holes.empty()) continue;
      const int sign = low[axis]>zs[i] ? 1 : high[axis]<zs[i] ? -1 : 0;
      if (!sign || (sign>0 ? total-before : before) > .45*total) continue;
      const double left = *std::max_element(area.begin(),area.begin()+i);
      const double right = *std::max_element(area.begin()+i+1,area.end());
      if (!(area[i]>0 && area[i]<.55*std::min(left,right))) continue;
      // Collapse a nearly level minimum into one joint. Reject two
      // competing constrictions instead of guessing which side to keep.
      int end=i;
      while (end+1<count && std::abs(area[end+1]-area[i])<=.03*area[i]) ++end;
      if (end+1>=count || area[i-1]<=area[i] || area[end+1]<=area[i]) continue;
      const int middle=(i+end)/2;
      if (sign>0 ? low[axis]<=zs[middle] : high[axis]>=zs[middle]) continue;
      if (best || slices[middle].size()!=1 || !slices[middle][0].holes.empty()) return {};
      const auto center=slices[middle][0].contour.centroid();
      Vec3f point;
      point[x]=unscale_(center.x());
      point[y]=unscale_(center.y());
      point[axis]=zs[middle];
      best = Joint{axis,sign,point};
      i=end;
    }
  }
  if (!best) return {};
  // Split using a common half-space solid. The slicer's 2D cap
  // triangulation can leave zero-area triangles on straight cut edges.
  // Corefinement uses the original 3D edges on both sides instead.
  const int axis=best->axis;
  const float margin=std::max(1.f,source.stats().size.maxCoeff()*.1f);
  Vec3f lo=source.stats().min.array()-margin;
  Vec3f hi=source.stats().max.array()+margin;
  (best->outward>0 ? lo : hi)[axis]=best->point[axis];
  const Vec3f size=hi-lo;
  auto cutter=Slic3r::make_cube(size.x(),size.y(),size.z());
  cutter.translate(lo);
  part=source;
  Boolean::intersect(part,cutter);
  body=source;
  Boolean::minus(body,cutter);
  if (!validEditSolid(body) || !validEditSolid(part) || body.is_splittable() || part.is_splittable()
      || part.stats().volume>=body.stats().volume ||
      std::abs(part.stats().volume+body.stats().volume-source.stats().volume)>.0001*source.stats().volume)
    return {};
  return best;
}

// Preserve the preview's original face numbering while walking only the
// picked shell. A lasso spanning several shells has no single safe target.
std::optional<Joint> segment(const PartTarget &target, const SurfaceView &view,
                             const SurfaceMask &mask, Mesh &body, Mesh &part)
{
  const auto &source=*target.selected.mesh;
  const int n=view.side;
  if (n<=0 || n>46340 || view.faces.size()!=n*n || view.depth.size()!=n*n ||
      mask.region.size()!=QSize(n,n) || mask.region.format()!=QImage::Format_Grayscale8) return {};
  QMatrix4x4 local;
  for (int i=0; i<4; ++i)
    for (int j=0; j<4; ++j) local(i,j)=float(target.selected.matrix[4*j+i]);
  bool ok=false;
  const auto inverse=(view.projection*local).inverted(&ok);
  if (!ok || !validEditSolid(source)) return {};
  std::vector<bool> selected(source.its.indices.size());
  int seed=-1, pixels=0;
  Vec3f low=source.stats().max, high=source.stats().min;
  for (int i=0; i<n*n; ++i) {
    if (!mask.region.constScanLine(i/n)[i%n]) continue;
    seed=view.faces[i];
    if (seed<0 || size_t(seed)>=selected.size()) return {};
    selected[seed]=true;
    const auto v=inverse.map(QVector3D(i%n+.5f,i/n+.5f,view.depth[i]));
    const Vec3f p(v.x(),v.y(),v.z());
    if (!p.allFinite()) return {};
    low=low.cwiseMin(p);
    high=high.cwiseMax(p);
    ++pixels;
  }
  if (pixels<9) return {};
  if (source.stats().number_of_parts==1) return neck(source,low,high,body,part);

  const auto neighbors=Slic3r::its_face_neighbors(source.its);
  std::vector<bool> picked(selected.size());
  std::vector<int> stack{seed};
  picked[seed]=true;
  while (!stack.empty()) {
    const int id=stack.back();
    stack.pop_back();
    for (int other : neighbors[id]) {
      if (other<0) return {};
      if (!picked[other]) {
        picked[other]=true;
        stack.push_back(other);
      }
    }
  }
  indexed_triangle_set a,b;
  // Remap directly, avoiding a full duplicate vertex buffer per shell.
  // Shared vertices between distinct shells imply a non-manifold pinch.
  std::vector<int> remap(source.its.vertices.size());
  for (size_t i=0; i<selected.size(); ++i) {
    if (selected[i] && !picked[i]) return {};
    auto &out=picked[i] ? a : b;
    auto triangle=source.its.indices[i];
    for (int &index : triangle) {
      int &id=remap[index];
      if (!id) {
        out.vertices.push_back(source.its.vertices[index]);
        id=(picked[i] ? 1 : -1)*int(out.vertices.size());
      }
      if ((id>0)!=picked[i]) return {};
      index=std::abs(id)-1;
    }
    out.indices.push_back(triangle);
  }
  part=Mesh(std::move(a));
  body=Mesh(std::move(b));
  if (!validEditSolid(part) || !validEditSolid(body) || part.stats().volume>=body.stats().volume) return {};
  // A free shell has no existing overlap. Require a unique facing side,
  // and later verify real penetration against the host triangles.
  const auto &host=body.stats(), &tool=part.stats();
  const Vec3f lo=host.min.cwiseMax(tool.min), hi=host.max.cwiseMin(tool.max);
  std::optional<Joint> joint;
  for (int axis=0; axis<3; ++axis) {
    if (hi[axis]>lo[axis]) continue;
    if (joint) return {};
    const int sign=tool.min[axis]>=host.max[axis] ? 1 : -1;
    Vec3f anchor=(hi+lo)*.5f;
    anchor[axis]=sign>0 ? host.max[axis] : host.min[axis];
    joint=Joint{axis,sign,anchor};
  }
  return joint;
}
}

std::optional<SegmentPlacement> segmentPlacement(const PartTarget &target, const SurfaceView &view,
                                                  const SurfaceMask &mask)
{
  try {
    Mesh body,part;
    if (!target.selected.mesh) return {};
    if (const auto joint = segment(target,view,mask,body,part)) {
      const auto c = part.center();
      const auto &p = joint->point;
      return SegmentPlacement{part.stats().size.maxCoeff(), {c.x(), c.y(), c.z()},
                              {{p.x(), p.y(), p.z()}}};
    }
  } catch (const std::exception &) {
    return {};
  }
  return {};
}

SegmentPlacement segmentPlacement(const SemanticSegment &selection)
{
  if (!selection.geometry) return {};
  const auto &c = selection.geometry->center;
  SegmentPlacement result{selection.extent, {c.x(), c.y(), c.z()}, {}};
  for (const auto &joint : selection.geometry->joints)
    result.joints.push_back({joint.point.x(), joint.point.y(), joint.point.z()});
  return result;
}

std::optional<double> segmentExtent(const PartTarget &target, const SurfaceView &view,
                                    const SurfaceMask &mask)
{
  const auto placement = segmentPlacement(target, view, mask);
  return placement ? std::optional<double>(placement->extent) : std::nullopt;
}

namespace {
PartPreview reject(const QString &message)
{
  PartPreview result;
  result.error=message;
  return result;
}

bool placeSemantic(Mesh &tool, const SemanticGeometry &g, Fit fit)
{
  const auto &joint=g.joints.front();
  if (fit==Fit::Grip) {
    Eigen::Index axis;
    const float length=tool.stats().size.maxCoeff(&axis);
    Vec3f direction=joint.direction;
    float inset=std::min(.12f*length,.45f*joint.radius);
    if (g.joints.size()==2) {
      const auto &far=g.joints.back();
      const Vec3f bridge=far.point-joint.point;
      const auto span=bridge.norm();
      if (!(span>0 && span>.4f*length && span<2.f*length)) return false;
      direction=bridge/span;
      if (direction.dot(joint.direction)<.4f || direction.dot(far.direction)>-.4f) return false;
      inset=std::min({inset,.45f*far.radius,.1f*span});
      Vec3f scale=Vec3f::Ones();
      scale[axis]=(span+2*inset)/length;
      tool.scale(scale);
    }
    Vec3f base=tool.center().cast<float>();
    base[axis]=tool.stats().min[axis]+inset;
    tool.translate(-base);
    const Eigen::Matrix3d rotation=Eigen::Quaterniond::FromTwoVectors(
        Slic3r::Vec3d::Unit(axis),direction.cast<double>()).toRotationMatrix();
    tool.transform(rotation);
    tool.translate(joint.point);
  } else if (fit==Fit::Center) tool.translate(g.center-tool.center().cast<float>());
  for (const auto &j : g.joints)
    if ((j.point.array()<tool.stats().min.array()).any() ||
        (j.point.array()>tool.stats().max.array()).any()) return false;
  return true;
}

// Require one connected intersection at each approved seam and no contact
// elsewhere. A patch on a nearby branch cannot substitute for a missing end.
double jointVolume(const Mesh &tool, const SemanticGeometry &g)
{
  Mesh overlap=tool;
  Boolean::intersect(overlap,g.body);
  if (overlap.empty() || !overlap.stats().manifold() ||
      overlap.stats().number_of_parts!=int(g.joints.size())) return 0;
  std::array<bool,2> matched{};
  for (const auto &patch : overlap.split()) {
    if (!(patch.stats().volume>.001*tool.stats().volume)) return 0;
    int found=-1;
    for (int j=0; j<int(g.joints.size()); ++j) {
      const auto &joint=g.joints[j];
      if ((patch.center().cast<float>()-joint.point).norm()>joint.radius) continue;
      if (found>=0 || matched[j]) return 0;
      found=j;
      for (const auto &v : patch.its.vertices)
        if ((v-joint.point).norm()>1.6f*joint.radius) return 0;
    }
    if (found<0) return 0;
    matched[found]=true;
  }
  return overlap.stats().volume;
}

bool preserved(const Mesh &result, const SemanticGeometry &g)
{
  namespace Tree=Slic3r::AABBTreeIndirect;
  const auto &its=result.its;
  const auto tree=Tree::build_aabb_tree_over_indexed_triangle_set(its.vertices,its.indices);
  for (const auto &p : g.protectedPoints) {
    size_t id;
    Vec3f nearest;
    const auto d=Tree::squared_distance_to_indexed_triangle_set(its.vertices,its.indices,tree,p,id,nearest);
    if (!(d>=0 && d<1.e-6f)) return false;
  }
  return true;
}

QString readTool(const QString &path, Mesh &tool)
{
  stl_file file;
  if (!QFileInfo(path).isFile() || !stl_open(&file,path.toStdString().c_str()) || !file.stats.number_of_facets)
    return QCoreApplication::translate("VibeSegmentation","无法读取替换部件。");
  const auto count=file.stats.number_of_facets;
  stl_check_facets_exact(&file);
  if (file.stats.connected_facets_3_edge!=count || !tool.from_stl(file,false)
      || !validEditSolid(tool) || tool.is_splittable()) return QCoreApplication::translate("VibeSegmentation","请选择单个无破损的封闭实体。");
  return {};
}

bool placeManual(Mesh &tool, const Joint &joint, const Mesh &part, const Mesh &body, Fit fit)
{
  const int axis=joint.axis;
  if (fit==Fit::Grip) {
    Vec3f base=tool.center().cast<float>();
    base[axis]=joint.outward>0 ? tool.stats().min[axis] : tool.stats().max[axis];
    const float inset=.12f*std::min(tool.stats().size[axis],body.stats().size[axis]);
    base[axis]+=joint.outward*inset;
    tool.translate(joint.point-base);
  } else if (fit==Fit::Center) {
    tool.translate((part.center()-tool.center()).cast<float>());
  }
  // Explicit coordinates must still bridge the selected joint. A valid
  // overlap on the opposite side of the body is a different operation.
  return (joint.point.array()>=tool.stats().min.array()).all() &&
         (joint.point.array()<=tool.stats().max.array()).all();
}

PartPreview fuse(const PartTarget &target, const QString &name, Fit fit, Mesh tool, Mesh body,
                 const SemanticGeometry *semantic=nullptr)
{
  const auto size=tool.stats().volume;
  const auto original=body.stats().volume;
  const auto patches=semantic ? target.selected.mesh->stats().number_of_parts : body.stats().number_of_parts;
  PartTarget host;
  host.selected={std::make_shared<Mesh>(std::move(tool)),target.selected.matrix};
  auto merged=std::make_shared<Mesh>(std::move(body));
  host.others.push_back({merged,target.selected.matrix});
  const double contact=semantic ? jointVolume(*host.selected.mesh,*semantic) : partContact(host).volume;
  if (!(contact>.001*size && contact<.5*size))
    return reject(QCoreApplication::translate("VibeSegmentation","替换件与主体连接不足或嵌入过深，请调整部件。"));
  Boolean::plus(*merged,*host.selected.mesh);
  const auto overlap=double(original)+size-merged->stats().volume;
  if (!validEditSolid(*merged) || merged->stats().number_of_parts!=patches ||
      (semantic && !preserved(*merged,*semantic)) ||
      std::abs(overlap-contact)>.15*contact ||
      !(merged->stats().volume>original+.5*size && merged->stats().volume<original+size))
    return reject(QCoreApplication::translate("VibeSegmentation","无法可靠融合替换件，请调整尺寸和位置。"));
  auto result = comparePart(target,merged,name);
  result.preserveLocalFrame = fit == Fit::Original;
  return result;
}

PartPreview failure()
{
  return reject(QCoreApplication::translate("VibeSegmentation","网格处理失败，请检查原模型和替换部件。"));
}
}

PartPreview replaceSegment(const PartTarget &target, const SurfaceView &view,
                           const SurfaceMask &mask, const QString &path, const QString &name, Fit fit)
{
  try {
    Mesh body,part;
    const auto joint=target.selected.mesh ? segment(target,view,mask,body,part) : std::nullopt;
    if (!joint) return reject(QCoreApplication::translate("VibeSegmentation","无法识别唯一可分离的小部件，请只圈选一个独立壳体或窄颈外侧。"));
    Mesh tool;
    const auto error=readTool(path,tool);
    if (!error.isEmpty()) return reject(error);
    if (!placeManual(tool,*joint,part,body,fit))
      return reject(QCoreApplication::translate("VibeSegmentation","替换件未覆盖选定的连接位置。"));
    return fuse(target,name,fit,std::move(tool),std::move(body));
  } catch (const std::exception &) {
    return failure();
  }
}

PartPreview replaceSegment(const PartTarget &target, const SemanticSegment &selection,
                           const QString &path, const QString &name, Fit fit)
{
  const auto &geometry=selection.geometry;
  if (!geometry || geometry->source.mesh!=target.selected.mesh || geometry->source.matrix!=target.selected.matrix)
    return reject(QCoreApplication::translate("VibeSegmentation","无法可靠识别选中的部件。"));
  try {
    Mesh tool;
    const auto error=readTool(path,tool);
    if (!error.isEmpty()) return reject(error);
    if (!placeSemantic(tool,*geometry,fit))
      return reject(QCoreApplication::translate("VibeSegmentation","替换件未覆盖选定的连接位置。"));
    return fuse(target,name,fit,std::move(tool),geometry->body,geometry.get());
  } catch (const std::exception &) {
    return failure();
  }
}
}
