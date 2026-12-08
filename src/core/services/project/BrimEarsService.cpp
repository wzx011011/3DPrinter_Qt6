#include "core/services/ProjectService.h"
#include "core/services/project/ArrangeJob.h"

#include <libslic3r/ClipperUtils.hpp>        // AU-3: union_ex/diff_ex for first-layer slice
#include <libslic3r/MultiPoint.hpp>          // AU-3: _douglas_peucker decimation
#include <libslic3r/TriangleMeshSlicer.hpp>  // AU-3: slice_mesh_ex first-layer contours

#include <algorithm>

// AU-3: painted brim-ear point storage + auto-generation (upstream
// GLGizmoBrimEars). Extracted from PlateLayoutService.cpp (file-size gate);
// points live on ModelObject::brim_points in object space and persist
// through the engine 3MF writer.

namespace {

Slic3r::ModelObject *brimObjectAt(Slic3r::Model *model, int objectIndex)
{
  if (!model || objectIndex < 0 || size_t(objectIndex) >= model->objects.size())
    return nullptr;
  return model->objects[size_t(objectIndex)];
}

// Upstream GLGizmoBrimEars::generate_points (GLGizmoBrimEars.cpp:961):
// optional Douglas-Peucker decimation by detection length, then outline
// points whose turning angle crosses the threshold (convex outer,
// concave holes).
Slic3r::Points generateBrimEarPoints(Slic3r::Polygon &objPolygon, float earDetectionLengthMm,
                                     float brimEarsMaxAngleDeg, bool isOuter)
{
  const double angleThreshold = (180.0 - double(brimEarsMaxAngleDeg)) * PI / 180.0;
  Slic3r::Points ptEars;
  if (earDetectionLengthMm > 0.f)
  {
    const double detectLength = double(earDetectionLengthMm) / SCALING_FACTOR;
    Slic3r::Points points = objPolygon.points;
    points.push_back(points.front());
    points = Slic3r::MultiPoint::_douglas_peucker(points, detectLength);
    if (points.size() > 4)
      points.erase(points.end() - 1);
    objPolygon.points = points;
  }
  const Slic3r::Points found = isOuter ? objPolygon.convex_points(angleThreshold)
                                       : objPolygon.concave_points(angleThreshold);
  ptEars.insert(ptEars.end(), found.begin(), found.end());
  return ptEars;
}

}  // namespace

int ProjectService::objectBrimPointCount(int objectIndex) const
{
  const Slic3r::ModelObject *obj = !model_ ? nullptr : brimObjectAt(model_, objectIndex);
  return obj ? int(obj->brim_points.size()) : 0;
}

QVariantList ProjectService::objectBrimPoints(int objectIndex) const
{
  QVariantList points;
  const Slic3r::ModelObject *obj = !model_ ? nullptr : brimObjectAt(model_, objectIndex);
  if (!obj)
    return points;
  points.reserve(qsizetype(obj->brim_points.size()));
  for (const Slic3r::BrimPoint &p : obj->brim_points)
  {
    QVariantMap m;
    m.insert(QStringLiteral("x"), p.pos.x());
    m.insert(QStringLiteral("y"), p.pos.y());
    m.insert(QStringLiteral("z"), p.pos.z());
    m.insert(QStringLiteral("r"), p.head_front_radius);
    points.append(m);
  }
  return points;
}

bool ProjectService::setObjectBrimPoints(int objectIndex, const QVariantList &points)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj)
  {
    lastError_ = tr("Invalid brim ears target");
    return false;
  }
  Slic3r::BrimPoints next;
  next.reserve(size_t(points.size()));
  for (const QVariant &v : points)
  {
    const QVariantMap m = v.toMap();
    next.emplace_back(Slic3r::Vec3f(m.value(QStringLiteral("x")).toFloat(),
                                    m.value(QStringLiteral("y")).toFloat(),
                                    m.value(QStringLiteral("z")).toFloat()),
                      m.value(QStringLiteral("r")).toFloat());
  }
  obj->brim_points = std::move(next);
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::appendObjectBrimPoint(int objectIndex, float x, float y, float z, float radius)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj)
  {
    lastError_ = tr("Invalid brim ears target");
    return false;
  }
  radius = std::clamp(radius, 0.1f, 100.f);  // upstream BRIM_EAR_RADIUS_MIN/MAX
  obj->brim_points.emplace_back(Slic3r::Vec3f(x, y, z), radius);
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::removeObjectBrimPoint(int objectIndex, int pointIndex)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj || pointIndex < 0 || size_t(pointIndex) >= obj->brim_points.size())
  {
    lastError_ = tr("Invalid brim ears target");
    return false;
  }
  obj->brim_points.erase(obj->brim_points.begin() + pointIndex);
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::clearObjectBrimPoints(int objectIndex)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj)
  {
    lastError_ = tr("Invalid brim ears target");
    return false;
  }
  obj->brim_points.clear();
  lastError_.clear();
  emit projectChanged();
  return true;
}

int ProjectService::autoGenerateObjectBrimPoints(int objectIndex, float maxAngleDeg,
                                                 float detectionLengthMm, float radiusMm,
                                                 bool outerOnly)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj || obj->instances.empty() || obj->instances.front() == nullptr)
    return 0;
  radiusMm = std::clamp(radiusMm, 0.1f, 100.f);

  try
  {
    // Upstream GLGizmoBrimEars::first_layer_slicer: slice every volume of
    // the (first) instance at z=0.1mm in world space, union model parts,
    // subtract negative volumes.
    const Slic3r::Transform3d instTrsf =
        obj->instances.front()->get_transformation().get_matrix();
    Slic3r::MeshSlicingParamsEx params;
    params.mode = Slic3r::MeshSlicingParams::SlicingMode::Regular;
    params.closing_radius = 0.1f;
    params.extra_offset = 0.05f;
    params.resolution = 0.01;
    const std::vector<float> sliceHeights{0.1f};

    Slic3r::ExPolygons partEx;
    Slic3r::ExPolygons negativeEx;
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol || vol->mesh().its.indices.empty())
        continue;
      const bool isModel = vol->type() == Slic3r::ModelVolumeType::MODEL_PART;
      const bool isNegative = vol->type() == Slic3r::ModelVolumeType::NEGATIVE_VOLUME;
      if (!isModel && !isNegative)
        continue;
      indexed_triangle_set its = vol->mesh().its;
      const Slic3r::Transform3d trsf = instTrsf * vol->get_matrix();
      if (trsf.linear().determinant() < 0.)
        Slic3r::its_flip_triangles(its);
      Slic3r::MeshSlicingParamsEx paramsEx = params;
      paramsEx.trafo = paramsEx.trafo * trsf;
      Slic3r::ExPolygons sliced = Slic3r::slice_mesh_ex(its, sliceHeights, paramsEx).front();
      if (isModel)
        partEx = Slic3r::union_ex(partEx, sliced);
      else
        negativeEx = Slic3r::union_ex(negativeEx, sliced);
    }
    const Slic3r::ExPolygons firstLayer = Slic3r::diff_ex(partEx, negativeEx);
    if (firstLayer.empty())
      return 0;

    const Slic3r::Transform3d invInst = instTrsf.inverse();
    int added = 0;
    const auto addPoint = [&](const Slic3r::Point &p) {
      const Slic3r::Vec3d worldPos{double(p.x()) * SCALING_FACTOR,
                                   double(p.y()) * SCALING_FACTOR, -0.0001};
      const Slic3r::Vec3d objectPos = invInst * worldPos;
      obj->brim_points.emplace_back(
          Slic3r::Vec3f(float(objectPos.x()), float(objectPos.y()), float(objectPos.z())),
          radiusMm);
      ++added;
    };
    for (const Slic3r::ExPolygon &exPoly : firstLayer)
    {
      Slic3r::Polygon outPoly = exPoly.contour;
      for (const Slic3r::Point &p : generateBrimEarPoints(outPoly, detectionLengthMm, maxAngleDeg, true))
        addPoint(p);
      if (!outerOnly)
      {
        Slic3r::Polygons inner = exPoly.holes;
        Slic3r::polygons_reverse(inner);
        for (Slic3r::Polygon &hole : inner)
          for (const Slic3r::Point &p : generateBrimEarPoints(hole, detectionLengthMm, maxAngleDeg, false))
            addPoint(p);
      }
    }
    if (added > 0)
    {
      lastError_.clear();
      emit projectChanged();
    }
    return added;
  }
  catch (const std::exception &e)
  {
    lastError_ = QString::fromLatin1(e.what());
    return 0;
  }
}

bool ProjectService::objectBrimTypeIsPainted(int objectIndex) const
{
  const Slic3r::ModelObject *obj = !model_ ? nullptr : brimObjectAt(model_, objectIndex);
  if (!obj)
    return false;
  const Slic3r::ConfigOption *opt = obj->config.option("brim_type");
  return opt && static_cast<const Slic3r::ConfigOptionEnum<Slic3r::BrimType> *>(opt)->value
      == Slic3r::btPainted;
}

bool ProjectService::setObjectBrimTypePainted(int objectIndex)
{
  Slic3r::ModelObject *obj = brimObjectAt(model_, objectIndex);
  if (!obj)
  {
    lastError_ = tr("Invalid brim ears target");
    return false;
  }
  obj->config.set_key_value("brim_type",
                            new Slic3r::ConfigOptionEnum<Slic3r::BrimType>(Slic3r::btPainted));
  lastError_.clear();
  emit projectChanged();
  return true;
}


QMatrix4x4 ProjectService::objectVolumeMatrix(int objectIndex, int volumeIndex) const
{
  const Slic3r::ModelObject *obj =
      (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
          ? nullptr
          : model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
    return QMatrix4x4{};
  const Slic3r::Transform3d &m = obj->volumes[size_t(volumeIndex)]->get_matrix();
  QMatrix4x4 out;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      out(r, c) = float(m(r, c));
  return out;
}

QMatrix4x4 ProjectService::objectInstanceMatrix(int objectIndex, int instanceIndex) const
{
  const Slic3r::ModelObject *obj =
      (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
          ? nullptr
          : model_->objects[size_t(objectIndex)];
  if (!obj || obj->instances.empty())
    return QMatrix4x4{};
  const int idx = (instanceIndex >= 0 && size_t(instanceIndex) < obj->instances.size()) ? instanceIndex : 0;
  if (!obj->instances[size_t(idx)])
    return QMatrix4x4{};
  const Slic3r::Transform3d &m = obj->instances[size_t(idx)]->get_transformation().get_matrix();
  QMatrix4x4 out;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      out(r, c) = float(m(r, c));
  return out;
}

int ProjectService::objectInstanceCountForFrame(int objectIndex) const
{
  const Slic3r::ModelObject *obj =
      (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
          ? nullptr
          : model_->objects[size_t(objectIndex)];
  return obj ? int(obj->instances.size()) : 0;
}
