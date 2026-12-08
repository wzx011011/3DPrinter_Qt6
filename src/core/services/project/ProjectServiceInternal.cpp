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

namespace OWzx::ProjectInternal
{

  QString importStageToText(int stage)
  {
    switch (stage)
    {
    case 0:
      return QObject::tr("恢复项目");
    case 1:
      return QObject::tr("打开文件");
    case 2:
      return QObject::tr("读取数据");
    case 3:
      return QObject::tr("解压内容");
    case 4:
      return QObject::tr("加载模型");
    case 5:
      return QObject::tr("加载平台");
    case 6:
      return QObject::tr("完成导入");
    case 7:
      return QObject::tr("创建实例");
    case 8:
      return QObject::tr("更新 G-code");
    case 9:
      return QObject::tr("检查模式");
    default:
      return QObject::tr("处理文件");
    }
  }

  QString volumeTypeToLabel(const Slic3r::ModelVolume *volume)
  {
    if (!volume)
      return {};
    if (volume->is_model_part())
      return QObject::tr("模型部件");
    if (volume->is_negative_volume())
      return QObject::tr("负体积");
    if (volume->is_modifier())
      return QObject::tr("参数修改器");
    if (volume->is_support_enforcer())
      return QObject::tr("支撑增强");
    if (volume->is_support_blocker())
      return QObject::tr("支撑屏蔽");
    return QObject::tr("体积");
  }

  std::unique_ptr<Slic3r::DynamicPrintConfig> defaultConfigForKey(const std::string &key)
  {
    return std::unique_ptr<Slic3r::DynamicPrintConfig>(Slic3r::DynamicPrintConfig::new_from_defaults_keys({key}));
  }

  int upstreamPrintSequenceForUiIndex(int uiIndex)
  {
    switch (uiIndex)
    {
    case 1:
      return int(Slic3r::PrintSequence::ByLayer);
    case 2:
      return int(Slic3r::PrintSequence::ByObject);
    default:
      return int(Slic3r::PrintSequence::ByDefault);
    }
  }

  int uiPrintSequenceIndexForUpstream(int upstreamValue)
  {
    switch (static_cast<Slic3r::PrintSequence>(upstreamValue))
    {
    case Slic3r::PrintSequence::ByLayer:
      return 1;
    case Slic3r::PrintSequence::ByObject:
      return 2;
    default:
      return 0;
    }
  }

  void syncPlatePrintSequenceConfig(Slic3r::DynamicPrintConfig &config, int uiIndex)
  {
    config.erase("print_sequence");
    if (uiIndex == 0)
      return;

    if (auto *option = config.option("print_sequence", true))
      option->setInt(upstreamPrintSequenceForUiIndex(uiIndex));
  }

  // v5.16 (PLATE-03): other_layers_print_sequence is coInts (flattened
  // per-range orders) + other_layers_print_sequence_nums is coInt (range
  // count) — the shape the upstream GCode consumer reads. "Auto" (choice 0)
  // erases both keys so the global default applies.
  void syncPlateOtherLayersSeqConfig(OWzx::PartPlate *p)
  {
    if (!p)
      return;
    auto &config = p->config();
    if (p->otherLayersSeqChoice() == 0) {
      config.erase("other_layers_print_sequence");
      config.erase("other_layers_print_sequence_nums");
      return;
    }
    const auto &entries = p->otherLayersSeqEntries();
    if (auto *opt = config.option<Slic3r::ConfigOptionInts>("other_layers_print_sequence", true)) {
      opt->values.clear();
      for (const auto &e : entries)
        opt->values.insert(opt->values.end(), e.extruderOrder.begin(), e.extruderOrder.end());
    }
    if (auto *numOpt = config.option("other_layers_print_sequence_nums", true))
      numOpt->setInt(int(entries.size()));
  }

  const ScopedConfig *scopedConfigForRead(const Slic3r::Model *model, int objectIndex, int volumeIndex)
  {
    if (!model || objectIndex < 0 || size_t(objectIndex) >= model->objects.size())
      return nullptr;

    const auto *object = model->objects[size_t(objectIndex)];
    if (!object)
      return nullptr;

    if (volumeIndex >= 0)
    {
      if (size_t(volumeIndex) >= object->volumes.size() || !object->volumes[size_t(volumeIndex)])
        return nullptr;
      return &object->volumes[size_t(volumeIndex)]->config;
    }

    return &object->config;
  }

  ScopedConfig *scopedConfigForWrite(Slic3r::Model *model, int objectIndex, int volumeIndex)
  {
    if (!model || objectIndex < 0 || size_t(objectIndex) >= model->objects.size())
      return nullptr;

    auto *object = model->objects[size_t(objectIndex)];
    if (!object)
      return nullptr;

    if (volumeIndex >= 0)
    {
      if (size_t(volumeIndex) >= object->volumes.size() || !object->volumes[size_t(volumeIndex)])
        return nullptr;
      return &object->volumes[size_t(volumeIndex)]->config;
    }

    return &object->config;
  }

  QString resolvedBedTempKey(const ScopedConfig *config)
  {
    Slic3r::BedType bedType = Slic3r::btPEI;
    if (config && config->option("curr_bed_type"))
      bedType = config->get().opt_enum<Slic3r::BedType>("curr_bed_type");
    return QString::fromStdString(Slic3r::get_bed_temp_key(bedType));
  }

  QVariant readConfigValue(const ScopedConfig *config, const QString &key, const QVariant &fallbackValue)
  {
    if (!config)
      return fallbackValue;

    if (key == QStringLiteral("brim_enable"))
    {
      const auto *brimType = config->option("brim_type");
      const auto *brimWidth = config->option("brim_width");
      if (!brimType || !brimWidth)
        return fallbackValue;
      return brimType->getInt() != int(Slic3r::BrimType::btNoBrim) && brimWidth->getFloat() > 0.0;
    }

    if (key == QStringLiteral("nozzle_temp"))
    {
      const auto *option = config->get().option<Slic3r::ConfigOptionInts>("nozzle_temperature");
      return option && !option->values.empty() ? QVariant(option->get_at(0)) : fallbackValue;
    }

    if (key == QStringLiteral("bed_temp"))
    {
      const QString bedKey = resolvedBedTempKey(config);
      const auto *option = config->get().option<Slic3r::ConfigOptionInts>(bedKey.toStdString());
      return option && !option->values.empty() ? QVariant(option->get_at(0)) : fallbackValue;
    }

    if (key == QStringLiteral("chamber_temperature"))
    {
      const auto *option = config->get().option<Slic3r::ConfigOptionInts>("chamber_temperature");
      return option && !option->values.empty() ? QVariant(option->get_at(0)) : fallbackValue;
    }

    const std::string stdKey = key.toStdString();
    const auto *option = config->option(stdKey);
    if (!option)
      return fallbackValue;

    // Vector options (per-extruder / per-variant columns): read the whole
    // vector so scoped overlays round-trip; the scalar switch below would
    // throw BadOptionTypeException via getInt on these types.
    if (option->type() & Slic3r::coVectorType)
    {
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<double> *>(option))
      {
        QVariantList out;
        for (double v : o->values)
          out.append(v);
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<Slic3r::FloatOrPercent> *>(option))
      {
        QVariantList out;
        for (const auto &v : o->values)
          out.append(v.value);
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<int> *>(option))
      {
        QVariantList out;
        for (int v : o->values)
          out.append(v);
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<std::string> *>(option))
      {
        QStringList out;
        for (const std::string &v : o->values)
          out.append(QString::fromStdString(v));
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<bool> *>(option))
      {
        QVariantList out;
        for (bool v : o->values)
          out.append(v);
        return out;
      }
      return fallbackValue;
    }

    // Use the option's actual type to determine how to read (对齐上游 ConfigOptionType)
    switch (option->type())
    {
    case Slic3r::coFloat:
    case Slic3r::coPercent:
    case Slic3r::coFloatOrPercent:
      return option->getFloat();
    case Slic3r::coInt:
      return option->getInt();
    case Slic3r::coBool:
      return option->getBool();
    case Slic3r::coString:
      return QString::fromStdString(static_cast<const Slic3r::ConfigOptionString *>(option)->value);
    case Slic3r::coEnum:
    case Slic3r::coEnums:
    {
      const int intVal = option->getInt();
      // Try to find the enum label from print_config_def
      const auto *def = Slic3r::print_config_def.get(stdKey);
      if (def && intVal >= 0 && size_t(intVal) < def->enum_labels.size())
        return QString::fromStdString(def->enum_labels[intVal]);
      return intVal;
    }
    default:
      return option->getInt();
    }
  }

  bool writeConfigValue(ScopedConfig *config, const QString &key, const QVariant &value)
  {
    if (!config)
      return false;

    if (key == QStringLiteral("brim_enable"))
    {
      if (value.toBool())
      {
        config->set_key_value("brim_type", new Slic3r::ConfigOptionEnum<Slic3r::BrimType>(Slic3r::BrimType::btOuterOnly));
        if (!config->option("brim_width"))
          config->set_key_value("brim_width", new Slic3r::ConfigOptionFloat(5.0));
      }
      else
      {
        config->set_key_value("brim_type", new Slic3r::ConfigOptionEnum<Slic3r::BrimType>(Slic3r::BrimType::btNoBrim));
      }
      return true;
    }

    if (key == QStringLiteral("nozzle_temp"))
    {
      config->set_key_value("nozzle_temperature", new Slic3r::ConfigOptionInts(1, value.toInt()));
      return true;
    }

    if (key == QStringLiteral("bed_temp"))
    {
      const QString bedKey = resolvedBedTempKey(config);
      if (bedKey.isEmpty())
        return false;
      config->set_key_value(bedKey.toStdString(), new Slic3r::ConfigOptionInts(1, value.toInt()));
      return true;
    }

    if (key == QStringLiteral("chamber_temperature"))
    {
      config->set_key_value("chamber_temperature", new Slic3r::ConfigOptionInts(1, value.toInt()));
      return true;
    }

    const std::string stdKey = key.toStdString();
    auto defaults = defaultConfigForKey(stdKey);
    if (!defaults)
      return false;

    const auto *defaultOption = defaults->option(stdKey);
    if (!defaultOption)
      return false;

    std::unique_ptr<Slic3r::ConfigOption> next(defaultOption->clone());

    // Vector values (per-extruder / per-variant columns): replace the whole
    // vector. A scalar arriving for a vector option (legacy QML editors)
    // becomes a single-element vector instead of falling through to setInt,
    // which throws BadOptionTypeException on non-int options.
    const auto writeVectorOption = [&next, &config, &stdKey](const QVariantList &list) -> bool {
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<double> *>(next.get()))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toDouble());
      }
      else if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<Slic3r::FloatOrPercent> *>(next.get()))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.emplace_back(v.toDouble(), false);
      }
      else if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<int> *>(next.get()))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toInt());
      }
      else if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<std::string> *>(next.get()))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toString().toStdString());
      }
      else if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<bool> *>(next.get()))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toBool());
      }
      else
        return false;
      config->set_key_value(stdKey, next.release());
      return true;
    };
    if (value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList)
      return writeVectorOption(value.toList());
    if (dynamic_cast<Slic3r::ConfigOptionVectorBase *>(next.get()))
      return writeVectorOption(QVariantList{value});

    // Handle string values (enum labels from QML combobox, or string options)
    if (value.typeId() == QMetaType::QString && !value.toString().isEmpty())
    {
      const std::string strVal = value.toString().toStdString();
      // Check if this is an enum — convert label back to int index
      const auto *def = Slic3r::print_config_def.get(stdKey);
      if (def && !def->enum_labels.empty())
      {
        for (size_t ei = 0; ei < def->enum_labels.size(); ++ei)
        {
          if (strVal == def->enum_labels[ei])
          {
            next->setInt(static_cast<int>(ei));
            config->set_key_value(stdKey, next.release());
            return true;
          }
        }
      }
      // String option
      if (auto *strOption = dynamic_cast<Slic3r::ConfigOptionString *>(next.get()))
      {
        strOption->value = strVal;
        config->set_key_value(stdKey, next.release());
        return true;
      }
    }

    // Handle numeric/bool values
    if (auto *boolOption = dynamic_cast<Slic3r::ConfigOptionBool *>(next.get()))
      boolOption->value = value.toBool();
    else if (auto *floatOption = dynamic_cast<Slic3r::ConfigOptionFloat *>(next.get()))
      floatOption->value = value.toDouble();
    else
      next->setInt(value.toInt());

    config->set_key_value(stdKey, next.release());
    return true;
  }

} // namespace OWzx::ProjectInternal


namespace OWzx::ProjectInternal
{

  bool hasRenderableTriangle(const Slic3r::ModelVolume *volume)
  {
    if (!volume)
      return false;
    const auto &its = volume->mesh().its;
    const int vertexCount = int(its.vertices.size());
    if (vertexCount <= 0 || its.indices.empty())
      return false;
    for (const auto &face : its.indices) {
      if (face(0) >= 0 && face(0) < vertexCount
          && face(1) >= 0 && face(1) < vertexCount
          && face(2) >= 0 && face(2) < vertexCount) {
        return true;
      }
    }
    return false;
  }

  // STEP/STP model files. Model::read_from_file only dispatches stl/obj/amf/3mf
  // (it throws "Unknown file format ..." for STEP); upstream routes them
  // through Model::read_from_step (OCCT) from Plater::load_files, and the
  // file dialogs / drag-drop of this app advertise STEP as importable.
  bool isStepModelPath(const QString &path)
  {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("step") || suffix == QStringLiteral("stp");
  }
  // Upstream Plater::load_files STEP branch: the stored linear/angle
  // deflection and split-compound values seed step_mesh_fn, which shows
  // StepMeshDialog when enable_step_mesh_setting is on (default) and uses the
  // stored values directly otherwise. Cancel returns an empty model and sets
  // *userCancelled (upstream is_user_cancel: no error is reported).
  Slic3r::Model readStepModel(const QString &path, Slic3r::LoadStrategy strategy,
                              const std::shared_ptr<StepMeshPrompt> &prompt,
                              bool *userCancelled,
                              const Slic3r::ImportStepProgressFn &progressFn)
  {
    if (userCancelled)
      *userCancelled = false;
    const StepMeshPrompt::Params defaults = StepMeshPrompt::storedDefaults();
    const QString fileName = QFileInfo(path).fileName();
    auto meshFn = [prompt, fileName, userCancelled](Slic3r::Step &file, double &linear,
                                                    double &angle, bool &split) -> int {
      StepMeshPrompt::Params p = StepMeshPrompt::storedDefaults();
      if (prompt && !prompt->ask(file, fileName, p)) {
        if (userCancelled)
          *userCancelled = true;
        return -1;
      }
      linear = p.linear;
      angle = p.angle;
      split = p.splitCompound;
      return 1;
    };
    return Slic3r::Model::read_from_step(path.toStdString(), strategy,
                                         progressFn, nullptr, meshFn,
                                         defaults.linear, defaults.angle,
                                         defaults.splitCompound);
  }
  QList<MeshBatchIdentity> collectMeshBatchIdentities(const Slic3r::Model *model)
  {
    QList<MeshBatchIdentity> identities;
    if (!model)
      return identities;

    for (int objectIndex = 0; objectIndex < int(model->objects.size()); ++objectIndex) {
      const Slic3r::ModelObject *object = model->objects[size_t(objectIndex)];
      if (!object)
        continue;
      const int instanceCount = object->instances.empty() ? 1 : int(object->instances.size());
      for (int instanceIndex = 0; instanceIndex < instanceCount; ++instanceIndex) {
        if (!object->instances.empty() && !object->instances[size_t(instanceIndex)])
          continue;
      for (int volumeIndex = 0; volumeIndex < int(object->volumes.size()); ++volumeIndex) {
        const Slic3r::ModelVolume *volume = object->volumes[size_t(volumeIndex)];
        if (hasRenderableTriangle(volume)) {
          MeshBatchIdentity identity;
          identity.objectIndex = objectIndex;
          identity.volumeIndex = volumeIndex;
          identity.instanceIndex = instanceIndex;
          identity.volumeType = int(volume->type());
          identity.extruderId = volume->extruder_id();
          if (!object->instances.empty())
            identity.printable = object->instances[size_t(instanceIndex)]->printable;
          identities.append(identity);
        }
      }
      }
    }
    return identities;
  }

  // S3 (2026-10-14): the slic3r->GL AXES-ROT permutation (GL.x=x, GL.y=z,
  // GL.z=-y; det=+1 -- a rotation, not a mirror; see meshData's mapping note).
  Slic3r::Transform3d axesRotSlic3rToGl()
  {
    Slic3r::Transform3d a = Slic3r::Transform3d::Identity();
    a.matrix() << 1.0, 0.0, 0.0, 0.0,
                  0.0, 0.0, 1.0, 0.0,
                  0.0, -1.0, 0.0, 0.0,
                  0.0, 0.0, 0.0, 1.0;
    return a;
  }

  // S3: the GL-frame instance matrix T(plateShift) * A * instanceMat * A^-1.
  // The conjugation is what makes the volume-local GL geometry move under the
  // instance transform: rotation/scale AND the mirror survive (det is
  // preserved, so a mirrored instance still flips triangle winding at compose
  // time), while translation rides through A unchanged in direction and lands
  // in GL axes. plateShift (GL frame) is appended post-rotation exactly like
  // the legacy bake's plate-normalization pass.
  QMatrix4x4 glWorldInstanceMatrix(const Slic3r::Transform3d &instanceMat,
                                   const QVector3D &plateShift)
  {
    static const Slic3r::Transform3d kAxes = axesRotSlic3rToGl();
    const Slic3r::Transform3d conjugated = kAxes * instanceMat * kAxes.inverse();
    const auto &e = conjugated.matrix();
    // QMatrix4x4's array constructor is row-major; Eigen stores column-major.
    const float values[16] = {
      float(e(0, 0)), float(e(0, 1)), float(e(0, 2)), float(e(0, 3)),
      float(e(1, 0)), float(e(1, 1)), float(e(1, 2)), float(e(1, 3)),
      float(e(2, 0)), float(e(2, 1)), float(e(2, 2)), float(e(2, 3)),
      float(e(3, 0)), float(e(3, 1)), float(e(3, 2)), float(e(3, 3)),
    };
    QMatrix4x4 world(values);
    if (!plateShift.isNull())
    {
      // plateShift is a WORLD-frame offset (meshData derives it from the
      // post-instance-transform scene bbox), so it must be composed AFTER the
      // instance matrix: T(shift) * world. QMatrix4x4::translate() would
      // right-multiply, i.e. push the offset through the instance
      // rotation/scale/mirror (a mirrored or rotated instance then landed
      // off the plate and out of the bed). Identical for pure-translation
      // instances, which is why only mirror/rotate edits exposed it.
      QMatrix4x4 shiftMatrix;
      shiftMatrix.translate(plateShift);
      world = shiftMatrix * world;
    }
    return world;
  }
} // namespace OWzx::ProjectInternal
