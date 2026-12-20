// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include <filesystem>
#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)
#include "core/util/ProjectConfigOverlay.h"

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include <QFileInfo>
#include <QFile>
#include <QSaveFile>
#include <QScopeGuard>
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

namespace OWzx::ProjectInternal {


// Phase 96 (THUMBWRITE-01/02): convert a captured QImage into a
// Slic3r::ThumbnailData (width/height/RGBA bytes) for the 3MF writer.
// Format symmetry: the READ side (ProjectService.cpp:5455) wraps
// ThumbnailData::pixels as QImage::Format_RGBA8888, so the write side MUST
// produce RGBA8888 bytes (convertToFormat) for a clean round-trip.
// File-local (not a member) to keep bbs_3mf.hpp out of the public header,
// matching the buildPlateDataList design (ProjectService.cpp:5048-5049).
// NOTE: do NOT call ThumbnailData::set(w,h) — it fills the buffer with white
// (255) defaults (ThumbnailData.cpp:5-18); we want real captured pixels, so
// resize + memcpy the RGBA bytes directly.
Slic3r::ThumbnailData qimageToThumbnailData(const QImage &img)
{
  Slic3r::ThumbnailData td;  // width=0/height=0/pixels empty (is_valid()==false)
  if (img.isNull())
    return td;  // empty cache -> writer silently skips (bbs_3mf.cpp:6135,7987 is_valid guard)
  const QImage rgba = img.convertToFormat(QImage::Format_RGBA8888);
  const int w = rgba.width();
  const int h = rgba.height();
  if (w <= 0 || h <= 0)
    return td;
  td.width = static_cast<unsigned int>(w);
  td.height = static_cast<unsigned int>(h);
  td.pixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  // RGBA8888 has a tightly-packed stride of w*4 (no padding for this format);
  // copy scanline-by-scanline to be robust against any future format that pads
  // the stride (matches the read side's per-row wrapping at :5455-5466).
  for (int y = 0; y < h; ++y) {
    const uchar *src = rgba.constScanLine(y);
    uchar *dst = td.pixels.data() + static_cast<size_t>(y) * w * 4;
    std::memcpy(dst, src, static_cast<size_t>(w) * 4);
  }
  return td;  // is_valid()==true (pixels.size()==4*w*h)
}

// Phase 97 (THUMBRT-01) read-side fix: extract a per-plate thumbnail PNG
// directly from a 3MF archive into a QImage so the thumbnail survives
// save->reload.
//
// ROOT CAUSE this fixes: the normal model-load path
// (_BBS_3MF_Importer::_load_model_from_file, bbs_3mf.cpp:1674) does NOT
// extract per-plate thumbnail bytes into PlateData::plate_thumbnail.pixels --
// it only copies the thumbnail_file STRING (bbs_3mf.cpp:2299, with the backup
// path prepended). The thumbnail-byte extraction (_extract_from_archive at
// bbs_3mf.cpp:1640) lives ONLY in load_gcode_3mf_from_stream (bbs_3mf.cpp:1492),
// which is not the path Model::read_from_file takes for a model 3MF. So after
// read_from_file, plate_thumbnail.pixels is empty and is_valid() is false, even
// though the PNG bytes are present in the archive at Metadata/plate_N.png.
// Phase 97's thumbnailSaveReloadRoundTrip test (the first end-to-end save->
// reload) exposed this gap. The fix: read Metadata/plate_{plateIndex+1}.png
// straight out of the zip and decode it. This mirrors what the upstream gcode
// path does at bbs_3mf.cpp:1640-1643 (mz_zip_reader_extract_to_mem on the
// thumbnail_file entry), just done here because the model-load path skips it.
// tdefl PNG is lossless, so the decoded pixels are the exact saved pixels
// (Phase 96 format symmetry holds for the decode).
//
// File-local (not a member, not in the public header) -- matches the
// qimageToThumbnailData design. plateIndex is 0-based, matching
// PlateData::plate_index; the archive entry is 1-based (Metadata/plate_1.png
// for plateIndex 0), matching the writer at bbs_3mf.cpp:6550.
QImage extractPlateThumbnailFrom3mf(const QString &archivePath, int plateIndex)
{
  QImage thumb;  // null by default; an empty/non-existent entry leaves it null
  if (archivePath.isEmpty() || plateIndex < 0)
    return thumb;

  const std::string pathUtf8 = QDir::toNativeSeparators(archivePath).toStdString();
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, pathUtf8))
    return thumb;

  const std::string entry = "Metadata/plate_" + std::to_string(plateIndex + 1) + ".png";
  const int index = mz_zip_reader_locate_file(&archive, entry.c_str(), nullptr, 0);
  if (index >= 0) {
    mz_zip_archive_file_stat stat;
    if (mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat)) {
      const size_t size = stat.m_uncomp_size;
      std::vector<unsigned char> buf(size);
      if (mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(index), buf.data(), size, 0))
        thumb.loadFromData(buf.data(), size, "PNG");
    }
  }
  Slic3r::close_zip_reader(&archive);
  return thumb;
}

bool extractBedGeometryFrom3mf(const QString &archivePath,
                                      int &widthMm, int &depthMm)
{
  widthMm = 0;
  depthMm = 0;
  if (archivePath.isEmpty())
    return false;

  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return false;

  QByteArray payload;
  const int index = mz_zip_reader_locate_file(&archive, "Metadata/project_settings.config",
                                              nullptr, 0);
  if (index >= 0) {
    mz_zip_archive_file_stat stat;
    if (mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat)
        && stat.m_uncomp_size <= 1024 * 1024) {
      payload.resize(static_cast<int>(stat.m_uncomp_size));
      if (!mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(index),
                                        payload.data(), payload.size(), 0))
        payload.clear();
    }
  }
  Slic3r::close_zip_reader(&archive);
  if (payload.isEmpty())
    return false;

  // ConfigOptionPoints serializes as "XxY" points (string or per-point
  // array); the shared normalizer handles every entry form.
  const QJsonDocument doc = QJsonDocument::fromJson(payload);
  if (!doc.isObject())
    return false;
  const auto points = owzx::printableAreaPointsMm(
      doc.object().value(QLatin1String("printable_area")).toVariant());
  if (points.isEmpty())
    return false;
  double minX = points.first().x(), maxX = minX;
  double minY = points.first().y(), maxY = minY;
  for (const auto &point : points) {
    minX = std::min(minX, point.x());
    maxX = std::max(maxX, point.x());
    minY = std::min(minY, point.y());
    maxY = std::max(maxY, point.y());
  }
  if (maxX - minX > std::numeric_limits<int>::max() ||
      maxY - minY > std::numeric_limits<int>::max())
    return false;
  widthMm = qRound(maxX - minX);
  depthMm = qRound(maxY - minY);
  return widthMm > 0 && depthMm > 0;
}

static QJsonObject readProjectSettings(const QString &archivePath)
{
  if (archivePath.isEmpty())
    return {};
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return {};
  QByteArray payload;
  const int index = mz_zip_reader_locate_file(&archive, "Metadata/project_settings.config",
                                              nullptr, 0);
  if (index >= 0) {
    mz_zip_archive_file_stat stat;
    if (mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat)
        && stat.m_uncomp_size <= 16 * 1024 * 1024) {
      payload.resize(static_cast<int>(stat.m_uncomp_size));
      if (!mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(index),
                                        payload.data(), payload.size(), 0))
        payload.clear();
    }
  }
  Slic3r::close_zip_reader(&archive);
  return QJsonDocument::fromJson(payload).object();
}

QHash<QString, QVariant> projectConfigForRestore(const Slic3r::DynamicPrintConfig &loadedConfig,
                                               const QString &archivePath)
{
  QHash<QString, QVariant> valuesByKey;
  // Only restore explicitly stored bed geometry. Engine defaults must
  // not replace the selected machine's bed. ConfigViewModel routes these
  // options to the printer tier, which is cleared when changing machines.
  const auto settings = readProjectSettings(archivePath);
  for (const auto *name : {"printer_preset_id", "filament_preset_id", "print_preset_id",
                           "filament_presets"}) {
    const QString key = QString::fromLatin1(name);
    const QString value = settings.value(key).toString();
    if (!value.isEmpty())
      valuesByKey.insert(key, value);
  }
  const std::set<std::string> bedKeysSkip = {
      "printable_area", "printable_height", "bed_exclude_area"};
  for (const auto &key_str : loadedConfig.keys())
  {
    const QString key = QString::fromStdString(key_str);
    if (bedKeysSkip.count(key_str) && !settings.contains(key))
      continue;
    const auto *opt = loadedConfig.option(key_str);
    if (!opt) continue;

    if (const auto *strings = dynamic_cast<const Slic3r::ConfigOptionStrings *>(opt))
    {
      QStringList values;
      for (const auto &value : strings->values)
        values.append(QString::fromStdString(value));
      valuesByKey[key] = values;
    }
    // Dispatch by option type, not storage inheritance. Generic enums
    // derive from Int and FloatOrPercent derives from Float. Both need
    // the serializer below to retain their symbolic name or unit.
    else if (opt->type() == Slic3r::coFloat || opt->type() == Slic3r::coPercent)
      valuesByKey[key] = opt->getFloat();
    else if (opt->type() == Slic3r::coInt)
      valuesByKey[key] = opt->getInt();
    else if (dynamic_cast<const Slic3r::ConfigOptionBool*>(opt))
      valuesByKey[key] = dynamic_cast<const Slic3r::ConfigOptionBool*>(opt)->value != 0;
    else
    {
      try { valuesByKey[key] = QString::fromStdString(opt->serialize()); }
      catch (...) {}
    }
  }

  // The engine drops keys outside its schema. Preserve provenance alongside
  // the recipe columns, but never promote arbitrary JSON into slice options.
  const auto flags = loadedConfig.option<Slic3r::ConfigOptionBools>("filament_is_mixed");
  if (flags && std::any_of(flags->values.begin(), flags->values.end(), [](auto v) { return v != 0; })) {
    const auto key = QStringLiteral("owzx_mixed_color_source");
    const auto sources = settings.value(key).toArray();
    QStringList list;
    if (size_t(sources.size()) == flags->values.size() && owzx::formatProjectConfigJsonArray(sources, list))
      valuesByKey.insert(key, list);
  }
  return valuesByKey;
}

// C6: the preset selection + per-slot colours of a 3MF project, from the
// same Metadata/project_settings.config JSON the bed geometry comes from.
// Upstream (Orca/CP) writes printer_settings_id / print_settings_id /
// filament_settings_id / filament_colour there; OWzx additionally writes
// printer_preset_id / filament_preset_id / print_preset_id / filament_presets.
QVariantMap readProjectPresetSelection(const QString &archivePath)
{
  QVariantMap selection;
  const auto root = readProjectSettings(archivePath);
  for (const char *key : {"printer_settings_id", "print_settings_id", "printer_preset_id",
                          "filament_preset_id", "print_preset_id", "filament_presets"}) {
    const QJsonValue v = root.value(QLatin1String(key));
    if (v.isString() && !v.toString().isEmpty())
      selection.insert(QLatin1String(key), v.toString());
  }
  for (const char *key : {"filament_settings_id", "filament_colour"}) {
    const QJsonValue v = root.value(QLatin1String(key));
    QStringList list;
    if (v.isArray()) {
      owzx::formatProjectConfigJsonArray(v.toArray(), list);
    } else if (v.isString() && !v.toString().isEmpty()) {
      std::vector<std::string> decoded;
      if (Slic3r::unescape_strings_cstyle(v.toString().toStdString(), decoded)) {
        list.reserve(qsizetype(decoded.size()));
        for (const std::string &entry : decoded)
          list.append(QString::fromUtf8(entry.c_str(), qsizetype(entry.size())));
      } else {
        list = v.toString().split(QLatin1Char(';'));
      }
    }
    if (!list.isEmpty())
      selection.insert(QLatin1String(key), list);
  }
  const auto isBoolean = [](const Slic3r::ConfigOptionDef *def) {
    return def && (def->type == Slic3r::coBool || def->type == Slic3r::coBools);
  };
  // Import the remaining effective project parameters so reloads preserve
  // saved slicing state. Keep coStrings arrays as QStringList even when
  // single-element so scripts (e.g. filament_start_gcode starting with ';')
  // bypass C-style semicolon splitting in SliceConfigBuilder.
  for (auto it = root.constBegin(); it != root.constEnd(); ++it)
  {
    const QString key = it.key();
    if (selection.contains(key))
      continue;
    const QJsonValue v = it.value();
    if (v.isArray() && (key == QLatin1String("printable_area") || key == QLatin1String("bed_shape")))
    {
      selection.insert(key, v.toVariant());
      continue;
    }
    const Slic3r::ConfigOptionDef *optDef = Slic3r::print_config_def.get(key.toStdString());
    if (v.isString())
    {
      const QString s = v.toString();
      if (s.isEmpty() && !(optDef && optDef->type == Slic3r::coString &&
                           key.endsWith(QLatin1String("_gcode"))))
        continue;
      selection.insert(key, isBoolean(optDef) ? owzx::projectBoolValues(s) : s);
    }
    else if (v.isDouble())
    {
      selection.insert(key, v.toDouble());
    }
    else if (v.isBool())
    {
      selection.insert(key, v.toBool());
    }
    else if (v.isArray())
    {
      QStringList list;
      if (!owzx::formatProjectConfigJsonArray(v.toArray(), list) || list.isEmpty())
        continue;
      if (isBoolean(optDef))
        for (QString &entry : list)
          entry = owzx::projectBoolToken(entry);
      if ((optDef && optDef->type == Slic3r::coStrings) || key == "filament_presets")
        selection.insert(key, list);
      else if (list.size() == 1)
        selection.insert(key, list.front());
      else
        selection.insert(key, list);
    }
  }
  return selection;
}

static constexpr const char *kOwzxPlateStateEntry = "Metadata/owzx_plate_state.json";
static constexpr const char *kOwzxParametricCadEntry = "Metadata/owzx_parametric_cad.json";
static constexpr mz_uint64 kMaxParametricCadBytes = 4 * 1024 * 1024;
static constexpr int kMaxPlateStateBytes = 1024 * 1024;

// Only process options that cannot carry scripts, paths or preset identities.
// Keep the native model_settings.config plate metadata authoritative.
static const Slic3r::ConfigOptionDef *plateProcessDefinition(const std::string &key)
{
  using namespace Slic3r;
  static const auto keys = [] {
    const auto &process = Preset::print_options();
    std::unordered_set<std::string> result(process.begin(), process.end());
    for (const auto &k : Preset::printer_options()) result.erase(k);
    for (const auto &k : Preset::filament_options()) result.erase(k);
    for (const auto *k : {"curr_bed_type", "print_sequence", "spiral_mode", "skirt_start_angle",
                          "first_layer_print_sequence", "other_layers_print_sequence",
                          "other_layers_print_sequence_nums", "print_extruder_id",
                          "wiping_volumes_extruders", "single_extruder_multi_material_priming"})
      result.erase(k);
    return result;
  }();
  if (!keys.count(key) || key.find("filament") != std::string::npos)
    return nullptr;
  const auto *def = print_config_def.get(key);
  if (!def) return nullptr;
  switch (def->type) {
  case coBool: case coBools: case coEnum: case coInt:
  case coFloat: case coFloats: case coPercent:
  case coFloatOrPercent: case coFloatsOrPercents:
    return def;
  default:
    return nullptr;
  }
}

static std::shared_ptr<const Slic3r::DynamicPrintConfig> readPlateProcessOverrides(const QJsonObject &values)
{
  using namespace Slic3r;
  if (values.isEmpty()) return {};
  auto config = std::make_shared<DynamicPrintConfig>();
  for (auto it = values.begin(); it != values.end(); ++it) {
    const auto key = it.key().toStdString();
    const auto *def = plateProcessDefinition(key);
    const QString text = it.value().toString();
    if (!def || text.isEmpty() || text.size() > 4096) continue;
    if (def->type != coEnum) {
      const auto parts = text.split(QLatin1Char(','));
      if (parts.size() > ((def->type & coVectorType) ? MAXIMUM_EXTRUDER_NUMBER : 1)) continue;
      bool valid = true;
      for (QString part : parts) {
        if (part.endsWith(QLatin1Char('%'))) part.chop(1);
        bool ok = false;
        const double n = def->type == coInt ? part.toInt(&ok) : part.toDouble(&ok);
        if (!ok || !std::isfinite(n) || n < def->min || n > def->max ||
            ((key == "layer_height" || key == "initial_layer_print_height") && n <= 0)) {
          valid = false;
          break;
        }
      }
      if (!valid) continue;
    }
    try {
      // Some upstream deserializers accept a numeric prefix. Require the
      // exact canonical form written by the same typed option.
      const auto encoded = text.toStdString();
      std::unique_ptr<ConfigOption> option(def->create_default_option());
      if (option && option->deserialize(encoded) && option->serialize() == encoded)
        config->set_key_value(key, option.release());
    } catch (const std::exception &) {
      // One malformed field must not discard the other plate settings.
    }
  }
  return config;
}

void applyOwzxPlateSettings(OWzx::PartPlate &plate, const OwzxPlateFilamentState &state)
{
  if (state.printable.has_value()) plate.setPrintable(*state.printable);
  if (state.processOverrides) plate.config().apply(*state.processOverrides);
}

OwzxPlateFilamentStates readOwzxPlateFilamentStates(const QString &archivePath)
{
  OwzxPlateFilamentStates states;
  if (archivePath.isEmpty())
    return states;

  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return states;

  const int entryIndex = mz_zip_reader_locate_file(&archive, kOwzxPlateStateEntry, nullptr, 0);
  if (entryIndex >= 0)
  {
    mz_zip_archive_file_stat stat;
    if (mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(entryIndex), &stat) &&
        stat.m_uncomp_size <= kMaxPlateStateBytes)
    {
      QByteArray payload(static_cast<int>(stat.m_uncomp_size), Qt::Uninitialized);
      if (mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(entryIndex),
                                       payload.data(), payload.size(), 0))
      {
        const QJsonDocument document = QJsonDocument::fromJson(payload);
        const QJsonArray plates = document.object().value(QStringLiteral("plates")).toArray();
        for (const QJsonValue &value : plates)
        {
          const QJsonObject plate = value.toObject();
          const int index = plate.value(QStringLiteral("index")).toInt(-1);
          const int mode = plate.value(QStringLiteral("filamentMapMode")).toInt(-1);
          if (index < 0 || mode < int(OWzx::FilamentMapMode::fmmAutoForFlush) ||
              mode > int(OWzx::FilamentMapMode::fmmDefault))
            continue;

          OwzxPlateFilamentState state;
          state.mode = mode;
          const auto printable = plate.value(QStringLiteral("printable"));
          if (printable.isBool()) state.printable = printable.toBool();
          state.processOverrides = readPlateProcessOverrides(
              plate.value(QStringLiteral("processOverrides")).toObject());
          for (const QJsonValue &mapValue : plate.value(QStringLiteral("filamentMaps")).toArray())
          {
            if (mapValue.isDouble())
              state.maps.append(mapValue.toInt());
          }
          // Multi-nozzle batch A: the nozzle/volume map arrays are optional
          // (older sidecars predate them; absent = fall back to the engine
          // channel).
          for (const QJsonValue &mapValue :
               plate.value(QStringLiteral("filamentNozzleMap")).toArray())
          {
            if (mapValue.isDouble())
              state.nozzleMap.append(mapValue.toInt());
          }
          for (const QJsonValue &mapValue :
               plate.value(QStringLiteral("filamentVolumeMap")).toArray())
          {
            if (mapValue.isDouble())
              state.volumeMap.append(mapValue.toInt());
          }
          states.insert(index, state);
        }
      }
    }
  }

  Slic3r::close_zip_reader(&archive);
  return states;
}

QByteArray readOwzxParametricCadBytes(const QString &archivePath)
{
  if (archivePath.isEmpty())
    return {};
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return {};
  const auto closeArchive = qScopeGuard([&] { Slic3r::close_zip_reader(&archive); });
  const int entryIndex = mz_zip_reader_locate_file(&archive, kOwzxParametricCadEntry, nullptr, 0);
  if (entryIndex < 0)
    return {};
  mz_zip_archive_file_stat stat;
  if (!mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(entryIndex), &stat) ||
      stat.m_uncomp_size == 0 || stat.m_uncomp_size > kMaxParametricCadBytes)
    return {};
  QByteArray payload(static_cast<int>(stat.m_uncomp_size), Qt::Uninitialized);
  if (!mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(entryIndex),
                                    payload.data(), payload.size(), 0))
    return {};
  return payload;
}

// G-13: in-project embedded presets saved by upstream-compatible writers
// (Metadata/{process,filament,machine}_settings_N.config, JSON dumped from a
// DynamicPrintConfig). Qt6 reads them with mz directly -- Model::read_from_file
// discards load_bbs_3mf's project_presets output parameter.
static QVariantMap parseEmbeddedPresetJson(const QByteArray &payload, const QString &idKey,
                                          QString *nameOut)
{
  QVariantMap values;
  const QJsonDocument document = QJsonDocument::fromJson(payload);
  if (!document.isObject())
    return values;
  const QJsonObject root = document.object();
  // G-13: filament_settings_id is a ConfigOptionStrings (JSON array of one
  // name); the scalar *_settings_id keys are JSON strings. Accept both.
  const QJsonValue idValue = root.value(idKey);
  QString name = idValue.toString();
  if (name.isEmpty() && idValue.isArray() && !idValue.toArray().isEmpty())
    name = idValue.toArray().first().toString();
  if (name.isEmpty())
    return values;
  static const QSet<QString> kHeaderKeys = {
      QStringLiteral("version"), QStringLiteral("name"),
      QStringLiteral("from"), QStringLiteral("is_custom")};
  for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
    // The CLI also forwards these entries when re-exporting the project.
    if (kHeaderKeys.contains(it.key()) || it.key() == QStringLiteral("post_process"))
      continue;
    const QJsonValue v = it.value();
    if (v.isArray()) {
      QStringList parts;
      for (const QJsonValue &element : v.toArray())
        parts << element.toVariant().toString();
      values.insert(it.key(), parts);
    } else {
      values.insert(it.key(), v.toVariant());
    }
  }
  *nameOut = name;
  return values;
}

QVariantList readProjectEmbeddedPresets(const QString &archivePath)
{
  QVariantList presets;
  if (archivePath.isEmpty())
    return presets;

  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return presets;

  // The archive numbers presets separately within each category
  // (bbs_3mf.cpp:8224). Inactive presets must survive a project round trip.
  static const QRegularExpression pathPattern(
      QStringLiteral(R"(^Metadata/(process|filament|machine)_settings_[1-9][0-9]*\.config$)"));
  const mz_uint count = mz_zip_reader_get_num_files(&archive);
  for (mz_uint index = 0; index < count; ++index)
  {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&archive, index, &stat) ||
        stat.m_uncomp_size > 4 * 1024 * 1024)
      continue;
    const auto match = pathPattern.match(QString::fromUtf8(stat.m_filename));
    if (!match.hasMatch())
      continue;
    QByteArray payload(static_cast<int>(stat.m_uncomp_size), Qt::Uninitialized);
    if (!mz_zip_reader_extract_to_mem(&archive, index, payload.data(), payload.size(), 0))
      continue;

    const auto type = match.captured(1);
    const int category = type == "process" ? PresetService::PrintCat
                       : type == "filament" ? PresetService::FilamentCat : PresetService::PrinterCat;
    const QString key = category == PresetService::PrintCat ? QStringLiteral("print_settings_id")
                      : category == PresetService::FilamentCat ? QStringLiteral("filament_settings_id")
                                                              : QStringLiteral("printer_settings_id");
    QString name;
    auto values = parseEmbeddedPresetJson(payload, key, &name);
    const auto inherits = values.take(QStringLiteral("inherits"));
    if (!name.isEmpty() && !values.isEmpty())
      presets.append(QVariantMap{{"category", category}, {"name", name},
                                 {"values", values}, {"inherits", inherits}});
  }

  Slic3r::close_zip_reader(&archive);
  return presets;
}

// Copy compressed entries directly into the atomic destination, adding
// our lossless per-plate mapping before publication. Never unlink the old
// archive or expose a project without its nozzle assignments.
static bool publishProjectArchive(const QString &staged, const QString &destination,
                                  const QByteArray &payload, const QByteArray &parametricCadBytes,
                                  const std::atomic_bool *cancel)
{
  // Never publish a sidecar larger than our reader can restore.
  if (payload.size() > kMaxPlateStateBytes) return false;
  if (static_cast<mz_uint64>(parametricCadBytes.size()) > kMaxParametricCadBytes) return false;
  mz_zip_archive source{};
  if (!Slic3r::open_zip_reader(&source, QDir::toNativeSeparators(staged).toStdString()))
    return false;
  const auto closeReader = qScopeGuard([&] { Slic3r::close_zip_reader(&source); });
  QSaveFile output(destination);
  output.setDirectWriteFallback(false);
  if (!output.open(QIODevice::WriteOnly))
    return false;

  mz_zip_archive target{};
  target.m_pIO_opaque = &output;
  target.m_pWrite = [](void *opaque, mz_uint64 offset, const void *data, size_t size) -> size_t {
    auto &file = *static_cast<QSaveFile *>(opaque);
    if (file.pos() != qint64(offset) && !file.seek(qint64(offset)))
      return 0;
    return file.write(static_cast<const char *>(data), qint64(size)) == qint64(size) ? size : 0;
  };
  if (!mz_zip_writer_init_v2(&target, 0, mz_zip_is_zip64(&source) ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0))
    return false;
  const auto closeWriter = qScopeGuard([&] { mz_zip_writer_end(&target); });
  const int previousState = mz_zip_reader_locate_file(&source, kOwzxPlateStateEntry, nullptr, 0);
  const int previousCad = mz_zip_reader_locate_file(&source, kOwzxParametricCadEntry, nullptr, 0);
  const mz_uint count = mz_zip_reader_get_num_files(&source);
  for (mz_uint index = 0; index < count; ++index)
  {
    if (cancel && cancel->load())
      return false;
    if (int(index) != previousState && int(index) != previousCad &&
        !mz_zip_writer_add_from_zip_reader(&target, &source, index))
      return false;
  }
  if (!payload.isEmpty() &&
      !mz_zip_writer_add_mem(&target, kOwzxPlateStateEntry, payload.constData(),
                             size_t(payload.size()), MZ_DEFAULT_COMPRESSION))
    return false;
  if (!parametricCadBytes.isEmpty() &&
      !mz_zip_writer_add_mem(&target, kOwzxParametricCadEntry, parametricCadBytes.constData(),
                             size_t(parametricCadBytes.size()), MZ_DEFAULT_COMPRESSION))
    return false;
  return mz_zip_writer_finalize_archive(&target)
      && !(cancel && cancel->load()) && output.commit();
}

// v3.0 Phase 18 (D-10): build a PlateData list from a PartPlateList so multi-plate
// state round-trips through store_bbs_3mf. The caller (saveProject) must
// release_PlateData_list() after use to free the heap PlateData objects.
// File-local free function (not a member) to keep libslic3r/Format/bbs_3mf.hpp
// out of the public header.
// Source truth: upstream PartPlate::store_to_3mf_structure (PartPlate.cpp:6160).
Slic3r::PlateDataPtrs buildPlateDataList(const OWzx::PartPlateList *plateList)
{
  Slic3r::PlateDataPtrs result;
  if (!plateList) return result;
  for (int i = 0; i < plateList->plateCount(); ++i) {
    const OWzx::PartPlate *p = plateList->plate(i);
    Slic3r::PlateData *pd = new Slic3r::PlateData();
    pd->plate_index = i;
    pd->plate_name = p ? p->name() : std::string();
    pd->locked = p ? p->isLocked() : false;

    // Instance-level membership → objects_and_instances (vector<pair<int,int>>).
    if (p) {
      for (const auto &pr : p->objToInstanceSet())
        pd->objects_and_instances.emplace_back(pr.first, pr.second);
    }

    // Per-plate config (DynamicPrintConfig) — copy the PartPlate config (D-04 truth).
    if (p) {
      pd->config = p->config();
      // Bed-type / print-sequence / spiral live inside config (PlateData has no
      // standalone fields). Write them as config keys so they round-trip; these
      // are the same keys SliceService reads (SliceService.cpp:379-403).
      // curr_bed_type / print_sequence / filament_map_mode are coEnum options
      // (PrintConfig.cpp:1072,1829,2495); ConfigOptionEnum<T> overrides setInt
      // (Config.hpp:1989) so setInt is valid for them. spiral_mode is a coBool
      // option (PrintConfig.cpp:5822); ConfigOptionBool does NOT override setInt
      // (Config.hpp:1809 -- the base ConfigOption::setInt at Config.hpp:275
      // throws BadOptionTypeException "Calling ConfigOption::setInt on a
      // non-int ConfigOption"), so it MUST be written via the typed
      // ConfigOptionBool accessor. Phase 97 (THUMBRT round-trip) exposed this:
      // the first test to drive saveProject with a real model crashed in
      // buildPlateDataList on the spiral_mode setInt. Mirrors upstream
      // set_key_value("spiral_mode", new ConfigOptionBool(...)) (Plater.cpp).
      if (auto *opt = pd->config.option("curr_bed_type", true))
        opt->setInt(p->bedType());
      syncPlatePrintSequenceConfig(pd->config, p->printSequence());
      if (auto *opt = pd->config.option<Slic3r::ConfigOptionBool>("spiral_mode", true))
        opt->value = (p->spiralMode() != 0);
      // v5.16 (PLATE-03): persist the per-plate filament sequences into the
      // upstream plate config block (bbs_3mf.cpp:7458-7500 writes
      // FIRST_LAYER_PRINT_SEQUENCE / OTHER_LAYERS_PRINT_SEQUENCE[_NUMS]).
      if (p->firstLayerSeqChoice() != 0) {
        if (auto *opt = pd->config.option<Slic3r::ConfigOptionInts>("first_layer_print_sequence", true)) {
          const auto &o = p->firstLayerSeqOrder();
          opt->values.assign(o.begin(), o.end());
        }
      } else {
        pd->config.erase("first_layer_print_sequence");
      }
      if (p->otherLayersSeqChoice() != 0) {
        const auto &entries = p->otherLayersSeqEntries();
        if (auto *opt = pd->config.option<Slic3r::ConfigOptionInts>("other_layers_print_sequence", true)) {
          opt->values.clear();
          for (const auto &e : entries)
            opt->values.insert(opt->values.end(), e.extruderOrder.begin(), e.extruderOrder.end());
        }
        if (auto *numOpt = pd->config.option("other_layers_print_sequence_nums", true))
          numOpt->setInt(int(entries.size()));
      } else {
        pd->config.erase("other_layers_print_sequence");
        pd->config.erase("other_layers_print_sequence_nums");
      }

      // v3.2 Phase 31 (FMAP-01/02) + v4.5 Phase 107 (FMAP-02): populate
      // filament_maps from the plate's manual mapping (1-based, matching
      // upstream PlateData::filament_maps at bbs_3mf.hpp:98). filament_map_mode
      // is written via the def-respecting coEnum accessor so the bbs_3mf writer
      // (bbs_3mf.cpp:7964-7967) serializes it as the upstream enum-name string
      // ("Auto For Flush"/"Auto For Match"/"Manual"). This is the FM-02
      // forward-compat write. The writer indexes
      // ConfigOptionEnum<FilamentMapMode>::get_enum_names()[getInt()] -- a
      // positional vector of size 3 (PrintConfig.cpp:579-584 has NO "Default"
      // entry, so names[3] is out of bounds). Therefore fmmDefault MUST be
      // resolved to a concrete mode BEFORE persistence (the upstream
      // get_real_filament_map_mode equivalent). Here we resolve fmmDefault ->
      // fmmAutoForFlush (the upstream default, PrintConfig.cpp:2509); a future
      // Phase 108+ readback layer will resolve it against the global config
      // like upstream PartPlate.cpp:317-328. setInt is valid here because
      // ConfigOptionEnum overrides it (Config.hpp:1989); using option(...,true)
      // (NOT set_key_value) keeps the def-created ConfigOptionEnumGeneric type
      // that the writer expects -- an earlier draft used set_key_value with a
      // raw ConfigOptionEnum<FilamentMapMode> which crashed
      // _add_project_config_file_to_archive on the type mismatch.
      int writeMode = int(OWzx::FilamentMapMode::fmmAutoForFlush);
      switch (p->filamentMapMode()) {
        case OWzx::FilamentMapMode::fmmAutoForFlush:
          writeMode = int(OWzx::FilamentMapMode::fmmAutoForFlush); break;
        case OWzx::FilamentMapMode::fmmAutoForMatch:
          writeMode = int(OWzx::FilamentMapMode::fmmAutoForMatch); break;
        case OWzx::FilamentMapMode::fmmManual:
          writeMode = int(OWzx::FilamentMapMode::fmmManual); break;
        // Multi-nozzle batch A: fmmNozzleManual (upstream PrintConfig.hpp:637)
        // is a CONCRETE mode serialized as the "Nozzle Manual" enum name
        // (names[3]); the writer's positional names vector has 5 entries, so
        // the int must round-trip verbatim.
        case OWzx::FilamentMapMode::fmmNozzleManual:
          writeMode = int(OWzx::FilamentMapMode::fmmNozzleManual); break;
        // fmmDefault is the per-plate "inherit from global" sentinel; resolve
        // to the upstream default here so the on-disk int stays in [0,3]
        // (avoids the names[4] OOB in the writer — there is NO "Default"
        // enum name). See FM-02 / FM-07.
        case OWzx::FilamentMapMode::fmmDefault:
        default:
          writeMode = int(OWzx::FilamentMapMode::fmmAutoForFlush); break;
      }
      if (auto *opt = pd->config.option("filament_map_mode", true))
        opt->setInt(static_cast<int>(writeMode));

      // Phase 111 (FMAP-04): also populate pd->config["filament_map"] (a
      // ConfigOptionInts) from the plate's manual mapping, NOT just the
      // pd->filament_maps member. The bbs_3mf model.config writer
      // (_add_model_config_file_to_archive, bbs_3mf.cpp:7969-7980) reads the
      // CONFIG option "filament_map" -- it does NOT read pd->filament_maps
      // (that member is read only by the slice_info.config writer at
      // bbs_3mf.cpp:8207, a separate XML the model-load path does not parse for
      // filament_maps). Without this config write, the <metadata
      // key="filament_maps"> entry is never emitted to model.config and the
      // array is lost on reload -- the deferred gap Phase 107 REVIEW noted in
      // filamentMapModeRoundTripManualPreserved's SCOPE NOTE. Mirrors upstream
      // Plater's set_key_value("filament_map", new ConfigOptionInts(...))
      // pattern (the def-respecting option<T>(...,true) form avoids the type-
      // mismatch crash an earlier Phase 107 draft hit on filament_map_mode).
      // The reader (bbs_3mf.cpp:4450-4459) parses this back into both
      // plate->filament_maps AND plate->config["filament_map"]; ProjectService
      // reads plate->filament_maps, so the array now survives save->reload.
      if (!p->filamentMaps().empty()) {
        if (auto *opt = pd->config.option<Slic3r::ConfigOptionInts>("filament_map", true))
          opt->values = p->filamentMaps();
      }
      // pd->filament_maps member: the slice_info.config writer reads this
      // member FIRST (bbs_3mf.cpp:8763 plate_data->filament_maps, falling
      // back to config["filament_map"]) to derive per-filament nozzle group
      // ids; mirror it here so .gcode.3mf exports of plates authored on this
      // plate carry the same map the project save does.
      pd->filament_maps = p->filamentMaps();

      // Multi-nozzle batch A: per-filament nozzle/volume plate maps. The
      // bbs_3mf model.config writer emits the upstream "filament_volume_maps"
      // plate metadata from config["filament_volume_map"]
      // (bbs_3mf.cpp:8546-8557, gated on filament_map_mode being present —
      // always true here since we write it above) and the reader parses it
      // back into plate->config["filament_volume_map"] with the upstream
      // Hybrid clamp (>1 -> 0, bbs_3mf.cpp:4707-4716). filament_nozzle_map
      // has NO upstream plate-metadata attr (the engine recomputes it at
      // slice time), so it round-trips through the owzx_plate_state sidecar
      // (publishProjectArchive) — writing it into pd->config would
      // be dead weight the upstream writer drops.
      if (!p->filamentVolumeMap().empty()) {
        if (auto *opt = pd->config.option<Slic3r::ConfigOptionInts>("filament_volume_map", true))
          opt->values = p->filamentVolumeMap();
      }

      // Phase 96 (THUMBWRITE-01): populate plate_thumbnail from the plate's
      // captured QImage cache (PartPlate::thumbnail(), populated by Phase 95
      // QRhi capture). The writer emits the XML <metadata thumbnail_file=
      // "Metadata/plate_N.png"> reference when plate_thumbnail.is_valid()
      // (bbs_3mf.cpp:7987) and writes the PNG bytes from StoreParams::
      // thumbnail_data (bbs_3mf.cpp:6133 — wired in saveProject). Empty cache
      // -> empty ThumbnailData -> writer silently skips (graceful). The guard
      // !thumbnail().isNull() ensures plates with no captured thumbnail (never
      // viewed, or cache invalidated by a content change per PartPlate.h:116,
      // 157,163) leave plate_thumbnail at its default — no regression when no
      // capture exists. pd->plate_thumbnail is a value ThumbnailData member
      // (bbs_3mf.hpp:80), owned by pd which saveProject frees via
      // release_PlateData_list (no separate lifetime management here).
      if (!p->thumbnail().isNull())
        pd->plate_thumbnail = qimageToThumbnailData(p->thumbnail());
    }

    result.push_back(pd);
  }
  return result;
}

/// Capture plate assignments with the rest of the GUI-thread snapshot.
QByteArray buildOwzxPlateFilamentStateBytes(const OWzx::PartPlateList *plateList)
{
  QJsonArray plateStates;
  if (plateList)
  {
    for (int plateIndex = 0; plateIndex < plateList->plateCount(); ++plateIndex)
    {
      const OWzx::PartPlate *plate = plateList->plate(plateIndex);
      if (!plate)
        continue;

      QJsonObject plateState;
      plateState.insert(QStringLiteral("index"), plateIndex);
      plateState.insert(QStringLiteral("filamentMapMode"), int(plate->filamentMapMode()));
      QJsonArray maps;
      for (int map : plate->filamentMaps())
        maps.append(map);
      plateState.insert(QStringLiteral("filamentMaps"), maps);
      // Multi-nozzle batch A: the per-filament nozzle/volume maps (see
      // OwzxPlateFilamentState for the CP-DIALECT storage rationale).
      QJsonArray nozzleMaps;
      for (int map : plate->filamentNozzleMap())
        nozzleMaps.append(map);
      plateState.insert(QStringLiteral("filamentNozzleMap"), nozzleMaps);
      QJsonArray volumeMaps;
      for (int map : plate->filamentVolumeMap())
        volumeMaps.append(map);
      plateState.insert(QStringLiteral("filamentVolumeMap"), volumeMaps);
      plateState.insert(QStringLiteral("printable"), plate->isPrintable());
      QJsonObject overrides;
      for (const auto &key : plate->config().keys()) {
        if (plateProcessDefinition(key))
          overrides.insert(QString::fromStdString(key),
                           QString::fromStdString(plate->config().opt_serialize(key)));
      }
      if (!overrides.isEmpty())
        plateState.insert(QStringLiteral("processOverrides"), overrides);
      plateStates.append(plateState);
    }
  }
  QJsonObject stateRoot;
  stateRoot.insert(QStringLiteral("version"), 1);
  stateRoot.insert(QStringLiteral("plates"), plateStates);
  return QJsonDocument(stateRoot).toJson(QJsonDocument::Compact);
}

} // namespace OWzx::ProjectInternal

namespace OWzx::ProjectInternal {

// ── U8 (保存/自动备份移 worker): writer payload ────────────────────────────
// store_bbs_3mf serializes — and per its own contract may even mutate — the
// Model it is handed (bbs_3mf.hpp:305-307 "The model could be modified during
// the export process"). Handing it the live model_ from a worker thread would
// race every GUI-thread edit (drag/undo/delete/plate rebind), so the ENTIRE
// writer input set is snapshotted on the GUI thread first and the worker only
// ever sees payload-owned objects:
//   - a DEEP copy of model_ (Model copy ctor Model.hpp:1600 → assign_copy
//     Model.cpp:61-79 → ModelObject::new_copy per object: meshes/volumes/
//     config deep-copied; object ORDER preserved, so the (object, instance)
//     index pairs carried by PlateData::objects_and_instances stay valid
//     against the copy),
//   - PlateData copies via buildPlateDataList (config/name/lock/membership/
//     thumbnail reads only — PlateData holds index pairs, no ModelObject
//     pointers, bbs_3mf.hpp:83-107),
//   - per-plate thumbnail bytes copied out of the GUI-owned QImage caches,
//   - the preset overlay + embedded presets materialized into writer-owned
//     Slic3r::Preset / DynamicPrintConfig objects.
// The payload owns every pointer target StoreParams borrows (params.path is a
// std::string; model/config/thumbnail_data/plate_data_list/project_presets
// all point into these members), and is destroyed only after the worker's
// store call returns — nothing outlives the writer. The sync storeProject3mf
// path builds the identical payload and stores it inline, so the two paths
// cannot drift.

// U8: builds the entire store_bbs_3mf input set on the calling (GUI) thread
// without writing the target archive (the G-13 preset staging dir aside —
// the same transient QTemporaryDir the pre-U8 body created per call).
// Returns false when there is nothing to store (no Model); the caller maps
// that to its own error contract. Never mutates live state.
bool buildProjectSavePayload(const Slic3r::Model *liveModel,
                                    const OWzx::PartPlateList *plateList,
                                    const QVariantMap &configOverlay,
                                    const QVariantList &embeddedPresets,
                                    const QString &filePath,
                                    ProjectSavePayload &out)
{
  if (!liveModel)
    return false;

  out.modelCopy = new Slic3r::Model(*liveModel);

  // Real 3MF export via store_bbs_3mf (对齐上游 Plater::export_3mf → store_bbs_3mf)
  // LIFETIME: StoreParams::path is a borrowed const char* (bbs_3mf.hpp:211),
  // so the UTF-8 bytes MUST live in a named local that outlives the
  // store_bbs_3mf call below. Assigning filePath.toUtf8().constData() here
  // dangles at the end of the statement; the heavy allocations between the
  // assignment and the writer (buildPlateDataList, thumbnail vectors, the
  // overlay config) then recycle that heap block, and store_bbs_3mf opens a
  // corrupted path -- the G-11 "tmp never created" full-suite failure was
  // exactly this (boost log showed the path reduced to garbage with embedded
  // control bytes). Same contract as the snapshot writer above (pathBytes).
  // (U8: params.path is a std::string member of the payload now, so the
  // bytes outlive the store call on the worker too.)
  const QByteArray storePathUtf8 = filePath.toUtf8();
  out.params.path = storePathUtf8.constData();
  out.params.model = out.modelCopy;
  // G-04: align the save strategy with upstream save_project
  // (Plater.cpp:12136: strategy | Zip64; the project strategy carries
  // FullPathSources + ShareMesh + SplitModel). FullPathSources preserves
  // source references; ShareMesh dedups meshes shared by duplicated
  // objects; SplitModel (0x1000|ProductionExt) enables the 3MF production
  // layout the multi-plate/plate-data writer targets.
  out.params.strategy = static_cast<Slic3r::SaveStrategy>(
      static_cast<unsigned int>(Slic3r::SaveStrategy::Zip64)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::FullPathSources)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::ShareMesh)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SplitModel));

  // G-13 (upstream save_project, Plater.cpp:12125-12143): embed the tier
  // selections pushed by BackendContext (setProjectEmbeddedPresets) as
  // project presets. The writer serializes each Preset::config to JSON under
  // the model's backup path and archives it as
  // Metadata/{process,filament,machine}_settings_N.config; the reader names
  // the preset from the *_settings_id key, which is forced to the preset
  // name here. Same push-before-save pattern as setProjectConfigOverlay
  // (PSET2-06).
  // (U8: the backup path goes on the payload's Model COPY — the pre-U8 body
  // set it on the live model_ and reset it after the store within the same
  // synchronous block, so no observer could ever see it; the copy-only
  // variant is observably identical while keeping the live model untouched
  // while the worker runs.)
  QTemporaryDir &embedDir = out.embedDir;
  if (!embeddedPresets.isEmpty() && !embedDir.isValid())
    return false;
  if (!embeddedPresets.isEmpty())
  {
    const std::map<int, Slic3r::Preset::Type> tierTypes = {
      {PresetService::PrinterCat,  Slic3r::Preset::TYPE_PRINTER},
      {PresetService::FilamentCat, Slic3r::Preset::TYPE_FILAMENT},
      {PresetService::PrintCat,    Slic3r::Preset::TYPE_PRINT},
    };
    const std::map<int, const char *> idKeys = {
      {PresetService::PrintCat,    "print_settings_id"},
      {PresetService::FilamentCat, "filament_settings_id"},
      {PresetService::PrinterCat,  "printer_settings_id"},
    };
    auto variantToString = [](const QVariant &value) -> QString {
      if (value.typeId() == QMetaType::Bool)
        return value.toBool() ? QStringLiteral("1") : QStringLiteral("0");
      if (value.type() == QVariant::Double)
        return QString::number(value.toDouble(), 'g', 17);
      return value.toString();
    };
    for (const QVariant &entryVar : embeddedPresets) {
      const QVariantMap entry = entryVar.toMap();
      const int category = entry.value(QStringLiteral("category")).toInt();
      const QString name = entry.value(QStringLiteral("name")).toString();
      const QVariantMap valuesMap = entry.value(QStringLiteral("values")).toMap();
      const auto typeIt = tierTypes.find(category);
      const auto idIt = idKeys.find(category);
      if (typeIt == tierTypes.end() || idIt == idKeys.end() ||
          name.isEmpty() || valuesMap.isEmpty())
        continue;
      auto *preset = new Slic3r::Preset(typeIt->second, name.toStdString(), false);
      preset->loaded = true;
      preset->is_project_embedded = true;
      for (auto it = valuesMap.constBegin(); it != valuesMap.constEnd(); ++it) {
        try {
          const QVariant v = it.value();
          if (v.canConvert<QVariantList>()) {
            const std::string keyStr = it.key().toStdString();
            const auto *def = Slic3r::print_config_def.get(keyStr);
            if (def && def->type == Slic3r::coStrings) {
              std::vector<std::string> strings;
              for (const QVariant &element : v.toList())
                strings.push_back(element.toString().toStdString());
              preset->config.set_key_value(keyStr, new Slic3r::ConfigOptionStrings(std::move(strings)));
              continue;
            }
            QStringList parts;
            for (const QVariant &element : v.toList())
              parts << variantToString(element);
            const std::string valueStr = parts.join(QStringLiteral(",")).toStdString();
            preset->config.set_deserialize_strict(keyStr, valueStr);
          } else {
            const std::string keyStr = it.key().toStdString();
            const std::string valueStr = variantToString(v).toStdString();
            preset->config.set_deserialize_strict(keyStr, valueStr);
          }
        } catch (...) {
          // Unknown key for this build's schema -- skip it (the embedded
          // preset is a convenience snapshot, not a source of truth).
        }
      }
      // Set typed IDs directly so a filament name is a single list element.
      const std::string idKeyStr(idIt->second);
      const std::string nameStr = name.toStdString();
      if (category == PresetService::FilamentCat)
        preset->config.set_key_value(idKeyStr, new Slic3r::ConfigOptionStrings({nameStr}));
      else
        preset->config.set_key_value(idKeyStr, new Slic3r::ConfigOptionString(nameStr));
      const auto parent = entry.value(QStringLiteral("inherits")).toString();
      if (!parent.isEmpty())
        preset->config.set_key_value("inherits", new Slic3r::ConfigOptionString(parent.toStdString()));
      out.projectPresets.push_back(preset);
    }
    if (!out.projectPresets.empty()) {
      const QString embedPath = embedDir.path();
      QDir().mkpath(embedPath);
      out.modelCopy->set_backup_path(QDir::toNativeSeparators(embedPath).toStdString());
      out.params.project_presets = out.projectPresets;
    }
  }
  // Phase 107-01 diagnostic: StoreParams::config (bbs_3mf.hpp:234) is declared
  // WITHOUT a default member initializer and the empty StoreParams() {}
  // constructor does NOT zero it, so an unassigned params.config is a WILD
  // pointer. store_bbs_3mf dereferences it after a `config != nullptr` guard
  // (bbs_3mf.cpp:6350) which is UB on a wild pointer and intermittently
  // SEGFAULTs in _add_project_config_file_to_archive during ctest.
  // v5.16 (PSET2-06) + R-P0.4: the preset-selection overlay (tier preset ids +
  // filament_presets slots) is embedded as the project config so it round-trips
  // on reload (upstream embeds the PresetBundle selections in the 3MF config,
  // Plater.cpp:12021 full_config_secure). overlayConfig lives in the payload
  // scope for the whole store_bbs_3mf call (GUI build → worker store → payload
  // destruction), which keeps the borrowed pointer valid; an empty overlay
  // keeps config == nullptr so the writer skips the config branch entirely
  // (same as before).
  Slic3r::DynamicPrintConfig &overlayConfig = out.overlayConfig;
  for (auto it = configOverlay.constBegin();
       it != configOverlay.constEnd(); ++it)
  {
    if (it.key() == QLatin1String("printable_area")) {
      const auto points = owzx::printableAreaPointsMm(it.value());
      if (!points.isEmpty()) {
        auto *area = overlayConfig.option<Slic3r::ConfigOptionPoints>("printable_area", true);
        area->values.clear();
        for (const auto &point : points)
          area->values.emplace_back(point.x(), point.y());
      }
      continue;
    }
    // List values (QStringList or QVariantList) serialize as JSON string
    // arrays via ConfigOptionStrings, matching ConfigBase::save_to_json.
    QStringList listValues;
    if (owzx::formatProjectConfigArray(it.value(), listValues)) {
      std::vector<std::string> values;
      values.reserve(size_t(listValues.size()));
      for (const QString &item : listValues)
        values.push_back(item.toStdString());
      overlayConfig.set_key_value(it.key().toStdString(),
                                  new Slic3r::ConfigOptionStrings(std::move(values)));
      continue;
    }
    QString scalar;
    if (!owzx::formatProjectConfigScalar(it.value(), scalar))
      scalar = it.value().toString();
    const std::string keyStd = it.key().toStdString();
    const Slic3r::ConfigOptionDef *optDef = Slic3r::print_config_def.get(keyStd);
    if (optDef && optDef->type == Slic3r::coStrings) {
      std::vector<std::string> decoded;
      if (Slic3r::unescape_strings_cstyle(scalar.toStdString(), decoded) && !decoded.empty()) {
        overlayConfig.set_key_value(keyStd, new Slic3r::ConfigOptionStrings(std::move(decoded)));
        continue;
      }
    }
    overlayConfig.set_key_value(keyStd, new Slic3r::ConfigOptionString(scalar.toStdString()));
  }
  // PLATE-PRINT-LIFECYCLE (batch 4): embed the plate-list bed geometry as
  // typed machine-config options so a project reload restores it. Upstream
  // embeds the printer profile in the 3MF and load_project feeds
  // printable_area/bed_exclude_area/printable_height back through
  // set_bed_shape -> PartPlateList::set_shapes (Plater.cpp:12996-12998,
  // :8135-8169). Keys already present in the overlay win (explicit override).
  // The rect is corner-origin raw profile data, like the upstream config.
  if (plateList && plateList->plateWidth() > 0 && plateList->plateDepth() > 0
      && !overlayConfig.has("printable_area"))
  {
    const double w = plateList->plateWidth();
    const double d = plateList->plateDepth();
    overlayConfig.set_key_value(
        "printable_area",
        new Slic3r::ConfigOptionPoints(
            std::vector<Slic3r::Vec2d>{{0.0, 0.0}, {w, 0.0}, {w, d}, {0.0, d}}));
  }
  if (plateList && plateList->plateHeight() > 0
      && !overlayConfig.has("printable_height"))
  {
    overlayConfig.set_key_value(
        "printable_height",
        new Slic3r::ConfigOptionFloat(double(plateList->plateHeight())));
  }
  if (plateList && !plateList->excludeAreas().empty()
      && !overlayConfig.has("bed_exclude_area"))
  {
    overlayConfig.set_key_value(
        "bed_exclude_area",
        new Slic3r::ConfigOptionPoints(plateList->excludeAreas()));
  }
  // The BBS layer-instruction writer unconditionally dereferences these
  // typed options for pause/template items. Service-only saves and imported
  // partial profiles can omit them. Use the engine defaults in that case.
  for (const auto &entry : liveModel->plates_custom_gcodes) {
    for (const auto &item : entry.second.gcodes) {
      const char *key = item.type == Slic3r::CustomGCode::PausePrint ? "machine_pause_gcode"
                      : item.type == Slic3r::CustomGCode::Template ? "template_custom_gcode"
                      : nullptr;
      if (key && !dynamic_cast<const Slic3r::ConfigOptionString *>(overlayConfig.option(key, true)))
        return false;
    }
  }
  // StoreParams does not initialize this pointer. The sliced-file path
  // still has to populate its typed options after the common snapshot.
  out.params.config = nullptr;

  // v3.0 Phase 18 (D-10): populate plate_data_list so multi-plate state round-trips.
  // Fixes the v2.9 blocker where save lost all plate names/locked/objects/config.
  out.plateData = buildPlateDataList(plateList);
  out.params.plate_data_list = out.plateData;

  // Phase 96 (THUMBWRITE-02) + Phase 98 (THUMBVERIFY, REVIEW MEDIUM-3):
  // populate StoreParams::thumbnail_data with one entry per plate so the
  // writer archives Metadata/plate_{i+1}.png for EVERY plate with a valid
  // cached thumbnail. The writer iterates thumbnail_data by INDEX and maps
  // entry[index] to plate index (bbs_3mf.cpp:6133-6143, name built at 6550 as
  // "Metadata/plate_{index+1}.png"), so the vector MUST be plate-index
  // aligned. buildPlateDataList (above) emits the matching XML <metadata
  // thumbnail_file="Metadata/plate_N.png"> reference per plate (bbs_3mf.cpp
  // :7987). Phase 96 pushed only the current plate as thumbnail_data[0]; for
  // multi-plate projects that left plates > 0 with an XML ref but NO archived
  // PNG bytes, so on reload the read helper (extractPlateThumbnailFrom3mf)
  // could not find the entry and plates > 0 silently lost thumbnails
  // (Phase 97 REVIEW MEDIUM-3). Phase 98 pushes one entry per plate in order.
  // Plates with no cached thumbnail get a default (invalid) ThumbnailData
  // placeholder so indices stay aligned; the writer skips invalid entries
  // (is_valid() guard at bbs_3mf.cpp:6135). The vector guard at
  // bbs_3mf.cpp:6101 only rejects size > plate count, so equal size is valid.
  //
  // LIFETIME: StoreParams::thumbnail_data is vector<ThumbnailData*> (raw
  // pointers, bbs_3mf.hpp:235). The pointed-to ThumbnailData MUST outlive
  // store_bbs_3mf. The vectors are single payload members; we reserve() the
  // full capacity up front and take addresses only AFTER all pushes are done,
  // so no reallocation can invalidate the pointers before store_bbs_3mf
  // returns and the payload is destroyed (U8: that now holds on the worker
  // thread too — the payload outlives the writer on whichever thread runs
  // it).
  std::vector<Slic3r::ThumbnailData> &plateThumbs = out.plateThumbs;
  // G-04: per-view thumbnail families (upstream Plater.cpp:12131-12136 pushes
  // no_light/top/picking vectors into StoreParams). A variant stays an
  // INVALID placeholder when it was never captured -- the writer skips
  // invalid entries (bbs_3mf.cpp is_valid guard), exactly upstream behaviour
  // when generation is skipped.
  std::vector<Slic3r::ThumbnailData> &noLightThumbs = out.noLightThumbs;
  std::vector<Slic3r::ThumbnailData> &topThumbs = out.topThumbs;
  std::vector<Slic3r::ThumbnailData> &pickThumbs = out.pickThumbs;
  if (plateList && plateList->plateCount() > 0)
  {
    plateThumbs.reserve(plateList->plateCount());
    noLightThumbs.reserve(plateList->plateCount());
    topThumbs.reserve(plateList->plateCount());
    pickThumbs.reserve(plateList->plateCount());
    for (int i = 0; i < plateList->plateCount(); ++i)
    {
      const OWzx::PartPlate *p = plateList->plate(i);
      if (p && !p->thumbnail().isNull())
        plateThumbs.push_back(qimageToThumbnailData(p->thumbnail()));
      else
        plateThumbs.push_back(Slic3r::ThumbnailData());  // invalid placeholder
      // G-04: view variants from the per-plate caches (null -> invalid).
      noLightThumbs.push_back(qimageToThumbnailData(p ? p->noLightThumbnail() : QImage()));
      topThumbs.push_back(qimageToThumbnailData(p ? p->topThumbnail() : QImage()));
      pickThumbs.push_back(qimageToThumbnailData(p ? p->pickThumbnail() : QImage()));
    }
    // Take addresses of the non-const ThumbnailData entries and push as raw
    // pointers into StoreParams::thumbnail_data (vector<ThumbnailData*>,
    // bbs_3mf.hpp:235). store_bbs_3mf treats these as read-only inputs
    // (is_valid() + pixels/width/height reads, no mutation). The payload
    // outlives the store call (single members, reserved up front — see
    // LIFETIME above). (Phase 95 REVIEW W-3: removed the prior const_cast by
    // iterating with a non-const reference so the address is already
    // ThumbnailData*.)
    for (Slic3r::ThumbnailData &td : plateThumbs)
      out.params.thumbnail_data.push_back(&td);
    // G-04: same lifetime contract for the three variant families (the
    // noLight/top/pick payload members above outlive store_bbs_3mf).
    for (Slic3r::ThumbnailData &td : noLightThumbs)
      out.params.no_light_thumbnail_data.push_back(&td);
    for (Slic3r::ThumbnailData &td : topThumbs)
      out.params.top_thumbnail_data.push_back(&td);
    for (Slic3r::ThumbnailData &td : pickThumbs)
      out.params.pick_thumbnail_data.push_back(&td);
  }
  return true;
}

// U8: runs store_bbs_3mf against the payload with the G-11 bounded retry and
// the failure diagnostics. Pure writer material — touches only the payload
// and the target path, no live service state, so it runs identically inline
// (sync path) or on the save worker (async path).
static bool storeArchive(ProjectSavePayload &payload, QString &errText)
{
  // Decide whether a config is present only after the snapshot is complete.
  // A sliced archive may start with no preset overlay, then acquire all
  // required keys during prepareGcode3mfPayload (bbs_3mf.cpp:8882).
  payload.params.config = payload.overlayConfig.empty() ? nullptr : &payload.overlayConfig;
  // G-11: bounded retry with exponential backoff (50/200/800ms) -- the bbs
  // writer's ".tmp" rename can be blocked briefly by antivirus/indexer file
  // holds under full-suite churn. When all attempts fail, the qWarning
  // diagnostics below name the observable cause. (U8: the backoff sleeps now
  // happen wherever the runner executes — for the async path that is the
  // worker, not the GUI thread.)
  bool ok = false;
  try
  {
    const int backoffMs[] = {0, 200, 800};
    for (int attempt = 0; attempt < 3 && !ok; ++attempt)
    {
      if (attempt > 0)
        QThread::msleep(backoffMs[attempt]);
      ok = Slic3r::store_bbs_3mf(payload.params);
    }
  }
  catch (const std::exception &ex)
  {
    // Payload cleanup (Model copy / PlateData / presets) runs when the
    // payload dies — including on this throw path.
    errText = ProjectService::tr("3MF 保存异常: %1").arg(QString::fromStdString(ex.what()));
    return false;
  }

  if (!ok)
  {
    // G-11 diagnostics: store_bbs_3mf returns bool only; log the observable
    // state so in-suite failures name their cause.
    const QString filePath = QString::fromUtf8(payload.params.path);
    QFileInfo outInfo(filePath);
    qWarning("[Project] store_bbs_3mf failed path=%s dirExists=%d dirWritable=%d "
             "outExists=%d tmpExists=%d plates=%d objects=%d",
             filePath.toUtf8().constData(),
             int(outInfo.dir().exists()), int(outInfo.isWritable()),
             int(outInfo.exists()),
             int(QFileInfo(outInfo.dir(), outInfo.fileName() + QStringLiteral(".tmp")).exists()),
             int(payload.plateData.size()),
             payload.modelCopy ? int(payload.modelCopy->objects.size()) : -1);
    errText = ProjectService::tr("3MF 保存失败");
    return false;
  }
  return true;
}

bool runStoreBbs3mf(ProjectSavePayload &payload, QString &errText, const std::atomic_bool *cancel)
{
  const QString destination = QString::fromStdString(payload.params.path);
  const QFileInfo info(destination);
  QTemporaryDir staging(info.dir().absoluteFilePath(QStringLiteral(".owzx-XXXXXX")));
  if (!staging.isValid()) {
    errText = staging.errorString();
    return false;
  }
  const QString staged = staging.filePath(info.fileName());
  payload.params.path = staged.toStdString();
  if (!storeArchive(payload, errText))
    return false;
  if (payload.sidecarBytes.isEmpty() && payload.parametricCadBytes.isEmpty()) {
    // Sliced archives have no OWzx sidecar. Keep the engine's .tmp path
    // private and publish the finished ZIP on the same filesystem.
    if (cancel && cancel->load())
      return false;
    std::error_code ec;
    std::filesystem::rename(QFileInfo(staged).filesystemFilePath(), info.filesystemFilePath(), ec);
    if (ec)
      errText = QString::fromStdString(ec.message());
    return !ec;
  }
  if (!publishProjectArchive(staged, destination, payload.sidecarBytes, payload.parametricCadBytes, cancel)) {
    errText = ProjectService::tr("Unable to write EmberSlice plate state");
    return false;
  }
  return true;
}

} // namespace OWzx::ProjectInternal
