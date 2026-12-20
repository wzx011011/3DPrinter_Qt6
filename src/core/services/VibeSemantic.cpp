#include "core/services/VibeMeshRepair.h"
#include "core/services/VibeSemanticGeometry.h"
#include <libslic3r/IntersectionPoints.hpp>
#include <libslic3r/Triangulation.hpp>
#include <QBuffer>
#include <QCoreApplication>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace OWzx {
namespace {
using Slic3r::Vec3f;
using Slic3r::Vec3d;
using Slic3r::Vec3i32;
using Mesh = Slic3r::TriangleMesh;
using Joint = SemanticGeometry::Joint;

struct Camera {
  QMatrix4x4 screen, local;
  Vec3f unproject(const SurfaceView &view, int i) const
  {
    const auto v=local.map(QVector3D(i%view.side+.5f,i/view.side+.5f,view.depth[i]));
    return {v.x(),v.y(),v.z()};
  }
};

struct Sample {
  int face;
  Vec3f position;
};

bool validPoint(const QPointF &p)
{
  return p.x()>=0 && p.x()<=1 && p.y()>=0 && p.y()<=1;
}

std::optional<Sample> resolve(const QVector<SurfaceView> &views, const std::vector<Camera> &cameras,
                              const SemanticPoint &anchor, size_t count)
{
  if (anchor.view<0 || anchor.view>=views.size() || !validPoint(anchor.point)) return {};
  const auto &v=views[anchor.view];
  const int x=std::min(v.side-1,int(v.side*anchor.point.x()));
  const int y=std::min(v.side-1,int(v.side*anchor.point.y()));
  const int i=y*v.side+x;
  if (v.faces[i]<0 || size_t(v.faces[i])>=count) return {};
  const auto position=cameras[anchor.view].unproject(v,i);
  if (!position.allFinite()) return {};
  return Sample{v.faces[i],position};
}

quint64 edge(int a, int b)
{
  return quint64(std::min(a,b))<<32 | quint32(std::max(a,b));
}

// Labels describe topology, not half-spaces. Only triangles on the chosen
// closed contour use the plane equation. The same plane can pass through
// other fingers or even through the torso without touching those triangles.
enum Side : signed char { Unrelated=-2, Retained=-1, Boundary=0, Target=1 };
struct Section {
  Vec3d normal;
  double offset, pixel;
  std::vector<Side> labels;
  QHash<quint64,int> intersections;
  std::vector<Vec3f> ring;
  Joint joint;

  double distance(const Vec3f &p) const { return normal.dot(p.cast<double>())-offset; }
  Side side(const Sample &s) const
  {
    if (labels[s.face]!=Boundary) return labels[s.face];
    const auto d=distance(s.position);
    return d>pixel ? Target : d < -pixel ? Retained : Boundary;
  }
};

// Start on the visible joint and follow only the crossing edges of its
// triangle fan. A small subpixel displacement avoids cuts through vertices.
bool trace(Section &section, const indexed_triangle_set &mesh, const std::vector<Vec3i32> &neighbors,
           const Camera &camera, const Sample &seed, QPointF line)
{
  const double width=std::hypot(line.x(),line.y());
  if (width<3.) return false;
  line/=width;
  Vec3d tangent;
  for (int i=0; i<3; ++i) {
    tangent[i]=line.x()*camera.screen(0,i)+line.y()*camera.screen(1,i);
    section.normal[i]=line.x()*camera.screen(1,i)-line.y()*camera.screen(0,i);
  }
  section.pixel=1./section.normal.norm();
  section.normal*=section.pixel;
  if (!section.normal.allFinite()) return false;
  const Vec3d origin=seed.position.cast<double>();
  section.offset=section.normal.dot(origin);
  double low=.15*section.pixel, high=-low;
  for (int v : mesh.indices[seed.face]) {
    const double d=section.distance(mesh.vertices[v]);
    low=std::min(low,d);
    high=std::max(high,d);
  }
  low=std::max(-.15*section.pixel,low);
  high=std::min(.15*section.pixel,high);
  if (!(low<high && low<=0 && high>=0)) return false;
  std::vector<double> levels{low,high};
  for (const auto &p : mesh.vertices) {
    const double d=section.distance(p);
    if (d>low && d<high) levels.push_back(d);
  }
  std::sort(levels.begin(),levels.end());
  double gap=0, shift=0;
  for (size_t i=1; i<levels.size(); ++i)
    if (levels[i]-levels[i-1]>gap) {
      gap=levels[i]-levels[i-1];
      shift=(levels[i]+levels[i-1])*.5;
    }
  section.offset+=shift;

  double left=0, right=0;
  int face=seed.face, previous=-1;
  section.labels.resize(mesh.indices.size(),Unrelated);
  do {
    if (face<0 || section.labels[face]==Boundary) return false;
    section.labels[face]=Boundary;
    const auto &f=mesh.indices[face];
    int next=-1;
    for (int i=0; i<3; ++i) {
      if (neighbors[face][i]==previous) continue;
      const int a=f[i], b=f[(i+1)%3];
      const double u=section.distance(mesh.vertices[a]), v=section.distance(mesh.vertices[b]);
      if ((u>0)==(v>0)) continue;
      const Vec3d p=mesh.vertices[a].cast<double>()+
          u/(u-v)*(mesh.vertices[b].cast<double>()-mesh.vertices[a].cast<double>());
      const double along=tangent.dot(p-origin);
      left=std::min(left,along);
      right=std::max(right,along);
      section.intersections.insert(edge(a,b),int(section.ring.size()));
      section.ring.emplace_back(p.cast<float>());
      next=neighbors[face][i];
      break;
    }
    previous=face;
    face=next;
  } while (face!=seed.face);
  // An underspecified stroke cannot select a much wider body behind the
  // indicated joint. Conversely, a tiny sliver under a broad stroke is unsafe.
  return section.ring.size()>=3 && left<-.08*width && right>.08*width &&
         right-left>=.3*width && std::max(-left,right)<=.83*width;
}

// Union original vertices across every edge except the selected contour.
// A loop around a handle (a second path to the body) must not detach it.
bool classify(Section &s, const indexed_triangle_set &mesh,
              const std::vector<Sample> &positive, const std::vector<Sample> &negative)
{
  std::vector<int> parent(mesh.vertices.size());
  std::iota(parent.begin(),parent.end(),0);
  const auto root=[&](int i) {
    while (parent[i]!=i) i=parent[i]=parent[parent[i]];
    return i;
  };
  int a=-1, b=-1;
  for (size_t i=0; i<mesh.indices.size(); ++i) {
    const auto &f=mesh.indices[i];
    for (int j=0; j<3; ++j) {
      const int x=f[j], y=f[(j+1)%3];
      if (s.labels[i]==Boundary && s.intersections.contains(edge(x,y))) {
        if (s.distance(mesh.vertices[x])>0) { a=x; b=y; }
      } else parent[root(x)]=root(y);
    }
  }
  if (a<0 || root(a)==root(b)) return false;
  a=root(a);
  b=root(b);
  for (size_t i=0; i<mesh.indices.size(); ++i) {
    if (s.labels[i]==Boundary) continue;
    const int id=root(mesh.indices[i][0]);
    s.labels[i]=id==a ? Target : id==b ? Retained : Unrelated;
  }
  if (s.side(positive.front())==Retained) {
    s.normal=-s.normal;
    s.offset=-s.offset;
    for (auto &label : s.labels)
      if (label==Target || label==Retained) label=label==Target ? Retained : Target;
  }
  return std::all_of(positive.begin(),positive.end(),[&](const auto &p){return s.side(p)==Target;}) &&
         std::any_of(negative.begin(),negative.end(),[&](const auto &p){return s.side(p)==Retained;});
}

struct Output {
  indexed_triangle_set mesh;
  std::vector<int> remap;
  explicit Output(size_t count) : remap(count,-1) {}
  int vertex(int id, const Vec3f &p)
  {
    int &index=remap[id];
    if (index<0) {
      index=int(mesh.vertices.size());
      mesh.vertices.push_back(p);
    }
    return index;
  }
  void triangle(const Vec3i32 &f, const indexed_triangle_set &source)
  {
    Vec3i32 out;
    for (int i=0; i<3; ++i) out[i]=vertex(f[i],source.vertices[f[i]]);
    mesh.indices.push_back(out);
  }
};

// Use the same intersection vertices in both caps and both surface patches.
// Project only for triangulation, keeping all source vertices bit-exact.
bool cap(Section &s, Output &body, Output &part, int first)
{
  const Vec3d u=s.normal.unitOrthogonal(), v=s.normal.cross(u);
  const Vec3d origin=s.ring[0].cast<double>();
  Slic3r::Polygon polygon;
  for (const auto &p : s.ring) {
    const Vec3d d=p.cast<double>()-origin;
    if (scale_(d.norm())>=std::numeric_limits<coord_t>::max()) return false;
    polygon.points.emplace_back(scale_(u.dot(d)),scale_(v.dot(d)));
  }
  auto sorted=polygon.points;
  std::sort(sorted.begin(),sorted.end());
  if (std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end() ||
      !Slic3r::get_intersections(polygon).empty() || polygon.area()==0) return false;
  const bool reverse=polygon.is_clockwise();
  if (reverse) polygon.reverse();
  const auto center=polygon.centroid();
  if (!polygon.contains(center)) return false;
  s.joint.point=(origin+u*unscale_(center.x())+v*unscale_(center.y())).cast<float>();
  s.joint.direction=s.normal.cast<float>();
  s.joint.radius=0;
  for (const auto &p : s.ring)
    s.joint.radius=std::max(s.joint.radius,(p-s.joint.point).norm());
  const auto triangles=Slic3r::Triangulation::triangulate(polygon);
  if (triangles.size()+2!=s.ring.size()) return false;
  for (const auto &f : triangles) {
    Vec3i32 host, tool;
    for (int i=0; i<3; ++i) {
      const int id=reverse ? int(s.ring.size())-1-f[i] : f[i];
      host[i]=body.vertex(first+id,s.ring[id]);
      tool[2-i]=part.vertex(first+id,s.ring[id]);
    }
    body.mesh.indices.push_back(host);
    part.mesh.indices.push_back(tool);
  }
  return true;
}

// Two cuts may cross the same long, coarse triangle. Walk its perimeter
// once, sorting both intersections along each edge. The retained pieces
// must be disjoint and each seam must lie inside the other selected side.
bool clip(const indexed_triangle_set &source, size_t face, const std::vector<Section> &sections,
          Output &body, Output &part)
{
  const auto &f=source.indices[face];
  std::array<int,7> inside;
  std::array<std::array<int,5>,2> outside;
  int n=0, m[2]={};
  for (int i=0; i<3; ++i) {
    const int a=f[i], b=f[(i+1)%3];
    const auto &p=source.vertices[a];
    int ids[2], count=0;
    float distances[2];
    bool selected=true;
    int first=int(source.vertices.size());
    for (size_t j=0; j<sections.size(); ++j) {
      const auto &s=sections[j];
      if (s.labels[face]==Boundary) {
        if (s.distance(p)<0) {
          if (!selected) return false;
          selected=false;
          outside[j][m[j]++]=body.vertex(a,p);
        }
        const int index=s.intersections.value(edge(a,b),-1);
        if (index>=0) {
          const auto &point=s.ring[index];
          if (sections.size()==2) {
            const auto &other=sections[1-j];
            if (other.labels[face]==Boundary && other.distance(point)<=other.pixel) return false;
          }
          outside[j][m[j]++]=body.vertex(first+index,point);
          ids[count]=part.vertex(first+index,point);
          distances[count++]=(point-p).squaredNorm();
        }
      }
      first+=int(s.ring.size());
    }
    if (selected) inside[n++]=part.vertex(a,p);
    if (count==2 && distances[1]<distances[0]) std::swap(ids[0],ids[1]);
    for (int j=0; j<count; ++j) inside[n++]=ids[j];
  }
  if (n<3) return false;
  for (int i=2; i<n; ++i) part.mesh.indices.emplace_back(inside[0],inside[i-1],inside[i]);
  for (size_t j=0; j<sections.size(); ++j)
    for (int i=2; i<m[j]; ++i)
      body.mesh.indices.emplace_back(outside[j][0],outside[j][i-1],outside[j][i]);
  return true;
}

bool partition(const Mesh &source, std::vector<Section> &sections, SemanticGeometry &geometry, double &extent)
{
  size_t count=source.its.vertices.size();
  for (const auto &s : sections) count+=s.ring.size();
  Output body(count), part(count);
  int first=int(source.its.vertices.size());
  for (auto &s : sections) {
    if (!cap(s,body,part,first)) return false;
    geometry.joints.push_back(s.joint);
    first+=int(s.ring.size());
  }
  for (size_t i=0; i<source.its.indices.size(); ++i) {
    bool split=false, outside=false;
    for (const auto &s : sections) {
      outside|=s.labels[i]<0;
      split|=s.labels[i]==Boundary;
    }
    if (split) {
      if (outside || !clip(source.its,i,sections,body,part)) return false;
    } else (outside ? body : part).triangle(source.its.indices[i],source.its);
  }
  geometry.body=Mesh(std::move(body.mesh));
  const Mesh removed(std::move(part.mesh));
  const auto &host=geometry.body.stats(), &piece=removed.stats();
  if (piece.number_of_parts!=1 || host.number_of_parts!=source.stats().number_of_parts+int(sections.size())-1 ||
      piece.volume>=host.volume ||
      std::abs(double(piece.volume)+host.volume-source.stats().volume)>.0001*source.stats().volume ||
      !validEditSolid(removed) || !validEditSolid(geometry.body)) return false;
  geometry.center=removed.center().cast<float>();
  extent=piece.size.maxCoeff();
  return true;
}

SurfaceMask visibleMask(const SurfaceView &view, int index, const Camera &camera,
                        const std::vector<Section> &sections)
{
  const int n=view.side;
  QImage region(n,n,QImage::Format_Grayscale8), overlay(n,n,QImage::Format_ARGB32);
  if (region.isNull() || overlay.isNull()) return {};
  region.fill(0);
  overlay.fill(Qt::transparent);
  QSet<int> faces;
  for (int y=0; y<n; ++y) {
    auto *row=region.scanLine(y);
    auto *color=reinterpret_cast<QRgb *>(overlay.scanLine(y));
    for (int x=0; x<n; ++x) {
      const int i=y*n+x, id=view.faces[i];
      if (id<0) continue;
      if (size_t(id)>=sections.front().labels.size() || !std::isfinite(view.depth[i])) return {};
      bool selected=true;
      for (const auto &s : sections) {
        if (s.labels[id]<0 || (s.labels[id]==Boundary && s.distance(camera.unproject(view,i))<=0)) {
          selected=false;
          break;
        }
      }
      if (!selected) continue;
      row[x]=255;
      color[x]=qRgba(255,173,68,175);
      faces.insert(id);
    }
  }
  QBuffer png;
  if (!png.open(QIODevice::WriteOnly) || !overlay.save(&png,"PNG")) return {};
  return {region,QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.data().toBase64()),
          int(faces.size()),index};
}

bool extract(SemanticSegment &result, const PartTarget &target, const QVector<SurfaceView> &views,
             const SemanticHints &hints)
{
  if (!target.selected.mesh || views.isEmpty() || views.size()>5 ||
      hints.positive.isEmpty() || hints.positive.size()>12 ||
      hints.negative.isEmpty() || hints.negative.size()>12 ||
      hints.cuts.isEmpty() || hints.cuts.size()>2) return false;
  QMatrix4x4 local;
  for (int i=0; i<4; ++i)
    for (int j=0; j<4; ++j) local(i,j)=float(target.selected.matrix[4*j+i]);
  std::vector<Camera> cameras;
  for (const auto &v : views) {
    if (v.side<=0 || v.side>46340 || v.faces.size()!=v.side*v.side ||
        v.depth.size()!=v.faces.size()) return false;
    const auto screen=v.projection*local;
    bool ok=false;
    cameras.push_back({screen,screen.inverted(&ok)});
    if (!ok) return false;
  }
  const auto &source=*target.selected.mesh;
  std::vector<Sample> positive,negative;
  for (const auto *group : {&hints.positive,&hints.negative}) {
    for (const auto &p : *group) {
      const auto sample=resolve(views,cameras,p,source.its.indices.size());
      if (!sample) return false;
      (group==&hints.positive ? positive : negative).push_back(*sample);
    }
  }
  if (!validEditSolid(source)) return false;
  std::vector<Section> sections;
  const auto neighbors=Slic3r::its_face_neighbors(source.its);
  for (const auto &cut : hints.cuts) {
    if (!validPoint(cut.a) || !validPoint(cut.b)) return false;
    const auto seed=resolve(views,cameras,{cut.view,(cut.a+cut.b)/2},source.its.indices.size());
    if (!seed) return false;
    auto &s=sections.emplace_back();
    if (!trace(s,source.its,neighbors,cameras[cut.view],*seed,(cut.b-cut.a)*views[cut.view].side) ||
        !classify(s,source.its,positive,negative)) return false;
  }
  auto geometry=std::make_shared<SemanticGeometry>();
  for (const auto &p : negative) {
    bool safe=false;
    for (const auto &s : sections) {
      if (s.side(p)==Boundary) return false;
      safe|=s.side(p)<0;
    }
    if (!safe) return false;
    geometry->protectedPoints.push_back(p.position);
  }
  if (!partition(source,sections,*geometry,result.extent)) return false;
  geometry->source=target.selected;
  for (int i=0; i<views.size(); ++i) {
    auto mask=visibleMask(views[i],i,cameras[i],sections);
    if (mask.view!=i) return false;
    result.masks.append(std::move(mask));
  }
  result.mask=result.masks.at(hints.positive.front().view);
  if (result.mask.faceCount==0) return false;
  result.geometry=std::move(geometry);
  return true;
}
}

SemanticSegment segmentSemantic(const PartTarget &target, const QVector<SurfaceView> &views,
                                const SemanticHints &hints)
{
  SemanticSegment result;
  try {
    if (extract(result,target,views,hints)) return result;
  } catch (const std::exception &) {
    result.error=QCoreApplication::translate("VibeSegmentation","网格处理失败，请检查原模型和替换部件。");
  }
  SemanticSegment rejected;
  rejected.error=result.error.isEmpty() ?
      QCoreApplication::translate("VibeSegmentation","无法可靠识别选中的部件。") : result.error;
  return rejected;
}
}
