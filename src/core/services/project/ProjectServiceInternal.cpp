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
#include "core/model/PartPlateGridLayout.h"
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
#include <libslic3r/ParameterUtils.hpp>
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

  // Plater::load_files assigns 70% to reading. Each 3MF stage starts a
  // fresh local counter, so a completed early stage is not a finished load.
  int archiveReadProgress(int stage, int percent)
  {
    constexpr int base[] = {5, 10, 30, 50, 60, 70, 80, 85, 90, 92, 95, 98, 99, 100};
    stage = qBound(0, stage, int(std::size(base)) - 2);
    const int within = qBound(0, percent, 100) * (base[stage + 1] - base[stage]);
    return (100 * base[stage] + within) * 7 / 1000;
  }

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
    // v2.5.3 Precise Seam subtypes (labels mirror the upstream menu).
    if (volume->is_precise_seam())
    {
      switch (volume->type())
      {
      case Slic3r::ModelVolumeType::PRECISE_SEAM_CENTER:  return QObject::tr("精确接缝-中心");
      case Slic3r::ModelVolumeType::PRECISE_SEAM_LEFT:    return QObject::tr("精确接缝-左");
      case Slic3r::ModelVolumeType::PRECISE_SEAM_RIGHT:   return QObject::tr("精确接缝-右");
      case Slic3r::ModelVolumeType::PRECISE_SEAM_ENFORCED: return QObject::tr("精确接缝-强制");
      case Slic3r::ModelVolumeType::PRECISE_SEAM_BLOCKED: return QObject::tr("精确接缝-屏蔽");
      case Slic3r::ModelVolumeType::PRECISE_SEAM_NEUTRAL: return QObject::tr("精确接缝-中性");
      default: break;
      }
    }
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

  // Keep slicing and 3MF on the exact same engine representation. Each
  // other-layer group begins with two inclusive layer numbers, then 1-based
  // filament IDs. A missing key selects automatic ordering.
  void writePlateLayerSequences(Slic3r::DynamicPrintConfig &config, const OWzx::PartPlate &plate)
  {
    const auto &first = plate.firstLayerSeqOrder();
    if (plate.firstLayerSeqChoice() == 0 || first.empty())
      config.erase("first_layer_print_sequence");
    else
      config.option<Slic3r::ConfigOptionInts>("first_layer_print_sequence", true)->values = first;

    std::vector<Slic3r::LayerPrintSequence> ranges;
    if (plate.otherLayersSeqChoice() != 0) {
      const auto &entries = plate.otherLayersSeqEntries();
      ranges.reserve(entries.size());
      for (const auto &entry : entries)
        ranges.push_back({{entry.beginLayer, entry.endLayer}, entry.extruderOrder});
    }
    if (ranges.empty()) {
      config.erase("other_layers_print_sequence");
      config.erase("other_layers_print_sequence_nums");
      return;
    }
    int count = 0;
    auto *values = config.option<Slic3r::ConfigOptionInts>("other_layers_print_sequence", true);
    Slic3r::get_other_layers_print_sequence(ranges, count, values->values);
    config.option<Slic3r::ConfigOptionInt>("other_layers_print_sequence_nums", true)->value = count;
  }

  void restorePlateLayerSequences(OWzx::PartPlate &plate, const QList<int> &first,
                                  const QList<int> &other, int count)
  {
    plate.setFirstLayerSeqChoice(first.isEmpty() ? 0 : 1);
    plate.setFirstLayerSeqOrder(std::vector<int>(first.begin(), first.end()));
    auto ranges = Slic3r::get_other_layers_print_sequence(count, std::vector<int>(other.begin(), other.end()));
    std::vector<OWzx::LayerSeqEntry> entries;
    entries.reserve(ranges.size());
    for (auto &[bounds, ids] : ranges) {
      if (bounds.first < 2 || bounds.second < bounds.first ||
          std::any_of(ids.begin(), ids.end(), [](int id) { return id < 1; })) {
        // No safe layer mapping can be inferred from an order-only legacy record.
        entries.clear();
        break;
      }
      entries.push_back({bounds.first, bounds.second, std::move(ids)});
    }
    plate.setOtherLayersSeqChoice(entries.empty() ? 0 : 1);
    plate.setOtherLayersSeqEntries(std::move(entries));
    writePlateLayerSequences(plate.config(), plate);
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
    {
      const auto candidate = config->get().opt_enum<Slic3r::BedType>("curr_bed_type");
      if (candidate != Slic3r::btDefault && candidate != Slic3r::btCount)
        bedType = candidate;
    }
    return QString::fromStdString(Slic3r::get_bed_temp_key(bedType));
  }


namespace {

// One FloatOrPercent element in QVariant form: percent elements travel as
// "N%" strings (the global preset representation), nil as NaN doubles,
// absolute values as doubles.
QVariant floatOrPercentToVariant(const Slic3r::FloatOrPercent &v)
{
  if (std::isnan(v.value))
    return QVariant(std::numeric_limits<double>::quiet_NaN());
  if (v.percent)
    return QVariant(QString::number(v.value, 'g', 12) + QLatin1Char('%'));
  return QVariant(v.value);
}

Slic3r::FloatOrPercent floatOrPercentFromVariant(const QVariant &v)
{
  if (v.typeId() == QMetaType::QString)
  {
    QString text = v.toString().trimmed();
    const bool percent = text.endsWith(QLatin1Char('%'));
    if (percent)
      text.chop(1);
    bool ok = false;
    const double number = text.toDouble(&ok);
    return Slic3r::FloatOrPercent(ok ? number : 0.0, percent);
  }
  return Slic3r::FloatOrPercent(v.toDouble(), false);
}

} // namespace

QVariant configOptionToVariant(const QString &key, const Slic3r::ConfigOption *option,
                               const QVariant &fallback)
{
  if (!option)
    return fallback;
  try
  {
    if (option->type() & Slic3r::coVectorType)
    {
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<double> *>(option))
      {
        QVariantList out;
        out.reserve(o->values.size());
        for (double v : o->values)
          out.append(v);
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<Slic3r::FloatOrPercent> *>(option))
      {
        QVariantList out;
        out.reserve(o->values.size());
        for (const auto &v : o->values)
          out.append(floatOrPercentToVariant(v));
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<int> *>(option))
      {
        QVariantList out;
        out.reserve(o->values.size());
        for (int v : o->values)
          out.append(v);
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<std::string> *>(option))
      {
        QStringList out;
        out.reserve(o->values.size());
        for (const std::string &v : o->values)
          out.append(QString::fromStdString(v));
        return out;
      }
      if (const auto *o = dynamic_cast<const Slic3r::ConfigOptionVector<bool> *>(option))
      {
        QVariantList out;
        out.reserve(o->values.size());
        for (bool v : o->values)
          out.append(v);
        return out;
      }
      return fallback;
    }

    switch (option->type())
    {
    case Slic3r::coFloatOrPercent:
    {
      const auto *o = dynamic_cast<const Slic3r::ConfigOptionFloatOrPercent *>(option);
      return o ? floatOrPercentToVariant(Slic3r::FloatOrPercent(o->value, o->percent)) : fallback;
    }
    case Slic3r::coFloat:
    case Slic3r::coPercent:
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
      const auto *def = Slic3r::print_config_def.get(key.toStdString());
      if (def && intVal >= 0 && size_t(intVal) < def->enum_labels.size())
        return QString::fromStdString(def->enum_labels[size_t(intVal)]);
      return intVal;
    }
    default:
      return fallback;
    }
  }
  catch (...)
  {
    return fallback;
  }
}

bool writeVariantToConfigOption(const QString &key, Slic3r::ConfigOption *target, const QVariant &value)
{
  if (!target)
    return false;
  try
  {
    const auto *def = Slic3r::print_config_def.get(key.toStdString());
    const auto enumIndexFor = [&def](const QVariant &v) -> int {
      if (!def || v.typeId() != QMetaType::QString)
        return -1;
      const QString text = v.toString();
      for (size_t i = 0; i < def->enum_labels.size(); ++i)
        if (text == QString::fromStdString(def->enum_labels[i]))
          return int(i);
      return -1;
    };

    if (target->type() & Slic3r::coVectorType)
    {
      const QVariantList list = (value.typeId() == QMetaType::QVariantList
                                 || value.typeId() == QMetaType::QStringList)
          ? value.toList()
          : QVariantList{value};
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<double> *>(target))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toDouble());
        return true;
      }
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<Slic3r::FloatOrPercent> *>(target))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(floatOrPercentFromVariant(v));
        return true;
      }
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<int> *>(target))
      {
        o->values.clear();
        for (const QVariant &v : list)
        {
          const int idx = enumIndexFor(v);
          o->values.push_back(idx >= 0 ? idx : v.toInt());
        }
        return true;
      }
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<std::string> *>(target))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toString().toStdString());
        return true;
      }
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionVector<bool> *>(target))
      {
        o->values.clear();
        for (const QVariant &v : list)
          o->values.push_back(v.toBool());
        return true;
      }
      return false;
    }

    if (auto *o = dynamic_cast<Slic3r::ConfigOptionFloatOrPercent *>(target))
    {
      const Slic3r::FloatOrPercent parsed = floatOrPercentFromVariant(value);
      o->value = parsed.value;
      o->percent = parsed.percent;
      return true;
    }
    if (value.typeId() == QMetaType::QString && !value.toString().isEmpty())
    {
      if (const int idx = enumIndexFor(value); idx >= 0)
      {
        target->setInt(idx);
        return true;
      }
      if (auto *o = dynamic_cast<Slic3r::ConfigOptionString *>(target))
      {
        o->value = value.toString().toStdString();
        return true;
      }
    }
    if (auto *o = dynamic_cast<Slic3r::ConfigOptionBool *>(target))
      o->value = value.toBool();
    else if (auto *o = dynamic_cast<Slic3r::ConfigOptionFloat *>(target))
      o->value = value.toDouble();
    else
      target->setInt(value.toInt());
    return true;
  }
  catch (...)
  {
    return false;
  }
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

    return configOptionToVariant(key, option, fallbackValue);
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

    if (!writeVariantToConfigOption(key, next.get(), value))
      return false;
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

  Slic3r::Vec2d platePlacementCenter(const OWzx::PartPlateList *plates,
                                     int index, double width, double depth)
  {
    double x = 0.0, y = 0.0;
    OWzx::PartPlateGridLayout::gridOffset(index, plates ? std::max(1, plates->plateCount()) : 1,
                                          width, depth, &x, &y);
    if (plates && owzx::isValidPrintableArea(plates->printableAreaPoints())) {
      const auto bounds = Slic3r::get_extents(plates->printableAreaPoints());
      if (std::lround(bounds.size().x()) == std::lround(width)
          && std::lround(bounds.size().y()) == std::lround(depth))
        return bounds.center() + Slic3r::Vec2d(x, y);
    }
    return {x + width * 0.5, y + depth * 0.5};
  }
} // namespace OWzx::ProjectInternal
