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
#include "core/services/project/CutContourSelection.h" // 5.2 B6: contour part selection
#include "core/services/project/CutGrooveProfile.h"    // has_valid_groove geometry gate
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include <libslic3r/AABBMesh.hpp> // has_valid_groove line/mesh probe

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
#include <functional>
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
#include <libslic3r/MeshRepair.hpp>  // 5.2 B5: MeshRepairStats for ModelVolume::repair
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
// B5-A: the header-side slot bound must track the engine constant exactly
// (the 8 named texture_displacement_facets_N fields, Model.hpp:928-936).
static_assert(kTextureDisplacementMaxLayers ==
                  int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS),
              "kTextureDisplacementMaxLayers must mirror the upstream slot count");

bool ProjectService::writePaintToModelVolume(int objectIndex, int volumeIndex,
                                                 PaintKind kind,
                                                 const Slic3r::TriangleSelector &selector,
                                                 int textureSlot)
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
    // Batch 4B: FuzzySkin paints into fuzzy_skin_facets (upstream
    // GLGizmoFuzzySkin.cpp commits through the same FacetsAnnotation path).
    case PaintKind::FuzzySkin: mv->fuzzy_skin_facets.set(selector); break;
    // B5-A: TextureDisplacement paints into the per-layer-slot mask
    // (upstream Model.hpp:928-949, GLGizmoTextureDisplacement paints the
    // active layer's slot selector into texture_displacement_facet(slot)).
    case PaintKind::TextureDisplacement:
      mv->texture_displacement_facet(clampedTextureSlot(textureSlot)).set(selector);
      break;
  }
  return true;
}

bool ProjectService::clearPaintOnModelVolume(int objectIndex, int volumeIndex,
                                                 PaintKind kind,
                                                 int textureSlot)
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
    case PaintKind::FuzzySkin: mv->fuzzy_skin_facets.reset(); break;
    // B5-A: reset only the targeted layer slot's mask (upstream
    // remove_texture_layer resets texture_displacement_facet(slot), never
    // the whole stack).
    case PaintKind::TextureDisplacement:
      mv->texture_displacement_facet(clampedTextureSlot(textureSlot)).reset();
      break;
  }
  return true;
}
namespace {
// Upstream plane-cut attributes for the gizmo's keep mode (0=both, 1=upper,
// 2=lower) plus the per-half After-cut flags. KeepAsParts ("Cut to parts")
// merges the pieces into one object; without KeepUpper it makes
// Cut::perform_with_plane dereference a null "upper" object and spin forever
// (FB-R4-04), so parts mode forces keep-both.
// 5.2 batch B2: per-half Place on cut / Flip flags (GLGizmoCut.cpp
// :3604-3611 emits PlaceOnCutUpper/Lower and FlipUpper/Lower; the parts
// branch drops them). Each flag rides only when its half is kept, matching
// the panel gates, so an unkept half never carries a placement attribute.
Slic3r::ModelObjectCutAttributes planeCutAttributes(int keepMode,
                                                    bool placeUpper, bool placeLower,
                                                    bool flipUpper, bool flipLower,
                                                    bool cutAsParts)
{
  using MCA = Slic3r::ModelObjectCutAttribute;
  // Parts mode always keeps both halves and clears every placement flag
  // (GLGizmoCut.cpp:2961-2965); enforce it here too so no caller can build
  // KeepAsParts without KeepUpper (null upper object in perform_with_plane).
  if (cutAsParts)
  {
    keepMode = 0;
    placeUpper = placeLower = flipUpper = flipLower = false;
  }
  const bool keepUpper = (keepMode == 0 || keepMode == 1);
  const bool keepLower = (keepMode == 0 || keepMode == 2);
  // Assembled as one only_if chain: enum_bitmask's operator|= has never
  // been instantiated anywhere in the engine and does not compile (the
  // private int ctor result has no conversion back to m_bits).
  return Slic3r::only_if(keepUpper, MCA::KeepUpper) |
         Slic3r::only_if(keepLower, MCA::KeepLower) |
         Slic3r::only_if(cutAsParts, MCA::KeepAsParts) |
         Slic3r::only_if(placeUpper && keepUpper, MCA::PlaceOnCutUpper) |
         Slic3r::only_if(placeLower && keepLower, MCA::PlaceOnCutLower) |
         Slic3r::only_if(flipUpper && keepUpper, MCA::FlipUpper) |
         Slic3r::only_if(flipLower && keepLower, MCA::FlipLower);
}
// Offset of the instance bounding-box centre from the instance origin, the
// frame every cut plane position is expressed in (upstream get_cut_matrix
// subtracts the same centre, GLGizmoCut.cpp:3234-3253). Without it a plane
// through "0" grazes the bottom face of objects whose volumes carry an
// offset instead of passing through the middle.
Slic3r::Vec3d cutCenterRel(const Slic3r::ModelObject *obj)
{
  return obj->instance_bounding_box(0).center() - obj->instances.front()->get_offset();
}
// Shared cut-plane frame for every cut path (plain, rotated, groove,
// connectors): rotation aligns the cut axis with +Z, cut_matrix =
// translation(centerRel + position along the axis) * rotation. Upstream
// composes the same product in get_cut_matrix (GLGizmoCut.cpp:3234-3253).
void buildCutPlaneFrame(int axis, double position, const Slic3r::Vec3d &centerRel,
                        Slic3r::Transform3d &rotation_m, Slic3r::Transform3d &cut_matrix)
{
  rotation_m = Slic3r::Transform3d::Identity();
  Slic3r::Vec3d cut_translation = Slic3r::Vec3d::Zero();
  if (axis == 0)
  {
    rotation_m = Eigen::AngleAxisd(-M_PI / 2.0, Slic3r::Vec3d::UnitY()) * Slic3r::Transform3d::Identity();
    cut_translation = Slic3r::Vec3d(centerRel.x() + position, 0.0, 0.0);
  }
  else if (axis == 1)
  {
    rotation_m = Eigen::AngleAxisd(M_PI / 2.0, Slic3r::Vec3d::UnitX()) * Slic3r::Transform3d::Identity();
    cut_translation = Slic3r::Vec3d(0.0, centerRel.y() + position, 0.0);
  }
  else
  {
    cut_translation = Slic3r::Vec3d(0.0, 0.0, centerRel.z() + position);
  }
  cut_matrix = Eigen::Translation3d(cut_translation) * rotation_m;
}

// Upstream plane flip (GLGizmoCut.cpp:2602-2605 flip_cut_plane): a LOCAL
// half-turn about the plane frame's X axis, `m_rotation_m = m_rotation_m *
// rotation_transform(PI * UnitX)`. The plane position and the plane
// geometry are invariant -- only the frame turns over: the normal (local Z)
// and the Y tangent invert, which swaps the engine's upper/lower halves
// (and the groove interlock direction) exactly like the gizmo.
void applyCutPlaneFlip(bool flipped, Slic3r::Transform3d &plane_rotation)
{
  if (flipped)
    plane_rotation = plane_rotation *
        Slic3r::Transform3d(Eigen::AngleAxisd(M_PI, Slic3r::Vec3d::UnitX()));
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

// 5.2 batch B2: per-half After-cut flags (upstream GLGizmoCut.cpp:3604-3611
// emits PlaceOnCutUpper/Lower + FlipUpper/Lower per kept half).
int ProjectService::cutObjectPerHalf(int objectIndex, int axis, double position,
                                     int keepMode,
                                     bool placeUpper, bool placeLower,
                                     bool flipUpper, bool flipLower,
                                     bool cutAsParts,
                                     bool flipPlane)
{
  return cutObjectWithRotationPerHalf(objectIndex, axis, position,
                                      0.f, 0.f, 0.f, keepMode,
                                      placeUpper, placeLower, flipUpper, flipLower,
                                      cutAsParts, flipPlane);
}
int ProjectService::cutObjectWithGroove(int objectIndex, int axis, double position, int keepMode,
                                            float grooveDepth, float grooveWidth, float grooveFlapsAngle, float grooveAngle,
                                            int grooveCount, float grooveGap,
                                            bool placeUpper, bool placeLower,
                                            bool flipUpper, bool flipLower,
                                            bool flipPlane)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return -1;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty())
    return -1;

  try
  {
    // Full has_valid_groove gate (upstream can_perform_cut routes the T&G
    // mode through has_valid_groove, GLGizmoCut.cpp:3426-3428): the numeric
    // flaps-width fit AND the profile-segments-reach-the-model probe. The
    // same gate drives the VM button state, so a refused cut here can only
    // happen when the geometry moved under a stale panel state.
    if (!hasValidGroove(objectIndex, axis, position, grooveDepth, grooveWidth,
                        grooveFlapsAngle, grooveAngle, grooveCount, grooveGap))
    {
      qDebug() << "cutObjectWithGroove: invalid groove (has_valid_groove gate)";
      lastError_ = tr("Invalid groove: the groove profile misses the model");
      return -1;
    }

    // Shared cut-plane frame: the groove plane rides the same centerRel +
    // position semantics as the plane/rotated/connector paths (upstream
    // get_cut_matrix, GLGizmoCut.cpp:3234-3253); rotation_m is also the
    // rotation argument of perform_with_groove.
    Slic3r::Transform3d rotation_m;
    Slic3r::Transform3d cut_matrix;
    buildCutPlaneFrame(axis, position, cutCenterRel(obj), rotation_m, cut_matrix);
    // Upstream plane flip: the gizmo's m_rotation_m (the perform_with_groove
    // rotation argument) carries the flip, GLGizmoCut.cpp:2604.
    applyCutPlaneFlip(flipPlane, rotation_m);
    cut_matrix = Eigen::Translation3d(cut_matrix.translation()) * rotation_m;

    // Same per-half attribute construction as the plane paths (upstream
    // perform_cut passes the same attributes to all three cut paths,
    // GLGizmoCut.cpp:3604-3611). The former hardwired KeepAsParts here was
    // dead weight: perform_with_groove only honours its own keep_as_parts
    // parameter (CutUtils.cpp:568-573), never the attribute, and a groove is
    // a tongue interlock, not a "cut to parts".
    const Slic3r::ModelObjectCutAttributes attributes =
        planeCutAttributes(keepMode, placeUpper, placeLower, flipUpper, flipLower,
                           /*cutAsParts=*/false);

    // Build Groove struct (upstream Cut::Groove)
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

    // Use instance 0 (single instance model)
    const int instance_idx = 0;

    // Perform the groove cut (upstream perform_cut -> cut.perform_with_groove
    // with the multi-slot count/gap, GLGizmoCut.cpp:3635-3637). The radius
    // mirrors the gizmo's m_radius = box.radius() bounding sphere
    // (GLGizmoCut.cpp:1916). groove_count/groove_gap spread the slots
    // symmetrically around the plane (CutUtils.cpp offset_x factor math).
    const int slotCount = std::clamp(grooveCount, 1, 100);
    const float slotGap = slotCount > 1 ? std::max(0.0f, grooveGap) : 0.0f;
    Slic3r::Cut cut(obj, instance_idx, cut_matrix, attributes);
    const float objectRadius =
        float(obj->instance_bounding_box(instance_idx).radius());
    const Slic3r::ModelObjectPtrs &new_objects = cut.perform_with_groove(
        groove, rotation_m, slotCount, slotGap,
        objectRadius, /*keep_as_parts=*/false);

    if (new_objects.empty())
    {
      lastError_ = tr("Cut produced no geometry");
      return -1;
    }

    // Same result handling as the plane cut (new objects + delete original).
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
  }
  catch (const std::exception &e)
  {
    qDebug() << "cutObjectWithGroove failed for object" << objectIndex << ":" << e.what();
    lastError_ = QString::fromLatin1(e.what());
    return -1;
  }
}

// Upstream GLGizmoCut3D::has_valid_groove (GLGizmoCut.cpp:3448-3472) ported
// to the service layer: numeric flaps-width fit, then the real geometry
// probe -- EVERY groove profile segment must reach the cut model, surfaced
// through a clean gate so a T&G cut that cannot interlock is refused (and
// the panel button disabled) instead of silently producing a plain cut.
// The upstream probe raycasts the SELECTION's per-volume MeshRaycasters;
// the volume raycasters here are cached per volume and invalidated by mesh
// identity, mirroring the gizmo's build-once-per-activation economics.
bool ProjectService::hasValidGroove(int objectIndex, int axis, double position,
                                    float grooveDepth, float grooveWidth,
                                    float grooveFlapsAngle, float grooveAngle,
                                    int grooveCount, float grooveGap) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty() || obj->instances.empty())
    return false;

  OWzx::CutGroove::Params params;
  params.depth = grooveDepth;
  params.width = grooveWidth;
  params.flapsAngleRad = grooveFlapsAngle;
  params.angleRad = grooveAngle;
  // Same clamps as the cutObjectWithGroove execution path.
  params.count = std::clamp(grooveCount, 1, 100);
  params.gap = params.count > 1 ? std::max(0.0f, grooveGap) : 0.0f;
  // GLGizmoCut.cpp:1997 m_radius = box.radius() (selection bounding sphere;
  // the single-instance cut domain uses the instance bbox, exactly like the
  // execution path below).
  params.radius = float(obj->instance_bounding_box(0).radius());

  // Numeric half (GLGizmoCut.cpp:3442-3444).
  if (!OWzx::CutGroove::flapsFitInsideWidth(params))
    return false;

  // Geometry half (GLGizmoCut.cpp:3487-3503): each segment, transformed by
  // the cut-plane matrix, must intersect a non-modifier volume. Upstream
  // intersects_line (MeshUtils.cpp:492-501) normalizes the direction and
  // probes the infinite line BOTH ways; the same math runs here in each
  // volume's local frame (the instance rotation + volume matrix inverse
  // cancels the glvol world matrix of the upstream probe; the instance
  // OFFSET never enters because the cut frame lives in the offset-removed
  // instance frame, the Cut engine's own convention).
  Slic3r::Transform3d rotation_m;
  Slic3r::Transform3d cut_matrix;
  const Slic3r::Vec3d centerRel = cutCenterRel(obj);
  buildCutPlaneFrame(axis, position, centerRel, rotation_m, cut_matrix);
  // The groove profile anchors at the FULL plane center -- upstream
  // cp_matrix = translation(m_plane_center) * m_rotation_m (GLGizmoCut.cpp
  // :3485), m_plane_center being the complete bbox-center offset. The
  // engine's axis-projected cut origin drops the perpendicular x/y (an
  // infinite plane does not need them), but the slot layout DOES.
  Slic3r::Vec3d planeCenter = centerRel;
  if (axis == 0)
    planeCenter.x() += position;
  else if (axis == 1)
    planeCenter.y() += position;
  else
    planeCenter.z() += position;
  const Slic3r::Transform3d cp_matrix =
      Slic3r::Transform3d(Eigen::Translation3d(planeCenter)) * rotation_m;

  const std::vector<Slic3r::Vec3d> segmentVerts =
      OWzx::CutGroove::validitySegmentVertices(params);
  const Slic3r::Transform3d instNoOffset =
      obj->instances.front()->get_matrix_no_offset();
  for (size_t id = 0; id + 1 < segmentVerts.size(); id += 2)
  {
    const Slic3r::Vec3d begFrame = cp_matrix * segmentVerts[id];
    const Slic3r::Vec3d endFrame = cp_matrix * segmentVerts[id + 1];
    bool intersection = false;
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol || vol->type() == Slic3r::ModelVolumeType::PARAMETER_MODIFIER)
        continue; // upstream: !glvol->is_modifier
      if (!vol->mesh_ptr() || vol->mesh().its.indices.empty())
        continue;
      auto entry = m_grooveRaycastCache.find(vol);
      if (entry == m_grooveRaycastCache.end()
          || entry->second.mesh != vol->mesh_ptr() || !entry->second.emesh)
      {
        // (Re)build the volume raycaster (MeshRaycaster ctor equivalent).
        entry = m_grooveRaycastCache.insert_or_assign(
            vol,
            GrooveRaycastEntry{vol->mesh_ptr(),
                               std::make_shared<Slic3r::AABBMesh>(
                                   vol->mesh(), /*calculate_epsilon=*/true)}).first;
      }
      const Slic3r::Transform3d toVolume =
          (instNoOffset * vol->get_matrix()).inverse();
      const Slic3r::Vec3d beg = toVolume * begFrame;
      const Slic3r::Vec3d end = toVolume * endFrame;
      const Slic3r::Vec3d direction = (end - beg).normalized();
      const auto hitsFwd = entry->second.emesh->query_ray_hits(beg, direction);
      const auto hitsBwd = entry->second.emesh->query_ray_hits(beg, -direction);
      if (!hitsFwd.empty() || !hitsBwd.empty())
      {
        intersection = true;
        break;
      }
    }
    if (!intersection)
      return false;
  }
  return true;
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


// ── v5.13 gap-closure: discrete cut connector pins ──────────────────────
// Upstream GLGizmoCut3D connector system port. The GUI-side generators
// (apply_cut_connectors) live in the upstream GUI layer; this is the port:
// cut_connectors (CutConnector list) -> NEGATIVE_VOLUME (cut_info set) ->
// consumed inside Cut::perform_with_plane process_connector_cut (hole/boss
// on both halves).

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
    // 5.2 batch B4: the per-pin attribute set + rotation so the panel can
    // sync selected-pin properties and tests can lock the bulk edits.
    m.insert(QStringLiteral("type"), int(c.attribs.type));
    m.insert(QStringLiteral("style"), int(c.attribs.style));
    m.insert(QStringLiteral("shape"), int(c.attribs.shape));
    m.insert(QStringLiteral("zAngle"), c.z_angle);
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

// 5.2 batch B4 (upstream GLGizmoCut.cpp:3910-3931 delete_selected_connectors):
// erase in DESCENDING order so the remaining indices stay valid while
// removing; invalid and duplicate entries are skipped.
bool ProjectService::removeCutConnectors(int objectIndex, const QList<int> &connectorIndices)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return false;
  }
  Slic3r::CutConnectors &connectors = model_->objects[size_t(objectIndex)]->cut_connectors;
  QList<int> sorted = connectorIndices;
  std::sort(sorted.begin(), sorted.end(), std::greater<int>());
  bool removedAny = false;
  int lastIndex = -1;
  for (int idx : sorted) {
    if (idx < 0 || idx >= int(connectors.size()) || idx == lastIndex)
      continue;
    lastIndex = idx;
    connectors.erase(connectors.begin() + idx);
    removedAny = true;
  }
  if (!removedAny) {
    lastError_ = tr("No matching connector to remove");
    return false;
  }
  lastError_.clear();
  emit projectChanged();
  return true;
}

// 5.2 batch B4 (upstream GLGizmoCut.cpp:2413-2501 apply_selected_connectors):
// only the set patch fields land, only on the listed pins. Dowel keeps its
// Prism style and Snap keeps its Circle shape exactly like the panel setters
// enforce upstream (GLGizmoCut.cpp:2432-2451).
bool ProjectService::updateCutConnectors(int objectIndex, const QList<int> &connectorIndices,
                                         const OWzx::CutConnectorPatch &patch)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return false;
  }
  Slic3r::CutConnectors &connectors = model_->objects[size_t(objectIndex)]->cut_connectors;
  bool changedAny = false;
  QList<int> seen;
  for (int idx : connectorIndices) {
    if (idx < 0 || idx >= int(connectors.size()) || seen.contains(idx))
      continue;
    seen.append(idx);
    Slic3r::CutConnector &connector = connectors[size_t(idx)];
    if (patch.type.has_value()
        && int(connector.attribs.type) != *patch.type
        && *patch.type >= 0 && *patch.type <= 2) {
      connector.attribs.type = Slic3r::CutConnectorType(*patch.type);
      changedAny = true;
    }
    if (patch.style.has_value()
        && int(connector.attribs.style) != *patch.style
        && *patch.style >= 0 && *patch.style <= 1) {
      connector.attribs.style = Slic3r::CutConnectorStyle(*patch.style);
      changedAny = true;
    }
    if (patch.shape.has_value()
        && int(connector.attribs.shape) != *patch.shape
        && *patch.shape >= 0 && *patch.shape <= 3) {
      connector.attribs.shape = Slic3r::CutConnectorShape(*patch.shape);
      changedAny = true;
    }
    if (patch.radius.has_value() && *patch.radius > 0.f
        && !qFuzzyCompare(connector.radius, *patch.radius)) {
      connector.radius = *patch.radius;
      changedAny = true;
    }
    if (patch.height.has_value() && *patch.height > 0.f
        && !qFuzzyCompare(connector.height, *patch.height)) {
      connector.height = *patch.height;
      changedAny = true;
    }
    if (patch.zAngle.has_value()
        && !qFuzzyCompare(connector.z_angle, *patch.zAngle)) {
      connector.z_angle = *patch.zAngle;
      changedAny = true;
    }
  }
  if (!changedAny)
    return false;
  lastError_.clear();
  emit projectChanged();
  return true;
}

// 5.2 batch B5 (upstream GLGizmoCut.cpp:3645-3650 walks
// its_num_open_edges(new_objects[i]->volumes[j]->mesh().its)): the pure
// open-edge scan over the requested objects.
QList<QPair<int, int>> ProjectService::findOpenEdgeVolumes(const QList<int> &objectIndices) const
{
  QList<QPair<int, int>> openVolumes;
  if (!model_)
    return openVolumes;
  for (int objectIndex : objectIndices) {
    if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
      continue;
    const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
    if (!obj)
      continue;
    for (size_t v = 0; v < obj->volumes.size(); ++v) {
      const Slic3r::ModelVolume *vol = obj->volumes[v];
      if (!vol || !vol->is_model_part())
        continue;
      if (Slic3r::its_num_open_edges(vol->mesh().its) > 0)
        openVolumes.append({objectIndex, int(v)});
    }
  }
  return openVolumes;
}

// 5.2 batch B5 (D3 = engine parity): the REAL upstream CGAL repair --
// ModelVolume::repair(keep_painting, &stats, &error, progress) is exactly
// what FixModelByCgal.cpp:83-84 calls per volume; the wx wrapper only adds
// progress plumbing the Qt dialog handles itself. Bounding boxes are
// invalidated once at the end (FixModelByCgal.cpp:94).
bool ProjectService::repairObjectVolumesWithCgal(
    const QList<QPair<int, int>> &objectVolumePairs, bool keepPainting,
    QString *errorOut)
{
  if (!model_) {
    if (errorOut)
      *errorOut = tr("No project model");
    return false;
  }
  QString errors;
  bool anyFailed = false;
  for (const QPair<int, int> &pair : objectVolumePairs) {
    const int objectIndex = pair.first;
    const int volumeIndex = pair.second;
    if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
        || !model_->objects[size_t(objectIndex)])
      continue;
    Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
    if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size()
        || !obj->volumes[size_t(volumeIndex)])
      continue;
    Slic3r::ModelVolume *vol = obj->volumes[size_t(volumeIndex)];
    Slic3r::MeshRepairStats stats;
    std::string error;
    // No per-volume progress callback: the Qt prompt shows one busy state
    // for the whole batch (the wx wrapper's ProgressDialog is GUI plumbing,
    // not engine behavior).
    if (!vol->repair(keepPainting, &stats, &error, {})) {
      anyFailed = true;
      if (!error.empty()) {
        if (!errors.isEmpty())
          errors += QLatin1Char('\n');
        errors += QString::fromStdString(error);
      }
    }
  }
  // Repair writes new meshes in place: refresh every derived geometry cache
  // (same tail FixModelByCgal runs after its worker thread joins).
  for (const QPair<int, int> &pair : objectVolumePairs) {
    if (pair.first < 0 || size_t(pair.first) >= model_->objects.size())
      continue;
    if (Slic3r::ModelObject *obj = model_->objects[size_t(pair.first)])
      obj->invalidate_bounding_box();
  }
  if (anyFailed) {
    lastError_ = errors.isEmpty() ? tr("Repair failed") : errors;
    if (errorOut)
      *errorOut = lastError_;
    return false;
  }
  lastError_.clear();
  if (errorOut)
    errorOut->clear();
  return true;
}

// Core of applyCutConnectorsInModel over a raw object. 5.2 batch B6: the
// contour cut materializes the pins onto the TEMPORARY contour source object
// (upstream apply_connectors_in_model runs on cut_mo, GLGizmoCut.cpp:3615),
// which is not an index into the project model, so the body is shared with
// the index-based wrapper below. May throw; the caller translates errors.
static int applyCutConnectorsOnObjectRaw(Slic3r::ModelObject *obj,
                                         const Slic3r::Transform3d &planeRotation,
                                         int &dowelsCount)
{
  dowelsCount = 0;
  if (!obj || obj->cut_connectors.empty())
    return 0;
  using Slic3r::CutConnectorShape;
  // Upstream pre-processing (GLGizmoCut.cpp apply_connectors_in_model
  // :3479-3501): every pin is re-oriented onto the cut plane; Dowel pins
  // count toward CreateDowels (Prism dowels double their height so the
  // boss pierces both halves), every other type shifts half a height along
  // the plane normal so the pin body straddles the plane.
  const Slic3r::Vec3d cutNormal = (planeRotation * Slic3r::Vec3d::UnitZ()).normalized();
  for (Slic3r::CutConnector &connector : obj->cut_connectors) {
    connector.rotation_m = planeRotation;
    if (connector.attribs.type == Slic3r::CutConnectorType::Dowel) {
      if (connector.attribs.style == Slic3r::CutConnectorStyle::Prism)
        connector.height *= 2.0f;
      ++dowelsCount;
    } else {
      connector.pos += cutNormal * (0.5 * double(connector.height));
    }
  }

  int applied = 0;
  for (const Slic3r::CutConnector &connector : obj->cut_connectors) {
    // Upstream get_connector_mesh: sectorCount from the shape, prototype
    // mesh from type/style (unit 1x1, scaled by the transform below).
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
    // Upstream transform: translation * rotation_m * rotZ(-z_angle) * scale(r,r,h)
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
  return applied;
}

int ProjectService::applyCutConnectorsInModel(int objectIndex,
                                              const Slic3r::Transform3d &planeRotation,
                                              int &dowelsCount)
{
  dowelsCount = 0;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid connector target");
    return 0;
  }
  try {
    return applyCutConnectorsOnObjectRaw(model_->objects[size_t(objectIndex)],
                                         planeRotation, dowelsCount);
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return 0;
  }
}

int ProjectService::cutObjectWithConnectors(int objectIndex, int axis, double position,
                                            int keepMode, bool keepPaint,
                                            bool flipPlane)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid cut target");
    return -1;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  try {
    // Shared cut-plane frame (identical to the plane/rotated/groove paths).
    Slic3r::Transform3d rotation_m;
    Slic3r::Transform3d cut_matrix;
    buildCutPlaneFrame(axis, position, cutCenterRel(obj), rotation_m, cut_matrix);
    // The flip rides the plane rotation: upstream apply_connectors_in_model
    // re-stamps every pin with the CURRENT m_rotation_m (flip included,
    // GLGizmoCut.cpp:3539) and perform_with_plane consumes the same frame.
    applyCutPlaneFlip(flipPlane, rotation_m);
    cut_matrix = Eigen::Translation3d(cut_matrix.translation()) * rotation_m;

    // Materialize the placed pins first (if any). The resulting
    // NEGATIVE_VOLUMEs are consumed inside perform_with_plane
    // (process_connector_cut). Upstream apply_connectors_in_model skips the
    // pins in tongue-and-groove mode; the unified dispatch never routes
    // groove cuts here, which is the same guarantee expressed structurally.
    const bool hasConnectors = !obj->cut_connectors.empty();
    int dowelsCount = 0;
    if (hasConnectors)
      applyCutConnectorsInModel(objectIndex, rotation_m, dowelsCount);

    // Upstream perform_cut attribute construction (GLGizmoCut.cpp:3592-3601):
    // with connectors present both halves are forced to survive and
    // "cut to parts" is dropped; CreateDowels rides when any Dowel pin was
    // materialized and KeepPaint follows the keep-painting preference.
    // A cut plane with pins cannot merge into one part: the connector holes
    // must pair across two separate halves.
    const Slic3r::ModelObjectCutAttributes attributes =
        planeCutAttributes(hasConnectors ? 0 : keepMode,
                           /*placeUpper=*/false, /*placeLower=*/false,
                           /*flipUpper=*/false, /*flipLower=*/false,
                           /*cutAsParts=*/false)
        | Slic3r::only_if(dowelsCount > 0, Slic3r::ModelObjectCutAttribute::CreateDowels)
        | Slic3r::only_if(keepPaint, Slic3r::ModelObjectCutAttribute::KeepPaint);
    const int instance_idx = 0;
    Slic3r::Cut cut(obj, instance_idx, cut_matrix, attributes);
    const Slic3r::ModelObjectPtrs &new_objects = cut.perform_with_plane();
    if (new_objects.empty())
    {
      if (lastError_.isEmpty())
        lastError_ = tr("Cut produced no geometry");
      return -1;
    }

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
// 5.2 batch B2: the legacy single placeOnCut flag now delegates to the
// per-half implementation, marking both KEPT halves (the historical meaning).
int ProjectService::cutObjectWithRotation(int objectIndex, int axis,
                                              double position,
                                              float rotX, float rotY, float rotZ,
                                              int keepMode, bool placeOnCut,
                                              bool cutAsParts)
{
  return cutObjectWithRotationPerHalf(objectIndex, axis, position,
                                      rotX, rotY, rotZ, keepMode,
                                      /*placeUpper=*/placeOnCut,
                                      /*placeLower=*/placeOnCut,
                                      /*flipUpper=*/false, /*flipLower=*/false,
                                      cutAsParts);
}

// 5.2 batch B2: per-half After-cut flags (upstream GLGizmoCut.cpp:3604-3611).
int ProjectService::cutObjectWithRotationPerHalf(int objectIndex, int axis,
                                                 double position,
                                                 float rotX, float rotY, float rotZ,
                                                 int keepMode,
                                                 bool placeUpper, bool placeLower,
                                                 bool flipUpper, bool flipLower,
                                                 bool cutAsParts,
                                                 bool flipPlane)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid cut target");
    return -1;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  try {
    // Base axis alignment + centerRel plane position (shared frame builder,
    // same as the groove/connector paths).
    Slic3r::Transform3d rotation_m;
    Slic3r::Transform3d cut_matrix;
    buildCutPlaneFrame(axis, position, cutCenterRel(obj), rotation_m, cut_matrix);

    // User tilt (Euler XYZ degrees around the world axes, upstream
    // m_rotation_m from the rotation grabbers).
    const float degToRad = float(M_PI) / 180.0f;
    Slic3r::Transform3d tilt = Slic3r::Transform3d::Identity();
    tilt *= Eigen::AngleAxisd(double(rotX * degToRad), Slic3r::Vec3d::UnitX());
    tilt *= Eigen::AngleAxisd(double(rotY * degToRad), Slic3r::Vec3d::UnitY());
    tilt *= Eigen::AngleAxisd(double(rotZ * degToRad), Slic3r::Vec3d::UnitZ());
    // rotation_m is Transform3d in this codebase's pattern (AngleAxis *
    // Identity), so compose via matrix product. The upstream plane flip is
    // the innermost (most local) factor, exactly the gizmo's
    // m_rotation_m * rotation_transform(PI·UnitX) (GLGizmoCut.cpp:2604).
    Slic3r::Transform3d plane_rotation = tilt * rotation_m;
    applyCutPlaneFlip(flipPlane, plane_rotation);
    cut_matrix = Eigen::Translation3d(
        cut_matrix.translation()) * plane_rotation;

    const Slic3r::ModelObjectCutAttributes attributes =
        planeCutAttributes(keepMode, placeUpper, placeLower, flipUpper, flipLower,
                           cutAsParts);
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

// 5.2 batch B6 (upstream GLGizmoCut.cpp:2601-2627 process_contours planar
// branch): build the contour part classification for the cut plane defined
// by axis/position/tilt over the given object. The frame composition is
// byte-identical to cutObjectWithRotationPerHalf so the classification and
// the eventual cut always agree on the plane. Returns false (and resets
// `out`) for an invalid target or an engine failure.
bool ProjectService::buildCutContourSelection(
    int objectIndex, int axis, double position,
    float rotX, float rotY, float rotZ,
    OWzx::CutContourSelection &out,
    bool flipPlane) const
{
  out.reset();
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return false;
  const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!obj || obj->volumes.empty() || obj->instances.empty())
    return false;
  try
  {
    Slic3r::Transform3d rotation_m;
    Slic3r::Transform3d cut_matrix;
    buildCutPlaneFrame(axis, position, cutCenterRel(obj), rotation_m, cut_matrix);
    // User tilt (Euler XYZ degrees around the world axes), the exact
    // composition of cutObjectWithRotationPerHalf (plane flip included --
    // the classification normal follows the current gizmo frame, like the
    // upstream process_contours build over the flipped m_rotation_m).
    const float degToRad = float(M_PI) / 180.0f;
    Slic3r::Transform3d tilt = Slic3r::Transform3d::Identity();
    tilt *= Eigen::AngleAxisd(double(rotX * degToRad), Slic3r::Vec3d::UnitX());
    tilt *= Eigen::AngleAxisd(double(rotY * degToRad), Slic3r::Vec3d::UnitY());
    tilt *= Eigen::AngleAxisd(double(rotZ * degToRad), Slic3r::Vec3d::UnitZ());
    Slic3r::Transform3d plane_rotation = tilt * rotation_m;
    applyCutPlaneFlip(flipPlane, plane_rotation);
    cut_matrix = Eigen::Translation3d(cut_matrix.translation()) * plane_rotation;
    return out.build(obj, /*instanceIdx=*/0, cut_matrix);
  }
  catch (const std::exception &exception)
  {
    qDebug() << "buildCutContourSelection failed for object" << objectIndex
             << ":" << exception.what();
    out.reset();
    return false;
  }
}

// 5.2 batch B6 (upstream GLGizmoCut.cpp:3579-3637 perform_cut contour
// branch): execute the contour cut through Cut::perform_by_contour. The
// selection (split source object + per-part flags) and the cut plane must
// come from the same buildCutContourSelection call state; the placed pins
// ride the contour source (upstream :3600-3601 copies cut_connectors onto
// cut_mo) and force keep-both with CreateDowels. Results replace the
// original object exactly like the other cut paths.
int ProjectService::cutObjectByContour(
    int objectIndex, int axis, double position,
    float rotX, float rotY, float rotZ,
    int keepMode,
    bool placeUpper, bool placeLower, bool flipUpper, bool flipLower,
    bool cutAsParts,
    const OWzx::CutContourSelection &selection,
    bool keepPaint, bool flipPlane)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid cut target");
    return -1;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!selection.valid() || !selection.modelObject() || obj->instances.empty()) {
    lastError_ = tr("Invalid contour selection");
    return -1;
  }
  const Slic3r::ModelObject *contourSource = selection.modelObject();
  const std::vector<Slic3r::Cut::Part> parts = selection.cutParts();
  // Every volume of the contour source must be spoken for by exactly one
  // part entry (perform_by_contour indexes volumes by part order).
  if (parts.empty() || parts.size() != contourSource->volumes.size()) {
    lastError_ = tr("Invalid contour selection");
    return -1;
  }
  try
  {
    // Shared cut-plane frame: byte-identical composition to
    // buildCutContourSelection (plane flip included -- upstream cuts the
    // contour selection against get_cut_matrix over the flipped
    // m_rotation_m, GLGizmoCut.cpp:3616-3637).
    Slic3r::Transform3d rotation_m;
    Slic3r::Transform3d cut_matrix;
    buildCutPlaneFrame(axis, position, cutCenterRel(obj), rotation_m, cut_matrix);
    const float degToRad = float(M_PI) / 180.0f;
    Slic3r::Transform3d tilt = Slic3r::Transform3d::Identity();
    tilt *= Eigen::AngleAxisd(double(rotX * degToRad), Slic3r::Vec3d::UnitX());
    tilt *= Eigen::AngleAxisd(double(rotY * degToRad), Slic3r::Vec3d::UnitY());
    tilt *= Eigen::AngleAxisd(double(rotZ * degToRad), Slic3r::Vec3d::UnitZ());
    Slic3r::Transform3d plane_rotation = tilt * rotation_m;
    applyCutPlaneFlip(flipPlane, plane_rotation);
    cut_matrix = Eigen::Translation3d(cut_matrix.translation()) * plane_rotation;

    // Upstream :3606-3615: with placed pins, the CONTOUR SOURCE carries the
    // pins and apply_connectors_in_model materializes them there before the
    // engine Cut clones it. The clone below keeps the live selection
    // untouched when the cut fails (upstream destroys the whole selection in
    // the same scope; the clone is the safer equivalent).
    const bool hasConnectors = !obj->cut_connectors.empty();
    Slic3r::Model ownerModel;
    ownerModel.add_object(*contourSource);
    Slic3r::ModelObject *cutSource = ownerModel.objects.front();
    int dowelsCount = 0;
    if (hasConnectors) {
      cutSource->cut_connectors = obj->cut_connectors;
      applyCutConnectorsOnObjectRaw(cutSource, plane_rotation, dowelsCount);
    }

    // Upstream :3620-3629 with connectors present: keep both halves forced,
    // parts mode dropped (CreateDowels rides the dowel count). The
    // per-half Place/Flip flags stay planar-cut-only (the established OWzx
    // connector-path convention: pins clear the placement flags).
    const bool keepUpper = hasConnectors || keepMode == 0 || keepMode == 1;
    const bool keepLower = hasConnectors || keepMode == 0 || keepMode == 2;
    const bool asParts = !hasConnectors && cutAsParts;
    using MCA = Slic3r::ModelObjectCutAttribute;
    const Slic3r::ModelObjectCutAttributes attributes =
        Slic3r::only_if(keepUpper, MCA::KeepUpper) |
        Slic3r::only_if(keepLower, MCA::KeepLower) |
        Slic3r::only_if(asParts, MCA::KeepAsParts) |
        Slic3r::only_if(!hasConnectors && placeUpper && keepUpper, MCA::PlaceOnCutUpper) |
        Slic3r::only_if(!hasConnectors && placeLower && keepLower, MCA::PlaceOnCutLower) |
        Slic3r::only_if(!hasConnectors && flipUpper && keepUpper, MCA::FlipUpper) |
        Slic3r::only_if(!hasConnectors && flipLower && keepLower, MCA::FlipLower) |
        Slic3r::only_if(dowelsCount > 0, MCA::CreateDowels) |
        Slic3r::only_if(keepPaint, MCA::KeepPaint);

    Slic3r::Cut cut(cutSource, /*instance=*/0, cut_matrix, attributes);
    const Slic3r::ModelObjectPtrs &new_objects =
        cut.perform_by_contour(obj, parts, dowelsCount);
    if (new_objects.empty())
    {
      if (lastError_.isEmpty())
        lastError_ = tr("Cut produced no geometry");
      return -1;
    }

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
  }
  catch (const std::exception &exception)
  {
    qDebug() << "cutObjectByContour failed for object" << objectIndex
             << ":" << exception.what();
    lastError_ = QString::fromLatin1(exception.what());
    return -1;
  }
}
