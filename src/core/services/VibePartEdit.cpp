#include <libslic3r/Model.hpp>
#include "core/services/VibePartEdit.h"
#include "core/services/VibeMeshRepair.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/ProjectService.h"
#include "core/services/project/HistoryIdentity.h"
#include "core/services/UndoCommands.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/EditorViewModel.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <cmath>

namespace OWzx {
namespace {
using Volume = Slic3r::ModelVolume;
Volume *at(ProjectService *p, int obj, int vol)
{
  if (!p || p->loading() || !p->rawModel() || obj < 0 || obj >= p->modelCount()
      || vol < 0 || vol >= p->objectVolumeCount(obj))
    return nullptr;
  return p->rawModel()->objects.at(obj)->volumes.at(vol);
}

// The slicer keys geometry by volume ID, and the saved-state fingerprint
// includes that ID. Allocate one identity for the new mesh on the GUI thread
// and replay the corresponding ID in both directions. Config and annotation
// objects are unchanged and keep their own identities.
struct PartState {
  HistoryIdentity identity;
  PartMesh mesh, hull;
  std::string name;
  Volume::Source source;
};

// Swap only the geometry and its provenance. Keep the local transformation,
// per-volume print settings, instance poses and every sibling mesh intact.
class PartCommand final : public PlateScopedEditCommand
{
public:
  PartCommand(ProjectService *p, EditorViewModel *e, const PartTarget &target,
              const PartPreview &preview, Volume *v)
    : PlateScopedEditCommand(QStringLiteral("Vibe 3D")), project(p), editor(e),
      object(target.object), volume(target.volume), host(p->undoObjectId(object)),
      before{HistoryIdentity(*v), target.selected.mesh, v->get_convex_hull_shared_ptr_if_ready(), v->name, v->source},
      after{{}, preview.replacement, {}, preview.name.toStdString(), {}}
  {
    // Registration survives later edits in the same frame, but carries no
    // external source file or temporary sandbox path into the project.
    after.source.preserve_local_frame = before.source.preserve_local_frame || preview.preserveLocalFrame;
  }

  void undo() override { change(after, before); }
  void redo() override { change(before, after); }

private:
  void change(const PartState &from, const PartState &to)
  {
    auto *v = at(project, object, volume);
    // An undo snapshot can reconstruct the same geometry at a different
    // address. Match both identities first. Compare the actual topology
    // only when the immutable handle changed (e.g. a full snapshot load).
    if (!v || host != project->undoObjectId(object) || v->id() != from.identity.id()
        || (v->mesh_ptr() != from.mesh
            && (v->mesh().its.vertices != from.mesh->its.vertices
                || v->mesh().its.indices != from.mesh->its.indices))) {
      setObsolete(true);
      return;
    }
    auto handle = to.mesh;
    v->set_mesh(handle);
    v->source = to.source;
    v->name = to.name;
    // set_mesh already drops the old bounds and defers computing the hull.
    // Reuse a matching cached hull on undo without forcing Qhull on the GUI.
    if (to.hull)
      v->set_convex_hull(to.hull);
    to.identity.restore(*v);
    project->rawModel()->objects[object]->invalidate_bounding_box();
    editor->invalidateSliceResultsForPlates(project->platesForObjectInstances(object));
    emit project->projectChanged();
    editor->rebuildAfterArrangeUndo();
  }
  ProjectService *project;
  EditorViewModel *editor;
  int object, volume;
  quint64 host;
  PartState before, after;
};

void appendMesh(indexed_triangle_set &out, const PartFrame &part)
{
  if (!part.mesh)
    return;
  const Eigen::Map<const Eigen::Matrix4d> matrix(part.matrix.data());
  const auto offset = int(out.vertices.size());
  const auto &its = part.mesh->its;
  for (const auto &v : its.vertices)
    out.vertices.emplace_back((matrix.topLeftCorner<3,3>() * v.cast<double>()
                               + matrix.topRightCorner<3,1>()).cast<float>());
  for (const auto &f : its.indices)
    out.indices.emplace_back(f.array() + offset);
}
}

bool editablePart(ProjectService *p, int obj, int vol)
{
  auto *v = at(p, obj, vol);
  if (!v || !v->is_model_part() || v->is_any_painted() || v->has_texture_uv()
      || v->is_svg() || v->is_text() || v->mesh().empty())
    return false;
  const auto *host = p->rawModel()->objects[obj];
  if (host->is_cut())
    return false;
  return true;
}

PartTarget capturePart(ProjectService *p, int obj, int vol)
{
  PartTarget t;
  if (!editablePart(p, obj, vol))
    return t;
  t.object = obj;
  t.volume = vol;
  t.objectId = p->objectStableId(obj);
  t.volumeId = p->volumeStableId(obj, vol);
  t.revision = p->projectStateFingerprint();
  for (int i = 0; i < p->objectVolumeCount(obj); ++i) {
    auto *v = at(p, obj, i);
    if (!v || !v->is_model_part() || !v->mesh_ptr() || v->mesh().empty())
      continue;
    auto transform = v->get_transformation().get_matrix();
    PartFrame frame{v->mesh_ptr(), {}};
    std::copy_n(transform.matrix().data(), 16, frame.matrix.begin());
    if (i == vol)
      t.selected = std::move(frame);
    else
      t.others.push_back(std::move(frame));
  }
  return t;
}

bool PartTarget::current(ProjectService *p, EditorViewModel *e) const
{
  return object >= 0 && e->selectedSourceObjectIndex() == object
      && e->selectedObjectCount() == 1 && editablePart(p, object, volume)
      && p->objectStableId(object) == objectId && p->volumeStableId(object, volume) == volumeId
      && p->volumeMeshTriangleMesh(object, volume) == selected.mesh
      && p->projectStateFingerprint() == revision;
}

QString PartTarget::dimensions() const
{
  const auto &s = selected.mesh->stats().size;
  return QStringLiteral("%1 × %2 × %3 mm").arg(s.x(),0,'f',2).arg(s.y(),0,'f',2).arg(s.z(),0,'f',2);
}

std::shared_ptr<const OrbitScene> buildOrbitScene(const PartTarget &target)
{
  auto cached = std::make_shared<OrbitScene>();
  for (const auto &frame : target.others)
    appendMesh(cached->scene, frame);
  cached->firstPart = cached->scene.indices.size();
  appendMesh(cached->scene, target.selected);
  const auto box = Slic3r::bounding_box(cached->scene);
  cached->bboxMin = QVector3D(box.min.x(), box.min.y(), box.min.z());
  cached->bboxMax = QVector3D(box.max.x(), box.max.y(), box.max.z());
  return cached;
}

QImage orbitSceneImage(const OrbitScene &scene, double yaw, double pitch, SurfaceView &map)
{
  return renderOrbitImage(scene, yaw, pitch, map);
}

QString orbitTarget(const PartTarget &target, double yaw, double pitch, SurfaceView &map)
{
  const auto scene = buildOrbitScene(target);
  return encodePngDataUrl(renderOrbitImage(*scene, yaw, pitch, map));
}

QStringList previewTarget(const PartTarget &t, QVector<SurfaceView> *maps,
                          QVector<QImage> *images,
                          std::shared_ptr<const OrbitScene> *cachedScene)
{
  auto scene = buildOrbitScene(t);
  Slic3r::BoundingBoxf3 box(
      Slic3r::Vec3d(scene->bboxMin.x(), scene->bboxMin.y(), scene->bboxMin.z()),
      Slic3r::Vec3d(scene->bboxMax.x(), scene->bboxMax.y(), scene->bboxMax.z()));
  auto result = renderPartViews(scene->scene, box, scene->firstPart, maps, images);
  if (cachedScene) *cachedScene = std::move(scene);
  return result;
}

PartPreview previewPart(const PartTarget &t, const QString &path, const QString &name, Fit fit, Contact contact)
{
  PartPreview result;
  if (t.others.empty()) return result;
  auto candidate = std::make_shared<Slic3r::TriangleMesh>();
  auto invalid = [&] {
    result.error = QCoreApplication::translate("VibePartEdit", "请选择单个封闭实体的 STL 文件。");
    return result;
  };
  if (!QFileInfo(path).isFile() || !candidate->ReadSTLFile(path.toStdString().c_str())
      || candidate->empty() || !candidate->stats().manifold()
      || !std::isfinite(candidate->stats().volume) || candidate->stats().volume <= 0
      || candidate->is_splittable())
    return invalid();
  if (fit == Fit::Grip && !attachPart(t, *candidate, contact)) {
    result.error = QCoreApplication::translate("VibePartEdit", "未找到可靠连接，请改用中心对齐或原坐标。");
    return result;
  }
  if (fit == Fit::Center)
    candidate->translate((t.selected.mesh->center() - candidate->center()).cast<float>());
  if (!validEditSolid(*candidate)) return invalid();
  result = comparePart(t, candidate, name);
  result.preserveLocalFrame = fit == Fit::Original;
  return result;
}

PartPreview comparePart(const PartTarget &t, PartMesh candidate, const QString &name)
{
  PartPreview result;
  result.name = name;
  result.replacement = candidate;
  indexed_triangle_set scene;
  for (const auto &frame : t.others)
    appendMesh(scene, frame);
  const size_t n = scene.indices.size(), nv = scene.vertices.size();
  appendMesh(scene, t.selected);
  auto box = Slic3r::bounding_box(scene);
  scene.vertices.resize(nv);
  scene.indices.resize(n);
  appendMesh(scene, {candidate, t.selected.matrix});
  box.merge(Slic3r::bounding_box(scene));
  auto after = renderPartViews(scene, box, n);
  scene.vertices.resize(nv);
  scene.indices.resize(n);
  appendMesh(scene, t.selected);
  result.images = renderPartViews(scene, box, n) + after;
  return result;
}

bool commitPart(ProjectService *p, EditorViewModel *e, const PartTarget &t, const PartPreview &r)
{
  auto *undo = e->undoRedoManager();
  if (!undo || !r.replacement || !t.current(p, e))
    return false;
  undo->push(new PartCommand(p, e, t, r, at(p, t.object, t.volume)));
  return p->volumeMeshTriangleMesh(t.object, t.volume) == r.replacement;
}
}
