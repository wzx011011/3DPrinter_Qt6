// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <QTextStream>
#include <QTemporaryDir>
#include <QUrl>
#include <QTemporaryFile>
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QBuffer>
#include <QThread>
#include <algorithm>
#include <map>
#include <QMetaObject>
#include <QPointer>
#include <QCoreApplication>
#include <QDateTime>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <QtMath>
#include <cmath>

#include <libslic3r/Model.hpp>
#include <libslic3r/Preset.hpp>  // G-13: project-embedded presets
#include <libslic3r/Utils.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleMeshDeal.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/QuadricEdgeCollapse.hpp>
#include <libslic3r/Format/3mf.hpp>
#include <libslic3r/Format/bbs_3mf.hpp>
#include <libslic3r/Format/DRC.hpp>
#include <libslic3r/Format/STL.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Emboss.hpp>
#include <libslic3r/TextConfiguration.hpp>
#include <libslic3r/Orient.hpp>
#include <libslic3r/ModelArrange.hpp>
#include <libslic3r/Arrange.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/GCode/WipeTower.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/Geometry.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Semver.hpp>
#include <libslic3r/SLA/Hollowing.hpp>   // Phase HOLLOW: sla::DrainHole for hollow gizmo
#include <libslic3r/miniz_extension.hpp>  // Phase 97: open_zip_reader/close_zip_reader for thumbnail extraction
#include <cstring> // memcpy

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;


// Phase 122/123 (PAINT-04/05): bridge PaintEngine's TriangleSelector into the
// ModelVolume FacetsAnnotation members so the slice consumes painted facets.
// Mirrors upstream update_model_object: GLGizmoFdmSupports.cpp:577 writes
// mv->supported_facets.set(selector); GLGizmoSeam.cpp:315 writes seam_facets;
// GLGizmoMmuSegmentation.cpp:700 writes mmu_segmentation_facets. The FacetsAnnotation
// is a member of ModelVolume (Model.hpp:870/873/876); cloneCurrentPlateModel
// deep-copies it (Model.hpp:1111) so print.apply flows the paint to the slice.
bool ProjectService::writePaintToModelVolume(int objectIndex, int volumeIndex,
                                                 PaintKind kind,
                                                 const Slic3r::TriangleSelector &selector)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  Slic3r::ModelObject *mo = model_->objects[size_t(objectIndex)];
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return false;
  Slic3r::ModelVolume *mv = mo->volumes[size_t(volumeIndex)];
  if (!mv)
    return false;
  // FacetsAnnotation::set (Model.cpp:3524) serializes the selector + touch()
  // (timestamp bump -> Print::apply diff detects change -> re-slice).
  switch (kind) {
    case PaintKind::Support: mv->supported_facets.set(selector); break;
    case PaintKind::Seam:    mv->seam_facets.set(selector);     break;
    case PaintKind::Mmu:     mv->mmu_segmentation_facets.set(selector); break;
  }
  return true;
}

bool ProjectService::clearPaintOnModelVolume(int objectIndex, int volumeIndex,
                                                 PaintKind kind)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  Slic3r::ModelObject *mo = model_->objects[size_t(objectIndex)];
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return false;
  Slic3r::ModelVolume *mv = mo->volumes[size_t(volumeIndex)];
  if (!mv)
    return false;
  // FacetsAnnotation::reset clears the serialized state + touch() for re-slice.
  switch (kind) {
    case PaintKind::Support: mv->supported_facets.reset(); break;
    case PaintKind::Seam:    mv->seam_facets.reset();     break;
    case PaintKind::Mmu:     mv->mmu_segmentation_facets.reset(); break;
  }
  return true;
}
namespace {
// Upstream plane-cut attributes for the gizmo's keep mode (0=both, 1=upper,
// 2=lower). KeepAsParts ("Cut to parts") merges the pieces into one object;
// without KeepUpper it makes Cut::perform_with_plane dereference a null
// "upper" object and spin forever (FB-R4-04), so parts mode forces keep-both.
Slic3r::ModelObjectCutAttributes planeCutAttributes(int keepMode, bool placeOnCut,
                                                    bool cutAsParts)
{
  // RG-R4-02 (F8-e): the two upstream cut-panel switches ride the same
  // attribute set (GLGizmoCut.cpp:3471-3476): "Cut to parts" raises
  // KeepAsParts; "Place on cut" marks each KEPT half with
  // PlaceOnCutUpper/Lower (the engine's post_process then rests that part's
  // cut face on the plane).
  using MCA = Slic3r::ModelObjectCutAttribute;
  // Parts mode always keeps both halves and never places on cut
  // (GLGizmoCut.cpp:2961-2965); enforce it here too so no caller can build
  // KeepAsParts without KeepUpper (null upper object in perform_with_plane).
  if (cutAsParts)
  {
    keepMode = 0;
    placeOnCut = false;
  }
  // Assembled as one only_if chain: enum_bitmask's operator|= has never
  // been instantiated anywhere in the engine and does not compile (the
  // private int ctor result has no conversion back to m_bits).
  return Slic3r::only_if(keepMode == 0 || keepMode == 1, MCA::KeepUpper) |
         Slic3r::only_if(keepMode == 0 || keepMode == 2, MCA::KeepLower) |
         Slic3r::only_if(cutAsParts, MCA::KeepAsParts) |
         Slic3r::only_if(placeOnCut && (keepMode == 0 || keepMode == 1), MCA::PlaceOnCutUpper) |
         Slic3r::only_if(placeOnCut && (keepMode == 0 || keepMode == 2), MCA::PlaceOnCutLower);
}
// Plater::apply_cut_object_to_model for the in-place object list: the cut
// results are appended as NEW objects (placed side by side so the pieces do
// not overlap, each resting on the bed, on the plate that held the cut
// object) and the original is deleted. Replacing the original in place would
// be invisible to the whole-scene undo snapshot, which keeps surviving
// objects untouched. Returns the index of the first new object, or -1.
int replaceObjectWithCutResults(ProjectService &svc, int objectIndex,
                                const Slic3r::ModelObjectPtrs &results)
{
  Slic3r::Model *model = svc.rawModel();
  if (!model || objectIndex < 0 || size_t(objectIndex) >= model->objects.size())
    return -1;
  OWzx::PartPlateList *plates = svc.plateListMut();
  int homePlate = -1;
  if (plates && plates->plateCount() > 0)
  {
    for (int pi = 0; pi < plates->plateCount() && homePlate < 0; ++pi)
    {
      OWzx::PartPlate *candidate = plates->plate(pi);
      if (!candidate)
        continue;
      for (const auto &pair : candidate->objToInstanceSet())
        if (pair.first == objectIndex)
        {
          homePlate = pi;
          break;
        }
    }
    if (homePlate < 0)
      homePlate = plates->currentPlateIndex();
  }
  const int oldCount = int(model->objects.size());
  double shift = 0.0;
  int firstNew = -1;
  for (Slic3r::ModelObject *result : results)
  {
    if (!result || result->volumes.empty())
      continue;
    Slic3r::ModelObject *added = model->add_object(*result);
    if (!added)
      continue;
    if (shift > 0.0 && !added->instances.empty())
      added->instances.front()->set_offset(added->instances.front()->get_offset() + Slic3r::Vec3d(shift, 0.0, 0.0));
    added->invalidate_bounding_box();
    added->ensure_on_bed();
    shift += added->instance_bounding_box(0).size().x() + 5.0;
    const int idx = int(model->objects.size()) - 1;
    if (firstNew < 0)
      firstNew = idx;
    if (plates && homePlate >= 0)
      if (OWzx::PartPlate *plate = plates->plate(homePlate))
        plate->addInstance(idx, 0);
  }
  if (firstNew < 0)
    return -1;
  if (!svc.deleteObject(objectIndex))
  {
    // Roll the appended pieces back so a refused delete leaves the scene as it was.
    while (int(model->objects.size()) > oldCount)
      model->delete_object(model->objects.size() - 1);
    if (plates)
      for (int pi = 0; pi < plates->plateCount(); ++pi)
        if (OWzx::PartPlate *plate = plates->plate(pi))
        {
          std::set<std::pair<int, int>> keep;
          for (const auto &pair : plate->objToInstanceSet())
            if (pair.first < oldCount)
              keep.insert(pair);
          plate->clearInstances();
          for (const auto &pair : keep)
            plate->addInstance(pair.first, pair.second);
        }
    svc.syncObjectMetadataMirrors();
    return -1;
  }
  // deleteObject shifted every higher index (and the plate membership) down.
  return firstNew - 1;
}
} // namespace
int ProjectService::cutObject(int objectIndex, int axis, double position, int keepMode,
                              bool placeOnCut, bool cutAsParts)
{
  // FB-R4-04: the former bare cut_mesh implementation ignored the instance
  // transform, left the uncut original in place for "keep upper", spawned an
  // empty mock object for "keep lower" and appended parts outside every
  // plate. The axis-aligned cut is exactly the upstream plane cut with a
  // zero tilt (see cutObjectWithRotation), so share that single code path.
  return cutObjectWithRotation(objectIndex, axis, position, 0.f, 0.f, 0.f, keepMode,
                               placeOnCut, cutAsParts);
}
int ProjectService::cutObjectWithGroove(int objectIndex, int axis, double position, int keepMode,
                                            float grooveDepth, float grooveWidth, float grooveFlapsAngle, float grooveAngle)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return -1;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty())
    return -1;

  try
  {
    // Build the cut_matrix: translation to cut plane position + rotation aligning cut axis with Z
    // The Cut class expects a transform that maps the model into a space where the cut
    // happens at z=0 in the XY plane.
    // For groove cut: cut_matrix = translation(position along cut axis) * rotation(axis->Z)
    // rotation_m (second param to perform_with_groove) is just the rotation part.

    using Vec3d = Eigen::Matrix<double, 3, 1, Eigen::DontAlign>;

    // Build rotation: align the cut axis with Z
    Slic3r::Transform3d rotation_m = Slic3r::Transform3d::Identity();
    Vec3d cut_translation = Vec3d::Zero();

    if (axis == 0)
    {
      // X axis: rotate Y by -90 degrees so X->Z
      rotation_m = Eigen::AngleAxisd(-M_PI / 2.0, Vec3d::UnitY()) * Slic3r::Transform3d::Identity();
      cut_translation = Vec3d(position, 0.0, 0.0);
    }
    else if (axis == 1)
    {
      // Y axis: rotate X by +90 degrees so Y->Z
      rotation_m = Eigen::AngleAxisd(M_PI / 2.0, Vec3d::UnitX()) * Slic3r::Transform3d::Identity();
      cut_translation = Vec3d(0.0, position, 0.0);
    }
    else
    {
      // Z axis: no rotation needed, cut at z=position
      rotation_m = Slic3r::Transform3d::Identity();
      cut_translation = Vec3d(0.0, 0.0, position);
    }

    // cut_matrix = translation to cut position * rotation (aligns cut axis with Z)
    // This follows upstream: get_cut_matrix() = translation_transform(cut_center_offset) * m_rotation_m
    Slic3r::Transform3d cut_matrix;
    cut_matrix = Eigen::Translation3d(cut_translation) * rotation_m;

    // Build attributes based on keepMode: 0=all, 1=upper, 2=lower
    // Follow upstream pattern: only_if(condition, enum) to build bitmask
    using MCA = Slic3r::ModelObjectCutAttribute;
    Slic3r::ModelObjectCutAttributes attributes =
        Slic3r::only_if(keepMode == 0 || keepMode == 1, MCA::KeepUpper) |
        Slic3r::only_if(keepMode == 0 || keepMode == 2, MCA::KeepLower) |
        MCA::KeepAsParts;

    // Build Groove struct (对齐上游 Cut::Groove)
    Slic3r::Cut::Groove groove;
    groove.depth = grooveDepth;
    groove.width = grooveWidth;
    groove.flaps_angle = grooveFlapsAngle;
    groove.angle = grooveAngle;
    groove.depth_init = grooveDepth;
    groove.width_init = grooveWidth;
    groove.flaps_angle_init = grooveFlapsAngle;
    groove.angle_init = grooveAngle;
    groove.depth_tolerance = 0.1f;
    groove.width_tolerance = 0.1f;

    // Validate groove: flaps_width must not exceed groove.width
    // (对齐上游 has_valid_groove check)
    const float flaps_width = (grooveFlapsAngle > 0.001f)
        ? -2.0f * grooveDepth / std::tan(grooveFlapsAngle)
        : 0.0f;
    if (flaps_width > grooveWidth)
    {
      qDebug() << "cutObjectWithGroove: invalid groove - flaps_width" << flaps_width
               << "> groove.width" << grooveWidth;
      return -1;
    }

    // Use instance 0 (single instance model)
    const int instance_idx = 0;

    // Perform the groove cut (对齐上游 perform_cut → cut.perform_with_groove).
    // 8b93cc5df: perform_with_groove gained groove_count/groove_gap/m_radius
    // (upstream GLGizmoCut.cpp:2562). A single centered groove reproduces the
    // previous single-groove behaviour (gap is unused at count==1); the
    // radius mirrors the gizmo's m_radius = box.radius() bounding sphere
    // (GLGizmoCut.cpp:1916).
    Slic3r::Cut cut(obj, instance_idx, cut_matrix, attributes);
    const float objectRadius =
        float(obj->instance_bounding_box(instance_idx).radius());
    const Slic3r::ModelObjectPtrs &new_objects = cut.perform_with_groove(
        groove, rotation_m, /*groove_count=*/1, /*groove_gap=*/0.f,
        objectRadius, /*keep_as_parts=*/false);

    if (new_objects.empty())
      return -1;

    // Same result handling as the plane cut (new objects + delete original).
    const int newObjectIdx = replaceObjectWithCutResults(*this, objectIndex, new_objects);
    if (newObjectIdx >= 0)
      syncTransformsFromModel();
    return newObjectIdx;
  }
  catch (const std::exception &e)
  {
    qDebug() << "cutObjectWithGroove failed for object" << objectIndex << ":" << e.what();
    return -1;
  }
}

bool ProjectService::mirrorObject(int objectIndex, int axis)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->instances.empty())
    return false;

  try
  {
    // Toggle mirror on the specified axis (0=X, 1=Y, 2=Z)
    const Slic3r::Axis axes[] = {Slic3r::X, Slic3r::Y, Slic3r::Z};
    if (axis < 0 || axis > 2)
      return false;
    auto *inst = obj->instances.front();
    // Mirror about the object's own bounding-box centre, not about the
    // instance origin: imported meshes are not centred on the instance origin
    // (Block20XY sits at local 0..20), so flipping the sign alone reflected
    // the whole object across its origin -- it jumped by up to one object
    // size and out of the plate. Upstream Selection::mirror pivots on the
    // selection centre and keeps the object on the bed (ensure_on_bed for a
    // Z flip): keep the world bbox centre in X/Y and the bbox bottom in Z.
    const Slic3r::BoundingBoxf3 before = obj->instance_bounding_box(0);
    const double current = inst->get_mirror(axes[axis]);
    inst->set_mirror(axes[axis], -current); // Toggle: 1→-1 or -1→1
    const Slic3r::BoundingBoxf3 after = obj->instance_bounding_box(0);
    if (before.defined && after.defined)
    {
      const Slic3r::Vec3d beforeCenter = before.center();
      const Slic3r::Vec3d afterCenter = after.center();
      inst->set_offset(inst->get_offset() + Slic3r::Vec3d(beforeCenter.x() - afterCenter.x(),
                                                         beforeCenter.y() - afterCenter.y(),
                                                         before.min.z() - after.min.z()));
    }
    return true;
  }
  catch (const std::exception &e)
  {
    qDebug() << "mirror failed for object" << objectIndex << ":" << e.what();
    return false;
  }
}

bool ProjectService::meshBooleanVolumes(int srcObjectIndex, int srcVolumeIndex,
                                        int toolObjectIndex, int toolVolumeIndex,
                                        int operation, bool deleteToolVolume, bool keepPainting)
{
  if (!model_)
    return false;
  if (srcObjectIndex < 0 || size_t(srcObjectIndex) >= model_->objects.size()
      || toolObjectIndex < 0 || size_t(toolObjectIndex) >= model_->objects.size())
    return false;
  Slic3r::ModelObject *srcObj = model_->objects[size_t(srcObjectIndex)];
  Slic3r::ModelObject *toolObj = model_->objects[size_t(toolObjectIndex)];
  if (!srcObj || !toolObj)
    return false;
  if (srcVolumeIndex < 0 || size_t(srcVolumeIndex) >= srcObj->volumes.size()
      || toolVolumeIndex < 0 || size_t(toolVolumeIndex) >= toolObj->volumes.size())
    return false;
  Slic3r::ModelVolume *srcVol = srcObj->volumes[size_t(srcVolumeIndex)];
  Slic3r::ModelVolume *toolVol = toolObj->volumes[size_t(toolVolumeIndex)];
  if (!srcVol || !toolVol || !srcVol->is_model_part() || !toolVol->is_model_part())
    return false;

  try
  {
    // Pin save_painting (GLGizmoMeshBoolean.cpp:220-230): capture before
    // the boolean, in trafo space; restored onto the result volume below
    // (src always, tool only for union/intersection).
    std::optional<Slic3r::TriangleSelector::SavedPainting> savedSrc, savedTool;
    if (keepPainting)
    {
      savedSrc = srcVol->save_painting();
      if (savedSrc)
        savedSrc->mesh.transform(srcVol->get_matrix());
      savedTool = toolVol->save_painting();
      if (savedTool)
        savedTool->mesh.transform(toolVol->get_matrix());
    }

    // Pin gizmo frames: each operand mesh transformed by its VOLUME matrix
    // only (GLGizmoMeshBoolean.cpp m_src.trafo/m_tool.trafo assignment) --
    // object-local frames, instance transforms not baked in.
    Slic3r::TriangleMesh srcMesh(srcVol->mesh());
    srcMesh.transform(srcVol->get_matrix());
    Slic3r::TriangleMesh toolMesh(toolVol->mesh());
    toolMesh.transform(toolVol->get_matrix());
    if (srcMesh.its.indices.empty() || toolMesh.its.indices.empty())
      return false;

    if (operation == 1) {
      Slic3r::MeshBoolean::minus(srcMesh, toolMesh);
    } else if (operation == 0) {
      Slic3r::its_merge(srcMesh.its, toolMesh.its);
      Slic3r::MeshBoolean::self_union(srcMesh);
    } else {
      Slic3r::MeshBoolean::cgal::intersect(srcMesh, toolMesh);
    }
    if (srcMesh.its.indices.empty())
      return false;

    // Pin generate_new_volume: append the result as a new volume carrying
    // the source volume's name+" - <op>", config, type and material, then
    // swap-delete the old source volume (other volumes/instances stay).
    const char *suffix = operation == 0 ? "union" : (operation == 1 ? "difference" : "intersection");
    const std::string resultName = srcVol->name + " - " + suffix;
    const Slic3r::ModelVolumeType resultType = srcVol->type();
    const auto resultMaterial = srcVol->material_id();
    Slic3r::ModelVolume *newVol = srcObj->add_volume(std::move(srcMesh));
    if (!newVol)
      return false;
    newVol->name = resultName;
    newVol->config.assign_config(srcVol->config);
    newVol->set_type(resultType);
    newVol->set_material_id(resultMaterial);
    newVol->set_new_unique_id();
    if (savedSrc)
      newVol->restore_painting(*savedSrc, true);
    if (operation != 1 && savedTool)
      newVol->restore_painting(*savedTool, true);

    const auto indexOfVolume = [](const Slic3r::ModelObject *obj, const Slic3r::ModelVolume *vol) {
      for (int i = 0; i < int(obj->volumes.size()); ++i)
        if (obj->volumes[size_t(i)] == vol)
          return i;
      return -1;
    };
    const auto swapDeleteVolume = [&indexOfVolume](Slic3r::ModelObject *obj, Slic3r::ModelVolume *vol) {
      const int idx = indexOfVolume(obj, vol);
      if (idx < 0)
        return;
      std::swap(obj->volumes[size_t(idx)], obj->volumes.back());
      obj->delete_volume(obj->volumes.size() - 1);
    };

    int adjustedSrc = srcObjectIndex;
    bool toolObjectDeleted = false;
    if (deleteToolVolume)
    {
      const bool sameObject = toolObj == srcObj;
      swapDeleteVolume(toolObj, toolVol);
      if (toolObj->volumes.empty())
      {
        // Last volume gone -- the tool object itself goes (pin
        // delete_from_model_and_list on the volume item).
        model_->delete_object(size_t(toolObjectIndex));
        toolObjectDeleted = true;
        if (toolObjectIndex >= 0 && toolObjectIndex < objectNames_.size())
        {
          objectNames_.removeAt(toolObjectIndex);
          objectModuleNames_.removeAt(toolObjectIndex);
          objectPrintableStates_.removeAt(toolObjectIndex);
          objectVisibleStates_.removeAt(toolObjectIndex);
          objectPositions_.removeAt(toolObjectIndex);
          objectRotations_.removeAt(toolObjectIndex);
          objectScales_.removeAt(toolObjectIndex);
          m_mockObjectOverrides.remove(toolObjectIndex);
          m_mockLayerRanges.remove(toolObjectIndex);
          modelCount_ = objectNames_.size();
          if (m_plateList) {
            for (int pi = 0; pi < m_plateList->plateCount(); ++pi) {
              OWzx::PartPlate *p = m_plateList->plate(pi);
              if (!p) continue;
              std::set<std::pair<int,int>> rebuilt;
              for (const auto &pair : p->objToInstanceSet()) {
                if (pair.first == toolObjectIndex) continue;
                int adj = pair.first > toolObjectIndex ? pair.first - 1 : pair.first;
                if (adj >= 0 && adj < modelCount_)
                  rebuilt.insert({adj, pair.second});
              }
              p->clearInstances();
              for (const auto &pair : rebuilt)
                p->addInstance(pair.first, pair.second);
            }
          }
          if (toolObjectIndex < srcObjectIndex)
            --adjustedSrc;
        }
        (void) sameObject;
      }
    }
    swapDeleteVolume(srcObj, srcVol);
    (void) adjustedSrc;

    emit projectChanged();
    if (toolObjectDeleted)
      emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);
    return true;
  }
  catch (const std::exception &e)
  {
    qWarning() << "meshBooleanVolumes failed:" << e.what();
    return false;
  }
}

bool ProjectService::canMeshBoolean(int objectIndex) const
{
  // X3: upstream can_mesh_boolean (GUI_ObjectList.cpp:3595-3603) — the
  // selected object should be multi mesh: more than one volume, or a single
  // volume that is splittable (is_splittable caches its expensive mesh scan
  // on the ModelVolume, Model.cpp:2600-2607).
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty())
    return false;
  if (obj->volumes.size() > 1)
    return true;
  const auto *vol = obj->volumes.front();
  return vol && vol->is_splittable();
}

int ProjectService::booleanCombineObjectVolumes(int objectIndex)
{
  // X3: port of the upstream part-menu "Mesh boolean" backend
  // ObjectList::boolean (GUI_ObjectList.cpp:3294-3363): combine every volume
  // of ONE object into a single mesh through the real CSG union
  // (Plater::combine_mesh_fff, Plater.cpp:18461-18543), create a NEW
  // single-part object with the old object's name + config, replace the old
  // object with it (result appended at the model tail like the upstream
  // add_object_to_list call). Snapshot/undo + selection tail live on the
  // EditorViewModel side, mirroring the merge(false) wiring.
  if (loading_)
  {
    lastError_ = tr("加载中，无法执行网格布尔");
    emit projectChanged();
    return -1;
  }

  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
  {
    lastError_ = tr("网格布尔失败：对象索引无效");
    emit projectChanged();
    return -1;
  }
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || !canMeshBoolean(objectIndex))
  {
    lastError_ = tr("网格布尔失败：对象不满足布尔条件（多部件或可分裂部件）");
    emit projectChanged();
    return -1;
  }

  try
  {
    // ── Plater::combine_mesh_fff(*object, -1) ──
    Slic3r::TriangleMesh combined;
    std::vector<Slic3r::csg::CSGPart> csgmesh;
    csgmesh.reserve(2 * obj->volumes.size());
    Slic3r::csg::model_to_csgmesh(*obj, Slic3r::Transform3d::Identity(),
                                  std::back_inserter(csgmesh),
                                  Slic3r::csg::mpartsPositive | Slic3r::csg::mpartsNegative);
    const auto fail = Slic3r::csg::check_csgmesh_booleans(
        Slic3r::Range{std::begin(csgmesh), std::end(csgmesh)});
    if (std::get<0>(fail) == Slic3r::csg::BooleanFailReason::OK)
    {
      try
      {
        auto meshPtr = Slic3r::csg::perform_csgmesh_booleans_mcut(
            Slic3r::Range{std::begin(csgmesh), std::end(csgmesh)});
        if (meshPtr)
          combined = Slic3r::MeshBoolean::mcut::mcut_to_triangle_mesh(*meshPtr);
      }
      catch (...)
      {
        // Upstream swallows mcut failures and falls back to the soup merge
        // below (Plater.cpp:18497-18512; the CGAL retry is #if 0 upstream).
      }
    }
    if (combined.empty())
    {
      // Upstream fallback: only positive parts kept as a plain merge
      // (Plater.cpp:18520-18528).
      for (const Slic3r::ModelVolume *v : obj->volumes)
        if (v->is_model_part())
        {
          Slic3r::TriangleMesh volMesh(v->mesh());
          volMesh.transform(v->get_matrix(), true);
          combined.merge(volMesh);
        }
    }
    if (combined.empty())
    {
      lastError_ = tr("网格布尔失败：合并网格为空");
      emit projectChanged();
      return -1;
    }
    if (obj->instances.empty())
    {
      lastError_ = tr("网格布尔失败：对象没有实例");
      emit projectChanged();
      return -1;
    }
    // instance_id == -1 branch: bake every instance transform into the mesh
    // (Plater.cpp:18532-18539).
    {
      Slic3r::TriangleMesh volsMesh(std::move(combined));
      combined = Slic3r::TriangleMesh();
      for (const Slic3r::ModelInstance *i : obj->instances)
      {
        Slic3r::TriangleMesh m(volsMesh);
        m.transform(i->get_matrix(), true);
        combined.merge(m);
      }
    }

    // ── New single-part object carrying the old object's name + config
    // (GUI_ObjectList.cpp:3326-3333), re-anchored like upstream
    // (:3355-3360). ──
    const int oldCount = int(model_->objects.size());
    Slic3r::ModelObject *newObj = model_->add_object();
    newObj->name = obj->name;
    newObj->config.assign_config(obj->config);
    if (newObj->instances.empty())
      newObj->add_instance();
    newObj->add_volume(std::move(combined));
    newObj->ensure_on_bed();
    newObj->center_around_origin();
    newObj->translate_instances(-newObj->origin_translation);
    newObj->origin_translation = Slic3r::Vec3d::Zero();

    // Object-scoped mirrors follow the real-Model removal exactly like
    // ProjectService::deleteObject: save the OLD object-level entries first
    // (they transfer to the combined object), shift the stores down over the
    // removed index, then re-attach at the tail index. Per-volume overrides
    // are dropped — per-part settings do not survive the upstream combine.
    const int newCount = oldCount - 1;
    QHash<QString, QVariant> oldOverrides = m_mockObjectOverrides.value(objectIndex);
    QList<MockLayerRange> oldRanges = m_mockLayerRanges.value(objectIndex);

    model_->delete_object(size_t(objectIndex));

    {
      QHash<int, QList<MockLayerRange>> shiftedRanges;
      for (auto it = m_mockLayerRanges.constBegin(); it != m_mockLayerRanges.constEnd(); ++it)
      {
        if (it.key() == objectIndex) continue;
        shiftedRanges[(it.key() > objectIndex) ? it.key() - 1 : it.key()] = it.value();
      }
      m_mockLayerRanges = shiftedRanges;

      QHash<int, QHash<QString, QVariant>> shiftedOverrides;
      for (auto it = m_mockObjectOverrides.constBegin(); it != m_mockObjectOverrides.constEnd(); ++it)
      {
        if (it.key() == objectIndex) continue;
        shiftedOverrides[(it.key() > objectIndex) ? it.key() - 1 : it.key()] = it.value();
      }
      m_mockObjectOverrides = shiftedOverrides;

      QHash<int, QHash<QString, QVariant>> shiftedVolOverrides;
      for (auto it = m_mockVolumeOverrides.constBegin(); it != m_mockVolumeOverrides.constEnd(); ++it)
      {
        const int objKey = it.key() >> 16;
        if (objKey == objectIndex) continue;
        const int adjusted = (objKey > objectIndex) ? objKey - 1 : objKey;
        shiftedVolOverrides[(adjusted << 16) | (it.key() & 0xFFFF)] = it.value();
      }
      m_mockVolumeOverrides = shiftedVolOverrides;
    }

    // Combined object sits at the model tail (upstream
    // add_object_to_list(m_objects->size() - 1)). After add(N+1) + delete(N)
    // the appended object rests at index oldCount - 1.
    const int newIndex = newCount;
    if (!oldOverrides.isEmpty())
      m_mockObjectOverrides.insert(newIndex, oldOverrides);
    if (!oldRanges.isEmpty())
      m_mockLayerRanges.insert(newIndex, oldRanges);

    // Plate instance membership follows the moved object index.
    if (m_plateList)
    {
      for (int pi = 0; pi < m_plateList->plateCount(); ++pi)
      {
        OWzx::PartPlate *p = m_plateList->plate(pi);
        if (!p) continue;
        std::set<std::pair<int, int>> rebuilt;
        bool touched = false;
        for (const auto &pair : p->objToInstanceSet())
        {
          if (pair.first == objectIndex)
          {
            rebuilt.insert({newIndex, pair.second});
            touched = true;
            continue;
          }
          const int adj = pair.first > objectIndex ? pair.first - 1 : pair.first;
          rebuilt.insert({adj, pair.second});
        }
        if (touched)
        {
          p->clearInstances();
          for (const auto &pair : rebuilt)
            p->addInstance(pair.first, pair.second);
        }
      }
      emit plateDataLoaded(m_plateList->plateCount());
    }

    // S5: single converged mirror rebuild (names/positions/counts follow the
    // real Model tail-append + removal).
    syncTransformsFromModel();
    syncObjectMetadataMirrors();
    lastError_.clear();
    emit projectChanged();
    return newIndex;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("网格布尔失败：%1").arg(QString::fromLatin1(ex.what()));
    emit projectChanged();
    return -1;
  }
}

bool ProjectService::drillObject(int objectIndex, float radius, float depth, int shape, int direction, bool oneLayerOnly)
{
  if (!model_)
    return false;
  if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;

  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty())
    return false;

  try
  {
    // Collect source mesh from first model_part volume (对齐上游 GLGizmoDrill)
    Slic3r::ModelVolume *srcVol = nullptr;
    for (auto *vol : obj->volumes)
    {
      if (vol->is_model_part())
      {
        srcVol = vol;
        break;
      }
    }
    if (!srcVol)
      return false;

    // Get the volume's mesh (with its transform applied)
    Slic3r::TriangleMesh srcMesh(srcVol->mesh().its);

    // Clean up source mesh (对齐上游 its_merge_vertices + its_remove_degenerate_faces)
    Slic3r::its_merge_vertices(srcMesh.its);
    Slic3r::its_remove_degenerate_faces(srcMesh.its);
    Slic3r::its_compactify_vertices(srcMesh.its);

    if (srcMesh.its.indices.empty())
      return false;

    // Create drill tool mesh (对齐上游 GLGizmoDrill constructor: its_make_cylinder for all shapes)
    // Upstream uses the same its_make_cylinder with different angular resolution:
    //   Circle: 2*PI/16, Square: 2*PI/4, Triangle: 2*PI/3
    double angle = 2.0 * M_PI / 16.0;
    switch (shape)
    {
    case 1: angle = 2.0 * M_PI / 3.0; break;  // Triangle
    case 2: angle = 2.0 * M_PI / 4.0; break;  // Square
    default: break; // Circle (16 segments)
    }

    indexed_triangle_set drill_its = Slic3r::its_make_cylinder(1.0, 1.0, angle);
    Slic3r::TriangleMesh drillMesh(drill_its);

    // Compute bounding box to determine drill position
    const auto bb = srcMesh.bounding_box();
    const double topZ = bb.max.z();

    // Position the drill at top-center of the object, drilling downward (-Z)
    // (对齐上游 feature_matrix_world construction, simplified without raycasting hit point)
    const double guard = 100.0; // 对齐上游 depth_scale_factor
    const double drillDepth = oneLayerOnly ? 2.0 : static_cast<double>(depth);

    // Build feature matrix in local volume space (对齐上游 GLGizmoDrill::gizmo_event)
    // The drill mesh unit cylinder is 1x1, so we scale by (radius, radius, drillDepth + guard)
    // and position at (center_x, center_y, topZ + guard) pointing down (-Z)
    const double cx = (bb.min.x() + bb.max.x()) * 0.5;
    const double cy = (bb.min.y() + bb.max.y()) * 0.5;

    // Direction handling (对齐上游 GLGizmoDrill::getDirection):
    // direction 0 = Normal (surface normal, simplified to -Z here)
    // direction 1 = Parallel to platform (horizontal, simplified to -Y here)
    // direction 2 = Perpendicular to screen (not applicable without camera, use -Z)
    Slic3r::Vec3d drillNormal = Slic3r::Vec3d::UnitZ(); // Drill direction (+Z = down into object)
    Slic3r::Vec3d drillPos(cx, cy, topZ);

    if (direction == 1)
    {
      // Parallel to platform: horizontal drill from the side
      drillNormal = Slic3r::Vec3d::UnitY();
      drillPos = Slic3r::Vec3d(bb.max.x(), (bb.min.y() + bb.max.y()) * 0.5, (bb.min.z() + bb.max.z()) * 0.5);
    }
    // direction 0 and 2 both drill vertically (simplified)

    // The drill mesh is along Z-axis; we rotate it to align with drill direction
    // (对齐上游 Eigen::Quaternion::FromTwoVectors(Vec3d::UnitZ(), -n_world))
    Eigen::Quaterniond rot = Eigen::Quaterniond::FromTwoVectors(Eigen::Vector3d::UnitZ(), -drillNormal);

    // Transform: translate to drill position + guard offset along drill direction,
    // then rotate to align with drill normal, then scale to desired radius/depth
    // (对齐上游 feature_matrix_world construction)
    const Slic3r::Transform3d featureMatrix =
      Slic3r::Geometry::translation_transform(drillPos + drillNormal * guard) *
      rot *
      Slic3r::Geometry::scale_transform(Slic3r::Vec3d(static_cast<double>(radius), static_cast<double>(radius), drillDepth + guard));

    // Transform drill mesh by feature matrix (对齐 upstream temp_tool_mesh.transform(feature_matrix_local))
    drillMesh.transform(featureMatrix);

    // Phase 137 (CGAL-03): perform CGAL boolean subtraction via MeshBoolean::minus
    // (drillMesh subtracted from the source mesh). Phase 136 patched MeshBoolean
    // for CGAL 5.4 compat.
    Slic3r::MeshBoolean::minus(srcMesh, drillMesh);

    // Write the drilled result back to the source volume.
    srcVol->set_mesh(std::move(srcMesh));
    srcVol->set_new_unique_id();
    return true; // Phase 141 / DEBT-03 — fix MSVC C4715 (success path had no return).
  }
  catch (const std::exception &e)
  {
    qWarning() << "drillObject failed for object" << objectIndex << ":" << e.what();
    return false;
  }
}

void ProjectService::syncTransformsFromModel()
{
  if (!model_)
    return;
  for (int i = 0; i < objectNames_.size() && i < objectPositions_.size(); ++i)
  {
    if (size_t(i) < model_->objects.size() && model_->objects[size_t(i)])
    {
      objectPositions_[i] = objectPosition(i);
      objectRotations_[i] = objectRotation(i);
      objectScales_[i] = objectScale(i);
    }
  }
}

bool ProjectService::fixMesh(int objectIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("修复失败：对象索引无效");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size())
  {
    lastError_ = tr("修复失败：模型对象无效");
    return false;
  }
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
  {
    lastError_ = tr("修复失败：模型对象无效");
    return false;
  }
  for (auto *vol : obj->volumes)
  {
    if (vol)
    {
      // Phase 129 (POLISH-03): real mesh repair via admesh-layer its_* functions
      // (TriangleMesh.hpp:209 its_merge_vertices + :212 its_remove_degenerate_faces).
      // The former code was a no-op copy (set_mesh(move(copy))) that did not repair.
      Slic3r::TriangleMesh m = vol->mesh();
      Slic3r::its_merge_vertices(m.its);
      Slic3r::its_remove_degenerate_faces(m.its);
      vol->set_mesh(std::move(m));
    }
  }
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::subdivideObject(int objectIndex, int volumeIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid subdivision target");
    return false;
  }

  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  std::vector<Slic3r::ModelVolume *> selectedVolumes;
  if (volumeIndex >= 0) {
    if (size_t(volumeIndex) >= object->volumes.size() || !object->volumes[size_t(volumeIndex)]) {
      lastError_ = tr("Invalid subdivision part");
      return false;
    }
    selectedVolumes.push_back(object->volumes[size_t(volumeIndex)]);
  } else {
    selectedVolumes.assign(object->volumes.cbegin(), object->volumes.cend());
  }

  try {
    std::vector<std::pair<Slic3r::ModelVolume *, Slic3r::TriangleMesh>> replacements;
    replacements.reserve(selectedVolumes.size());
    for (Slic3r::ModelVolume *volume : selectedVolumes) {
      if (!volume || volume->mesh().empty())
        continue;
      bool ok = false;
      Slic3r::TriangleMesh subdivided = Slic3r::TriangleMeshDeal::smooth_triangle_mesh(volume->mesh(), ok);
      if (!ok) {
        lastError_ = tr("Mesh subdivision requires a repaired mesh");
        return false;
      }
      replacements.emplace_back(volume, std::move(subdivided));
    }
    if (replacements.empty()) {
      lastError_ = tr("No printable mesh is available for subdivision");
      return false;
    }
    for (auto &replacement : replacements) {
      replacement.first->set_mesh(std::move(replacement.second));
      replacement.first->calculate_convex_hull();
      replacement.first->invalidate_convex_hull_2d();
      replacement.first->set_new_unique_id();
    }
    object->invalidate_bounding_box();
    object->ensure_on_bed();
    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    return true;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
}


// ── v5.13 gap-closure: discrete AdvancedCut connector pins ─────────────────
// 对齐上游 GLGizmoAdvancedCut 的 connector 系统。上游的网格生成器
// apply_cut_connectors 位于 GUI 层（不参与编译），此处是其移植：
// cut_connectors（CutConnector 列表）→ NEGATIVE_VOLUME（cut_info 置位）→
// Cut::perform_with_plane 内部 process_connector_cut 消费（两半各生成孔/凸台）。

int ProjectService::objectCutConnectorCount(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return 0;
  return int(model_->objects[size_t(objectIndex)]->cut_connectors.size());
}

QVariantList ProjectService::objectCutConnectors(int objectIndex) const
{
  QVariantList result;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return result;
  const Slic3r::CutConnectors &cs = model_->objects[size_t(objectIndex)]->cut_connectors;
  result.reserve(int(cs.size()));
  for (const Slic3r::CutConnector &c : cs) {
    QVariantMap m;
    m.insert(QStringLiteral("px"), c.pos.x());
    m.insert(QStringLiteral("py"), c.pos.y());
    m.insert(QStringLiteral("pz"), c.pos.z());
    m.insert(QStringLiteral("radius"), c.radius);
    m.insert(QStringLiteral("height"), c.height);
    const Slic3r::Vec3d n = (c.rotation_m * Slic3r::Vec3d::UnitZ()).normalized();
    m.insert(QStringLiteral("nx"), n.x());
    m.insert(QStringLiteral("ny"), n.y());
    m.insert(QStringLiteral("nz"), n.z());
    result.append(m);
  }
  return result;
}

bool ProjectService::addCutConnector(int objectIndex, double px, double py, double pz,
                                         float radius, float height,
                                         int type, int style, int shape, int axis)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return false;
  }
  if (radius <= 0.f || height <= 0.f) {
    lastError_ = tr("Connector radius/height must be positive");
    return false;
  }
  // Connector Z axis aligns to the cut-axis normal (mesh-local). Rotation via
  // quaternion Z→normal（同 Hollowing::to_mesh 的定向方式）.
  const Slic3r::Vec3d normal = axis == 0 ? Slic3r::Vec3d::UnitX()
                                          : (axis == 1 ? Slic3r::Vec3d::UnitY() : Slic3r::Vec3d::UnitZ());
  const Eigen::Quaterniond q = Eigen::Quaterniond::FromTwoVectors(Slic3r::Vec3d::UnitZ(), normal);
  Slic3r::CutConnector connector;
  connector.pos = Slic3r::Vec3d(px, py, pz);
  connector.rotation_m = q * Slic3r::Transform3d::Identity();
  connector.radius = radius;
  connector.height = height;
  connector.radius_tolerance = 0.f;
  connector.height_tolerance = 0.1f;  // upstream default
  connector.z_angle = 0.f;
  // 0632 枚举只有 Plug/Dowel；UI 的 type=2（Snap）收敛为 Dowel（枚举安全）。
  const int safeType = (type == 0) ? 0 : 1;
  connector.attribs = Slic3r::CutConnectorAttributes(
      static_cast<Slic3r::CutConnectorType>(safeType),
      static_cast<Slic3r::CutConnectorStyle>(style == 0 ? 0 : 1),
      static_cast<Slic3r::CutConnectorShape>(shape));
  model_->objects[size_t(objectIndex)]->cut_connectors.push_back(connector);
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::clearCutConnectors(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return false;
  }
  model_->objects[size_t(objectIndex)]->cut_connectors.clear();
  lastError_.clear();
  emit projectChanged();
  return true;
}

int ProjectService::applyCutConnectorsInModel(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return 0;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (obj->cut_connectors.empty())
    return 0;
  try {
    using Slic3r::CutConnectorShape;
    int applied = 0;
    for (const Slic3r::CutConnector &connector : obj->cut_connectors) {
      // 对齐上游 GLGizmoCut3D::get_connector_mesh：按 shape 取 sectorCount，
      // 按 type/style 选 its_make_* 原型网格（单位 1x1，后经 scale 变换）。
      int sectorCount = 1;
      switch (connector.attribs.shape) {
      case CutConnectorShape::Triangle: sectorCount = 3; break;
      case CutConnectorShape::Square:   sectorCount = 4; break;
      case CutConnectorShape::Circle:   sectorCount = 360; break;
      case CutConnectorShape::Hexagon:  sectorCount = 6; break;
      default: break;
      }
      indexed_triangle_set its;
      if (connector.attribs.style == Slic3r::CutConnectorStyle::Prism)
        its = Slic3r::its_make_cylinder(1.0, 1.0, 2.0 * M_PI / double(sectorCount));
      else if (connector.attribs.type == Slic3r::CutConnectorType::Plug)
        its = Slic3r::its_make_frustum(1.0, 1.0, 2.0 * M_PI / double(sectorCount));
      else
        its = Slic3r::its_make_frustum_dowel(1.0, 1.0, sectorCount);
      Slic3r::TriangleMesh mesh(std::move(its));
      Slic3r::ModelVolume *vol = obj->add_volume(
          std::move(mesh), Slic3r::ModelVolumeType::NEGATIVE_VOLUME);
      if (!vol)
        continue;
      // 对齐上游变换：translation * rotation_m * rotZ(-z_angle) * scale(r,r,h)
      vol->set_transformation(
          Slic3r::Geometry::translation_transform(connector.pos)
          * connector.rotation_m
          * Slic3r::Geometry::rotation_transform(-double(connector.z_angle) * Slic3r::Vec3d::UnitZ())
          * Slic3r::Geometry::scale_transform(
                Slic3r::Vec3f(connector.radius, connector.radius, connector.height).cast<double>()));
      vol->cut_info = Slic3r::ModelVolume::CutInfo(
          connector.attribs.type, connector.radius_tolerance, connector.height_tolerance);
      vol->name = "Connector-" + std::to_string(size_t(applied) + 1);
      ++applied;
    }
    obj->cut_connectors.clear();
    lastError_.clear();
    return applied;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return 0;
  }
}

int ProjectService::cutObjectWithConnectors(int objectIndex, int axis, double position, int keepMode)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid cut target");
    return -1;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  try {
    // 先物化连接器（若有）。物化后的 NEGATIVE_VOLUME 由 perform_with_plane
    // 内部 process_connector_cut 消费。
    if (!obj->cut_connectors.empty())
      applyCutConnectorsInModel(objectIndex);

    // cut_matrix 构造与 cutObjectWithGroove 相同（axis → Z 对齐旋转 + 平移）。
    Slic3r::Transform3d rotation_m = Slic3r::Transform3d::Identity();
    Slic3r::Vec3d cut_translation = Slic3r::Vec3d::Zero();
    // The gizmo position is the offset from the object's bounding-box centre
    // (0.0 mm = through the middle, the panel default). Cut interprets the
    // plane relative to the instance origin, which is not the centre of the
    // mesh for objects whose volume carries an offset (a plane through the
    // origin then just grazed the bottom face and produced no lower part).
    const Slic3r::Vec3d centerRel =
        obj->instance_bounding_box(0).center() - obj->instances.front()->get_offset();
    if (axis == 0) {
      rotation_m = Eigen::AngleAxisd(-M_PI / 2.0, Slic3r::Vec3d::UnitY()) * Slic3r::Transform3d::Identity();
      cut_translation = Slic3r::Vec3d(centerRel.x() + position, 0.0, 0.0);
    } else if (axis == 1) {
      rotation_m = Eigen::AngleAxisd(M_PI / 2.0, Slic3r::Vec3d::UnitX()) * Slic3r::Transform3d::Identity();
      cut_translation = Slic3r::Vec3d(0.0, centerRel.y() + position, 0.0);
    } else {
      cut_translation = Slic3r::Vec3d(0.0, 0.0, centerRel.z() + position);
    }
    Slic3r::Transform3d cut_matrix = Eigen::Translation3d(cut_translation) * rotation_m;

    // Connector path: the place-on-cut / to-parts switches ride the
    // plain-cut chain only (the connector panel keeps its own flow).
    const Slic3r::ModelObjectCutAttributes attributes =
        planeCutAttributes(keepMode, false, false);
    const int instance_idx = 0;
    Slic3r::Cut cut(obj, instance_idx, cut_matrix, attributes);
    const Slic3r::ModelObjectPtrs &new_objects = cut.perform_with_plane();
    if (new_objects.empty())
      return -1;

    const int newObjectIdx = replaceObjectWithCutResults(*this, objectIndex, new_objects);
    if (newObjectIdx < 0)
    {
      if (lastError_.isEmpty())
        lastError_ = tr("Cut produced no geometry");
      return -1;
    }
    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    if (m_plateList)
      emit plateDataLoaded(m_plateList->plateCount());
    return newObjectIdx;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return -1;
  }
}

// Phase 240 (GIZ-04): plane cut with an interactively rotated cut plane.
// Upstream GLGizmoCut3D::get_cut_matrix (GLGizmoCut.cpp:3234-3253) composes
// translation(cut_center_offset) * m_rotation_m, where m_rotation_m is the
// user-rotated plane rotation. This port keeps the existing base axis
// alignment (axis -> +Z plane normal) and pre-multiplies the Euler XYZ tilt
// around the WORLD axes, so 0/0/0 reproduces the plain axis-aligned cut.
int ProjectService::cutObjectWithRotation(int objectIndex, int axis,
                                              double position,
                                              float rotX, float rotY, float rotZ,
                                              int keepMode, bool placeOnCut,
                                              bool cutAsParts)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid cut target");
    return -1;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  try {
    // Base axis alignment (same as cutObjectWithConnectors).
    Slic3r::Transform3d rotation_m = Slic3r::Transform3d::Identity();
    Slic3r::Vec3d cut_translation = Slic3r::Vec3d::Zero();
    // The gizmo position is the offset from the object's bounding-box centre
    // (0.0 mm = through the middle, the panel default). Cut interprets the
    // plane relative to the instance origin, which is not the centre of the
    // mesh for objects whose volume carries an offset (a plane through the
    // origin then just grazed the bottom face and produced no lower part).
    const Slic3r::Vec3d centerRel =
        obj->instance_bounding_box(0).center() - obj->instances.front()->get_offset();
    if (axis == 0) {
      rotation_m = Eigen::AngleAxisd(-M_PI / 2.0, Slic3r::Vec3d::UnitY()) * Slic3r::Transform3d::Identity();
      cut_translation = Slic3r::Vec3d(centerRel.x() + position, 0.0, 0.0);
    } else if (axis == 1) {
      rotation_m = Eigen::AngleAxisd(M_PI / 2.0, Slic3r::Vec3d::UnitX()) * Slic3r::Transform3d::Identity();
      cut_translation = Slic3r::Vec3d(0.0, centerRel.y() + position, 0.0);
    } else {
      cut_translation = Slic3r::Vec3d(0.0, 0.0, centerRel.z() + position);
    }

    // User tilt (Euler XYZ degrees around the world axes, upstream
    // m_rotation_m from the rotation grabbers).
    const float degToRad = float(M_PI) / 180.0f;
    Slic3r::Transform3d tilt = Slic3r::Transform3d::Identity();
    tilt *= Eigen::AngleAxisd(double(rotX * degToRad), Slic3r::Vec3d::UnitX());
    tilt *= Eigen::AngleAxisd(double(rotY * degToRad), Slic3r::Vec3d::UnitY());
    tilt *= Eigen::AngleAxisd(double(rotZ * degToRad), Slic3r::Vec3d::UnitZ());
    // rotation_m is Transform3d in this codebase's pattern (AngleAxis *
    // Identity), so compose via matrix product.
    const Slic3r::Transform3d plane_rotation = tilt * rotation_m;
    Slic3r::Transform3d cut_matrix = Eigen::Translation3d(cut_translation) * plane_rotation;

    const Slic3r::ModelObjectCutAttributes attributes =
        planeCutAttributes(keepMode, placeOnCut, cutAsParts);
    const int instance_idx = 0;
    Slic3r::Cut cut(obj, instance_idx, cut_matrix, attributes);
    const Slic3r::ModelObjectPtrs &new_objects = cut.perform_with_plane();
    if (new_objects.empty())
      return -1;

    const int newObjectIdx = replaceObjectWithCutResults(*this, objectIndex, new_objects);
    if (newObjectIdx < 0)
    {
      if (lastError_.isEmpty())
        lastError_ = tr("Cut produced no geometry");
      return -1;
    }
    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    if (m_plateList)
      emit plateDataLoaded(m_plateList->plateCount());
    return newObjectIdx;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return -1;
  }
}
