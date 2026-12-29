// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/FilamentMixer.hpp>
#include <libslic3r/GCode/WipeTower.hpp>
#include <libslic3r/GCode/WipeTowerEstimate.hpp>
#include <libslic3r/Geometry/ConvexHull.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Preset.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>

#include "SliceConfigBuilder.h"
#include "FilamentFlushConfig.h"
#include "core/util/PrintableArea.h"
#include "core/util/ProjectConfigOverlay.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace OWzx
{

namespace
{
constexpr char kPrintableArea[] = "printable_area";
constexpr char kPrinterId[] = "printer_settings_id";
constexpr char kPrintId[] = "print_settings_id";
constexpr char kFilamentId[] = "filament_settings_id";

Slic3r::Polygon buildLocalWipeTowerFootprint(const Slic3r::Polygon &baseOutline,
                                             double widthMm, double depthMm,
                                             double rotationDeg, double brimWidthMm)
{
  Slic3r::Points pts = baseOutline.points;
  pts.emplace_back(Slic3r::scaled<coord_t>(0.0), Slic3r::scaled<coord_t>(0.0));
  pts.emplace_back(Slic3r::scaled<coord_t>(widthMm), Slic3r::scaled<coord_t>(0.0));
  pts.emplace_back(Slic3r::scaled<coord_t>(widthMm), Slic3r::scaled<coord_t>(depthMm));
  pts.emplace_back(Slic3r::scaled<coord_t>(0.0), Slic3r::scaled<coord_t>(depthMm));
  Slic3r::Polygon footprint = Slic3r::Geometry::convex_hull(std::move(pts));
  if (std::abs(rotationDeg) > 1e-6)
    footprint.rotate(Slic3r::Geometry::deg2rad(rotationDeg));
  if (brimWidthMm > 1e-6)
  {
    const Slic3r::Polygons inflated =
        Slic3r::offset(footprint, float(Slic3r::scaled<double>(brimWidthMm)));
    if (!inflated.empty())
      footprint = inflated.front();
  }
  return footprint;
}

bool clampWipeTowerFootprintIntoPolygons(double &x, double &y,
                                         const Slic3r::Polygon &localFootprint,
                                         const Slic3r::Polygons &printablePolys,
                                         const Slic3r::Polygons &excludePolys)
{
  if (printablePolys.empty() || localFootprint.size() < 3)
    return false;

  const auto isValidAt = [&](double candX, double candY) {
    Slic3r::Polygon placed = localFootprint;
    placed.translate(Slic3r::Point::new_scale(candX, candY));
    if (!Slic3r::diff(Slic3r::Polygons{placed}, printablePolys).empty())
      return false;
    if (!excludePolys.empty()
        && !Slic3r::intersection(excludePolys, Slic3r::Polygons{placed}).empty())
      return false;
    return true;
  };

  // Preserve valid user/project placements untouched.
  if (isValidAt(x, y))
    return false;

  Slic3r::Polygon placed = localFootprint;
  placed.translate(Slic3r::Point::new_scale(x, y));
  const Slic3r::BoundingBox placedBox = Slic3r::get_extents(placed);

  // First try sliding along violated axes (and inward on non-rectangular beds)
  // using upstream WipeTower::move_box_inside_polygon with descending margins
  // starting at upstream WIPE_TOWER_AUTO_MARGIN (15 mm) so pre-slice estimates
  // have headroom for actual rib/purge depth while tight plates still fit.
  for (const double marginMm : {WIPE_TOWER_AUTO_MARGIN, 8.0, 2.0, 0.5, 0.0})
  {
    const Slic3r::Vec2f shift = Slic3r::WipeTower::move_box_inside_polygon(
        placedBox, printablePolys, Slic3r::scaled<coord_t>(marginMm));
    const double candX = x + double(shift.x());
    const double candY = y + double(shift.y());
    if (isValidAt(candX, candY))
    {
      x = candX;
      y = candY;
      return true;
    }
  }

  // Fallback when an exclusion area (e.g. Bambu cutter corner) blocks the
  // box-clamped corner: search the nearest clear anchor inside the bed bounds.
  const Slic3r::BoundingBox bedBox = Slic3r::get_extents(printablePolys);
  const Slic3r::BoundingBox fpBox = Slic3r::get_extents(localFootprint);
  const Slic3r::Point target = Slic3r::Point::new_scale(x, y);
  for (const double marginMm : {WIPE_TOWER_AUTO_MARGIN, 8.0, 2.0, 0.5, 0.0})
  {
    const coord_t m = Slic3r::scaled<coord_t>(marginMm);
    const Slic3r::Point lo(bedBox.min.x() + m - fpBox.min.x(),
                           bedBox.min.y() + m - fpBox.min.y());
    const Slic3r::Point hi(bedBox.max.x() - m - fpBox.max.x(),
                           bedBox.max.y() - m - fpBox.max.y());
    if (lo.x() > hi.x() || lo.y() > hi.y())
      continue;
    if (const auto anchor = Slic3r::nearest_clear_wipe_tower_anchor(
            Slic3r::BoundingBox(lo, hi), localFootprint, excludePolys, target);
        anchor.has_value())
    {
      const double candX = Slic3r::unscaled<double>(anchor->x());
      const double candY = Slic3r::unscaled<double>(anchor->y());
      if (isValidAt(candX, candY))
      {
        x = candX;
        y = candY;
        return true;
      }
    }
  }
  return false;
}

void setPrintableArea(Slic3r::DynamicPrintConfig &config, const QList<QPointF> &pointsMm)
{
  auto *area = config.option<Slic3r::ConfigOptionPoints>(kPrintableArea, true);
  area->values.clear();
  area->values.reserve(size_t(pointsMm.size()));
  for (const QPointF &p : pointsMm)
    area->values.emplace_back(p.x(), p.y());
}

void applyPlateConfig(Slic3r::DynamicPrintConfig &config,
                      const Slic3r::DynamicPrintConfig *plateConfig)
{
  if (!plateConfig || plateConfig->empty())
    return;
  const auto *area = plateConfig->option<Slic3r::ConfigOptionPoints>(kPrintableArea);
  const bool invalidArea = plateConfig->has(kPrintableArea) && (!area || !owzx::isValidPrintableArea(area->values));
  // Plate overrides do not select a machine or process. Older project
  // snapshots may contain IDs from when the plate was first created.
  if (!invalidArea && !plateConfig->has(kPrinterId) && !plateConfig->has(kPrintId))
  {
    config.apply(*plateConfig);
    return;
  }

  auto keys = plateConfig->keys();
  keys.erase(std::remove_if(keys.begin(), keys.end(), [invalidArea](const auto &key) {
    return key == kPrinterId || key == kPrintId || (invalidArea && key == kPrintableArea);
  }), keys.end());
  config.apply_only(*plateConfig, keys);
}

// v2.5.3 B4 (混色): write one of the 7 mixed-filament keys as a typed engine
// vector sized to the slot count. Bool keys ("filament_is_mixed",
// "filament_mixed_gradient", "filament_mixed_gradient_per_part") accept
// QStringList "0"/"1" columns or bool lists; text keys are verbatim columns.
// Oversized columns shrink, undersized grow with the upstream defaults —
// matching resize_mixed_filament_metadata — so a stale snapshot can never
// crash Print::apply with a mis-sized array.
void writeMixedFilamentKeys(Slic3r::DynamicPrintConfig &config,
                            const QHash<QString, QVariant> &mixedConfig, int slotCount)
{
  if (mixedConfig.isEmpty())
    return;
  const auto column = [](const QVariant &raw, int size) {
    QStringList out;
    if (raw.typeId() == QMetaType::QStringList || raw.typeId() == QMetaType::QVariantList)
    {
      for (const QVariant &item : raw.toList())
        out.append(item.toString());
    }
    else if (!raw.toString().isEmpty())
      out = raw.toString().split(QLatin1Char(','));
    if (out.size() > size && size >= 0)
      out = out.mid(0, size);
    while (out.size() < size)
      out.append(QString());
    return out;
  };
  const auto writeStrings = [&](const char *key, const QVariant &raw) {
    const QStringList values = column(raw, slotCount);
    std::vector<std::string> vals;
    vals.reserve(size_t(values.size()));
    for (const QString &v : values)
      vals.push_back(v.toStdString());
    config.set_key_value(key, new Slic3r::ConfigOptionStrings(std::move(vals)));
  };
  const auto writeBools = [&](const char *key, const QVariant &raw) {
    const QStringList values = column(raw, slotCount);
    std::vector<unsigned char> vals;
    vals.reserve(size_t(values.size()));
    for (const QString &v : values)
      vals.push_back(v == QLatin1String("1") || v.compare(QLatin1String("true"),
                                                          Qt::CaseInsensitive) == 0
                         ? 1
                         : 0);
    config.set_key_value(key, new Slic3r::ConfigOptionBools(std::move(vals)));
  };
  writeBools("filament_is_mixed", mixedConfig.value(QStringLiteral("filament_is_mixed")));
  writeStrings("filament_mixed_components",
               mixedConfig.value(QStringLiteral("filament_mixed_components")));
  writeStrings("filament_mixed_sublayer_ratios",
               mixedConfig.value(QStringLiteral("filament_mixed_sublayer_ratios")));
  writeBools("filament_mixed_gradient",
             mixedConfig.value(QStringLiteral("filament_mixed_gradient")));
  writeStrings("filament_mixed_gradient_range",
               mixedConfig.value(QStringLiteral("filament_mixed_gradient_range")));
  writeStrings("filament_mixed_gradient_curve",
               mixedConfig.value(QStringLiteral("filament_mixed_gradient_curve")));
  writeBools("filament_mixed_gradient_per_part",
             mixedConfig.value(QStringLiteral("filament_mixed_gradient_per_part")));
}
} // namespace

std::unique_ptr<Slic3r::ConfigOption> SliceConfigBuilder::parseFilamentOverride(
    const Slic3r::ConfigOptionDef &def, const QVariant &value)
{
  QStringList tokens;
  if (!owzx::formatProjectConfigArray(value, tokens))
  {
    QString scalar;
    if (!owzx::formatProjectConfigScalar(value, scalar))
      return {};
    tokens = scalar.split(QLatin1Char(','));
  }
  if (tokens.isEmpty())
    return {};

  // The upstream vector readers can turn an invalid float into zero, or
  // partially clear a vector on failure. Check each element before decoding.
  for (QString &token : tokens)
  {
    token = token.trimmed();
    if (token == QLatin1String("nil"))
      continue;
    if (def.type == Slic3r::coBools)
    {
      token = owzx::projectBoolToken(token);
      if (token != QLatin1String("0") && token != QLatin1String("1"))
        return {};
    }
    else if (def.type == Slic3r::coEnums)
    {
      if (!def.enum_keys_map)
        return {};
      if (!def.enum_keys_map->count(token.toStdString()))
      {
        // Edited presets may carry the integer enum value.
        bool ok = false;
        const int index = token.toInt(&ok);
        const auto &names = *def.enum_keys_map;
        const auto it = std::find_if(names.begin(), names.end(),
                                     [index](const auto &entry) { return entry.second == index; });
        if (!ok || it == names.end())
          return {};
        token = QString::fromStdString(it->first);
      }
    }
    else
    {
      QString number = token;
      if (def.type == Slic3r::coPercents && number.endsWith(QLatin1Char('%')))
        number.chop(1);
      bool ok = false;
      const double n = number.toDouble(&ok);
      if (!ok || !std::isfinite(n) || !def.is_value_valid(n))
        return {};
    }
  }
  std::unique_ptr<Slic3r::ConfigOption> result(def.create_default_option());
  if (!result->deserialize(tokens.join(QLatin1Char(',')).toStdString()))
    return {};
  return result;
}

void SliceConfigBuilder::injectPresetConfig(Slic3r::DynamicPrintConfig &config,
                                            const QHash<QString, QVariant> &presetValues)
{
  // Orca stores printable_area in millimeters and scales it during Print::apply.
  // Parse it atomically: the engine's generic point deserializer accepts missing coordinates.
  const QList<QPointF> areaMm = owzx::printableAreaPointsMm(presetValues);
  if (!areaMm.isEmpty())
    setPrintableArea(config, areaMm);

  for (auto it = presetValues.constBegin(); it != presetValues.constEnd(); ++it)
  {
    const std::string key = it.key().toStdString();
    if (key == kPrintableArea || key == "bed_shape")
      continue;
    // These are already decoded names, not serialized config text.
    // deserialize_strict would interpret literal backslashes as escapes.
    if (key == kPrinterId || key == kPrintId)
    {
      config.option<Slic3r::ConfigOptionString>(key, true)->value = it.value().toString().toStdString();
      continue;
    }
    // PresetBundle::full_fff_config creates this metadata vector explicitly.
    // A headless job has no GUI slots to populate it later.
    Slic3r::ConfigOption *opt = config.option(key, key == kFilamentId);
    // FullPrintConfig lacks the dynamic vectors normally added by PresetBundle.
    if (key.rfind("filament_", 0) == 0 && Slic3r::is_filament_extruder_override_key(key))
    {
      const auto *def = Slic3r::print_config_def.get(key);
      if (def && def->nullable)
      {
        if (auto parsed = parseFilamentOverride(*def, it.value()))
          config.set_key_value(key, parsed.release());
        continue;
      }
    }
    if (!opt)
      continue;

    const QVariant &value = it.value();
    bool setOk = false;

    switch (static_cast<QMetaType::Type>(value.typeId()))
    {
      case QMetaType::Double:
      {
        if (auto *floatOpt = dynamic_cast<Slic3r::ConfigOptionFloat *>(opt))
        {
          // A numeric literal is absolute. In particular bridge_line_width
          // defaults to 100%, so changing only value would turn 0.4 into 0.4%.
          floatOpt->value = value.toDouble();
          if (auto *mixed = dynamic_cast<Slic3r::ConfigOptionFloatOrPercent *>(floatOpt))
            mixed->percent = false;
          setOk = true;
        }
        break;
      }
      case QMetaType::Int:
      {
        if (auto *intOpt = dynamic_cast<Slic3r::ConfigOptionInt *>(opt))
        {
          intOpt->value = value.toInt();
          setOk = true;
          break;
        }
        if (auto *boolOpt = dynamic_cast<Slic3r::ConfigOptionBool *>(opt))
        {
          boolOpt->value = value.toInt() ? 1 : 0;
          setOk = true;
        }
        break;
      }
      case QMetaType::Bool:
      {
        if (auto *boolOpt = dynamic_cast<Slic3r::ConfigOptionBool *>(opt))
        {
          boolOpt->value = value.toBool() ? 1 : 0;
          setOk = true;
        }
        break;
      }
      case QMetaType::QVariantList:
      case QMetaType::QStringList:
      {
        const auto list = value.toList();
        if (list.isEmpty())
          break;
        // Int vectors (including ConfigOptionEnumsGeneric, derived from
        // Ints): assign numeric elements directly. deserialize_strict
        // expects enum NAMES and clears the vector when fed numeric tokens,
        // which later crashes engine variant resolution (get_at on empty).
        if (auto *intsOpt = dynamic_cast<Slic3r::ConfigOptionInts *>(opt))
        {
          std::vector<int> parsed;
          parsed.reserve(list.size());
          bool allInt = true;
          for (const auto &item : list)
          {
            bool ok = false;
            const int v = item.toInt(&ok);
            if (!ok)
            {
              allInt = false;
              break;
            }
            parsed.push_back(v);
          }
          if (allInt)
          {
            intsOpt->values = parsed;
            setOk = true;
            break;
          }
        }
        QStringList parts;
        const bool formattedArray = owzx::formatProjectConfigArray(value, parts);
        if (!formattedArray)
        {
          parts.reserve(list.size());
          for (const auto &item : list)
            parts << item.toString();
        }
        if (auto *stringsOpt = dynamic_cast<Slic3r::ConfigOptionStrings *>(opt))
        {
          stringsOpt->values.clear();
          stringsOpt->values.reserve(size_t(parts.size()));
          for (const QString &item : parts)
            stringsOpt->values.push_back(item.toStdString());
          setOk = true;
          break;
        }
        if (opt->type() == Slic3r::coBools || opt->type() == Slic3r::coBool)
          for (QString &item : parts)
            item = owzx::projectBoolToken(item);
        try
        {
          config.set_deserialize_strict(key, parts.join(QLatin1Char(',')).toStdString(), false);
          setOk = true;
        }
        catch (...)
        {
        }
        break;
      }
      default:
        break;
    }

    if (!setOk)
    {
      QString scalar;
      if (!owzx::formatProjectConfigScalar(value, scalar))
        scalar = value.toString();
      if (opt->type() == Slic3r::coBools || opt->type() == Slic3r::coBool)
        scalar = owzx::projectBoolValues(scalar);
      const std::string strVal = scalar.toStdString();
      if (strVal.empty() && value.typeId() == QMetaType::QString && !value.isNull() &&
          opt->type() == Slic3r::coString && it.key().endsWith(QLatin1String("_gcode")))
        static_cast<Slic3r::ConfigOptionString *>(opt)->value.clear();
      else if (!strVal.empty())
      {
        try
        {
          config.set_deserialize_strict(key, strVal, false);
        }
        catch (...)
        {
        }
      }
    }
  }
}

void SliceConfigBuilder::restoreGenericEnumMaps(Slic3r::DynamicPrintConfig &config)
{
  for (const std::string &key : config.keys())
  {
    const Slic3r::ConfigOption *option = config.option(key);
    const auto *enumOption = dynamic_cast<const Slic3r::ConfigOptionEnumsGeneric *>(option);
    const auto *nullableEnumOption = dynamic_cast<const Slic3r::ConfigOptionEnumsGenericNullable *>(option);
    if ((!enumOption || enumOption->keys_map != nullptr)
        && (!nullableEnumOption || nullableEnumOption->keys_map != nullptr))
    {
      continue;
    }

    const Slic3r::ConfigOptionDef *definition = Slic3r::print_config_def.get(key);
    const auto *values = dynamic_cast<const Slic3r::ConfigOptionInts *>(option);
    if (!definition || !values)
      continue;

    std::unique_ptr<Slic3r::ConfigOption> restored(definition->create_default_option());
    if (auto *restoredEnum = dynamic_cast<Slic3r::ConfigOptionEnumsGeneric *>(restored.get()))
    {
      restoredEnum->values = values->values;
    }
    else if (auto *restoredNullableEnum =
                 dynamic_cast<Slic3r::ConfigOptionEnumsGenericNullable *>(restored.get()))
    {
      restoredNullableEnum->values = values->values;
    }
    else
    {
      continue;
    }

    config.set_key_value(key, restored.release());
  }
}

Slic3r::DynamicPrintConfig SliceConfigBuilder::makeResolvedPlateConfig(
    const QHash<QString, QVariant> &mergedPreset,
    const Slic3r::DynamicPrintConfig *plateCfg)
{
  Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
  restoreGenericEnumMaps(config);
  if (!mergedPreset.isEmpty())
    injectPresetConfig(config, mergedPreset);
  applyPlateConfig(config, plateCfg);
  restoreGenericEnumMaps(config);
  config.normalize_fdm();
  return config;
}

static Slic3r::DynamicPrintConfig buildFilamentBase(
    const SliceConfigInputs &inputs)
{
  Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
  SliceConfigBuilder::restoreGenericEnumMaps(config);

  if (owzx::isValidPrintableArea(inputs.bedPoints))
    setPrintableArea(config, inputs.bedPoints);

  if (!inputs.mergedPresetConfig.isEmpty())
    SliceConfigBuilder::injectPresetConfig(config, inputs.mergedPresetConfig);

  // Multi-filament composition mirrors upstream PresetBundle::full_fff_config
  // with apply_extruder=false (PresetBundle.cpp full_fff_config else-branch):
  // per-slot values are APPENDED (concatenated), so a filament preset that
  // carries per-variant vectors (filament_options_with_variant, e.g.
  // nozzle_temperature [Standard, HighFlow]) keeps every variant column.
  // Slic3r::Print::apply then resolves variants per filament
  // (update_values_to_printer_extruders_for_multiple_filaments, PrintApply.cpp)
  // using filament_map / filament_volume_map / filament_self_index composed
  // below. Runs for a single slot as well: its variant vectors must reach
  // Print::apply intact instead of collapsing to the merged scalar.
  if (!inputs.filamentSlotValues.isEmpty())
  {
    const int slotCount = inputs.filamentSlotValues.size();
    // Clone only filament options. The merged preset includes slot 0, so
    // slot-authored override columns must start at nil. Project-only vectors
    // are already in slot order and must not be concatenated once per slot.
    std::vector<Slic3r::DynamicPrintConfig> slotConfigs(static_cast<size_t>(slotCount));
    for (const auto &key : Slic3r::Preset::filament_options())
    {
      const auto *source = config.option(key, false);
      if (Slic3r::is_filament_extruder_override_key(key))
      {
        const auto *def = Slic3r::print_config_def.get(key);
        if (def && def->nullable)
        {
          const QString name = QString::fromStdString(key);
          if (std::none_of(inputs.filamentSlotValues.cbegin(), inputs.filamentSlotValues.cend(),
                           [&](const auto &values) { return values.contains(name); }))
            continue;
          auto empty = SliceConfigBuilder::parseFilamentOverride(*def, QStringLiteral("nil"));
          if (!empty)
            throw std::runtime_error("Cannot initialize filament override: " + key);
          config.set_key_value(key, empty.release());
          source = config.option(key, false);
        }
      }
      if (source)
        for (auto &slot : slotConfigs)
          slot.set_key_value(key, source->clone());
    }
    for (int i = 0; i < slotCount; ++i)
      SliceConfigBuilder::injectPresetConfig(slotConfigs[size_t(i)], inputs.filamentSlotValues.at(i));

    // Per-slot variant counts drive filament_self_index (upstream:
    // filament_variant_count from each preset's filament_extruder_variant).
    std::vector<int> variantCounts(size_t(slotCount), 1);
    for (int i = 0; i < slotCount; ++i)
    {
      if (const auto *variants =
              slotConfigs[size_t(i)].option<Slic3r::ConfigOptionStrings>(
                  "filament_extruder_variant", false))
        variantCounts[size_t(i)] = std::max(1, int(variants->size()));
    }

    for (const std::string &key : Slic3r::Preset::filament_options())
    {
      if (key == "compatible_prints" || key == "compatible_printers"
          || key == "compatible_prints_condition" || key == "compatible_printers_condition"
          || key == "inherits")
        continue;
      Slic3r::ConfigOption *rawDst = config.option(key, false);
      if (!rawDst)
        continue;
      if (rawDst->is_scalar())
      {
        if (const Slic3r::ConfigOption *src = slotConfigs.front().option(key, false))
          rawDst->set(src);
        continue;
      }
      auto *dst = dynamic_cast<Slic3r::ConfigOptionVectorBase *>(rawDst);
      if (!dst)
        continue;
      // Pre-check every slot source before clearing the destination so a
      // missing source leaves the merged value intact for this key.
      bool complete = true;
      for (int i = 0; i < slotCount; ++i)
        complete = complete && slotConfigs[size_t(i)].option(key, false) != nullptr;
      if (!complete)
        continue;
      dst->clear();
      for (int i = 0; i < slotCount; ++i)
      {
        auto *src = static_cast<Slic3r::ConfigOptionVectorBase *>(slotConfigs[size_t(i)].option(key, false));
        if (src->nullable() && src->size() == 1 && variantCounts[size_t(i)] > 1
            && Slic3r::filament_options_with_variant.count(key))
          src->resize(size_t(variantCounts[size_t(i)]));
        dst->append(src);
      }
    }

    // filament_self_index: one entry per composed variant column, holding the
    // 1-based slot that contributed it (upstream apply_extruder=false tail).
    std::vector<int> selfIndex;
    for (int i = 0; i < slotCount; ++i)
      for (int v = 0; v < variantCounts[size_t(i)]; ++v)
        selfIndex.push_back(i + 1);
    config.set_key_value("filament_self_index", new Slic3r::ConfigOptionInts(selfIndex));

    // filament_map: slot i prints through extruder min(i+1, extruder_count),
    // preserving a correctly-sized map already carried by the merged config
    // (upstream GUI maintains the map per slot assignment, Plater.cpp).
    int extruderCount = 1;
    if (const auto *nozzleDiameter =
            config.option<Slic3r::ConfigOptionFloats>("nozzle_diameter", false))
      extruderCount = std::max(1, int(nozzleDiameter->size()));
    std::vector<int> filamentMap;
    if (const auto *existing =
            config.option<Slic3r::ConfigOptionInts>("filament_map", false))
      filamentMap = existing->values;
    if (int(filamentMap.size()) != slotCount)
    {
      // No correctly-sized authored map: slot i prints through extruder
      // i+1 (the sidebar slot order), clamped to the printer's extruders.
      filamentMap.assign(size_t(slotCount), 1);
      for (int i = 0; i < slotCount; ++i)
        filamentMap[size_t(i)] = std::min(i + 1, extruderCount);
    }
    for (int &entry : filamentMap)
      entry = std::clamp(entry, 1, extruderCount);
    config.set_key_value("filament_map", new Slic3r::ConfigOptionInts(filamentMap));

    // filament_volume_map: honor an existing correctly-sized map, else the
    // upstream Standard default per slot.
    std::vector<int> volumeMap(size_t(slotCount), 0);
    if (const auto *existing =
            config.option<Slic3r::ConfigOptionInts>("filament_volume_map", false);
        existing && int(existing->values.size()) == slotCount)
      volumeMap = existing->values;
    config.set_key_value("filament_volume_map", new Slic3r::ConfigOptionInts(volumeMap));

    std::vector<std::string> names;
    names.reserve(size_t(slotCount));
    for (int i = 0; i < slotCount; ++i)
      names.push_back(i < inputs.filamentSlotNames.size()
                          ? inputs.filamentSlotNames.at(i).toStdString()
                          : std::string());
    config.set_key_value(kFilamentId, new Slic3r::ConfigOptionStrings(names));
  }

  if (!inputs.filamentSlotColours.isEmpty())
  {
    std::vector<std::string> colours;
    colours.reserve(size_t(inputs.filamentSlotColours.size()));
    for (const QString &colour : inputs.filamentSlotColours)
      colours.push_back(colour.toStdString());
    config.set_key_value("filament_colour", new Slic3r::ConfigOptionStrings(colours));
  }

  return config;
}

QHash<QString, QVariant> SliceConfigBuilder::projectFilamentValues(const SliceConfigInputs &inputs)
{
  // Use exactly the same per-variant layout for a portable project and a
  // live GUI slice. vserialize preserves nil columns and literal scripts.
  QHash<QString, QVariant> values;
  if (inputs.filamentSlotValues.isEmpty())
    return values;
  const auto config = buildFilamentBase(inputs);
  const auto capture = [&](const std::string &key) {
    const auto *option = dynamic_cast<const Slic3r::ConfigOptionVectorBase *>(config.option(key));
    if (!option || option->size() == 0)
      return;
    QStringList columns;
    for (const auto &text : option->vserialize())
      columns.append(QString::fromStdString(text));
    values.insert(QString::fromStdString(key), columns);
  };
  for (const auto &key : Slic3r::Preset::filament_options())
    if (key != "compatible_prints" && key != "compatible_printers")
      capture(key);
  for (const char *key : {"filament_self_index", "filament_map", "filament_volume_map", "filament_colour"})
    capture(key);
  return values;
}

Slic3r::DynamicPrintConfig SliceConfigBuilder::buildSlicePrintConfig(
    const SliceConfigInputs &inputs)
{
  auto config = buildFilamentBase(inputs);

  // Merge full per-plate overrides on top of preset config.
  applyPlateConfig(config, inputs.plateDynamicConfig ? &*inputs.plateDynamicConfig : nullptr);

  // v2.5.3 B4 (混色): the 7 project-level mixed-filament keys ride into the
  // engine config as typed per-slot vectors, sized to the slot count with
  // the upstream resize_mixed_filament_metadata defaults (PrintConfig.cpp
  // :11473: truncate to min(old, size), then grow). The engine validates the
  // shape in DynamicPrintConfig::validate (PrintConfig.cpp:12698-12714) and
  // resolves the virtual slots to physical extruders at slicing time
  // (PrintApply.cpp:1335 expand_mixed_filaments / ToolOrdering::resolve_mixed).
  // Recipes follow the project's slot order. A stale plate snapshot must
  // never replace them. The process switch and minimum remain plate-local.
  writeMixedFilamentKeys(config, inputs.mixedFilamentConfig,
                         inputs.filamentSlotValues.size());

  // Per-plate filament mapping (upstream Plater.cpp:11431-11440): concrete
  // per-plate filament_map_mode and authored filament_map override global
  // defaults while clamping each entry into [1, extruderCount].
  {
    int extruderCount = 1;
    if (const auto *nozzleDiameter =
            config.option<Slic3r::ConfigOptionFloats>("nozzle_diameter", false))
      extruderCount = std::max(1, int(nozzleDiameter->size()));

    if (inputs.plateFilamentMapMode >= int(Slic3r::fmmAutoForFlush)
        && inputs.plateFilamentMapMode < int(Slic3r::fmmDefault))
    {
      config.set_key_value(
          "filament_map_mode",
          new Slic3r::ConfigOptionEnum<Slic3r::FilamentMapMode>(
              static_cast<Slic3r::FilamentMapMode>(inputs.plateFilamentMapMode)));
    }
    if (!inputs.plateFilamentMaps.empty())
    {
      std::vector<int> plateMap = inputs.plateFilamentMaps;
      const int slotCount = !inputs.filamentSlotValues.isEmpty()
          ? int(inputs.filamentSlotValues.size())
          : int(plateMap.size());
      if (int(plateMap.size()) < slotCount)
      {
        const int prevSize = int(plateMap.size());
        plateMap.resize(size_t(slotCount), 1);
        for (int i = prevSize; i < slotCount; ++i)
          plateMap[size_t(i)] = std::min(i + 1, extruderCount);
      }
      else if (int(plateMap.size()) > slotCount && slotCount > 0)
      {
        plateMap.resize(size_t(slotCount));
      }
      for (int &entry : plateMap)
        entry = std::clamp(entry, 1, extruderCount);
      config.set_key_value("filament_map", new Slic3r::ConfigOptionInts(plateMap));
    }

    // Multi-nozzle batch A: propagate the plate's per-filament nozzle-group /
    // nozzle-volume maps into the upstream config keys, sized to the slot
    // count. Fill values mirror upstream PartPlate::set_filament_count
    // (PartPlate.cpp:5917-5931): nozzle map pads with 0 (nozzle group 0),
    // volume map pads with NozzleVolumeType::nvtStandard. Oversized maps
    // shrink (stale entries past the last slot must not index out of bounds
    // in the engine's per-filament slot resolution). Without this sizing the
    // engine IGNORES a mis-sized filament_volume_map entirely
    // (PrintConfig.cpp:12020-12021 trusts only an exact-size match), so a
    // plate-level volume override would silently fall back to the per-extruder
    // nozzle_volume_type defaults.
    if (!inputs.plateFilamentNozzleMap.empty())
    {
      std::vector<int> nozzleMap = inputs.plateFilamentNozzleMap;
      const int slotCount = !inputs.filamentSlotValues.isEmpty()
          ? int(inputs.filamentSlotValues.size())
          : int(nozzleMap.size());
      nozzleMap.resize(size_t(std::max(slotCount, 0)), 0);
      config.set_key_value("filament_nozzle_map",
                           new Slic3r::ConfigOptionInts(nozzleMap));
    }
    if (!inputs.plateFilamentVolumeMap.empty())
    {
      std::vector<int> volumeMap = inputs.plateFilamentVolumeMap;
      const int slotCount = !inputs.filamentSlotValues.isEmpty()
          ? int(inputs.filamentSlotValues.size())
          : int(volumeMap.size());
      volumeMap.resize(size_t(std::max(slotCount, 0)),
                       int(Slic3r::NozzleVolumeType::nvtStandard));
      config.set_key_value("filament_volume_map",
                           new Slic3r::ConfigOptionInts(volumeMap));
    }
  }

  // BT-DEFAULT-01: upstream PartPlate::set_bed_type(btDefault) ERASES the
  // plate key (PartPlate.cpp:314-317) and PartPlate::get_bed_type treats
  // btDefault as "unset" (falls back to the project/preset default btPC,
  // PartPlate.cpp:1941-1947 + PrintConfig.cpp curr_bed_type default). A
  // btDefault value must therefore never survive into the print config:
  // GCode::get_bed_temp_key has no btDefault arm and returns "" (PrintConfig
  // .hpp:733-757), which makes GCode::get_highest_bed_temperature dereference
  // a null option lookup (GCode.cpp:5589-5593) -- a hard SIGSEGV at export.
  if (const Slic3r::ConfigOption *bedTypeOpt = config.option("curr_bed_type", false))
  {
    if (bedTypeOpt->getInt() == int(Slic3r::BedType::btDefault))
      config.erase("curr_bed_type");
  }

  // nozzle_volume_type sync (upstream PresetBundle::update_nozzle_volume_type
  // / reset_default_nozzle_volume_type, PresetBundle.cpp): the project-level
  // per-extruder nozzle types start from the printer preset's
  // default_nozzle_volume_type. Presets rarely carry nozzle_volume_type
  // itself, so derive it here or Print::apply variant resolution would read
  // the single Standard default for every extruder.
  {
    int extruderCount = 1;
    if (const auto *nozzleDiameter =
            config.option<Slic3r::ConfigOptionFloats>("nozzle_diameter", false))
      extruderCount = std::max(1, int(nozzleDiameter->size()));
    auto *nozzleTypes =
        config.option<Slic3r::ConfigOptionEnumsGeneric>("nozzle_volume_type", false);
    if (nozzleTypes && int(nozzleTypes->values.size()) < extruderCount)
    {
      std::vector<int> synced;
      if (const auto *defaults = config.option<Slic3r::ConfigOptionEnumsGeneric>(
              "default_nozzle_volume_type", false))
        synced = defaults->values;
      const int standard = int(Slic3r::nvtStandard);
      synced.resize(size_t(extruderCount), standard);
      nozzleTypes->values = synced;
    }
  }

  // Clamp per-feature filament selectors to the authored slot range
  // (upstream full_fff_config tail): support/wipe selectors clamp into
  // [0, num_filaments], per-feature ids reset to 0 (Default) when out of it.
  if (!inputs.filamentSlotValues.isEmpty())
  {
    const int slotCount = inputs.filamentSlotValues.size();
    for (const char *key : {"support_filament", "support_interface_filament", "wipe_tower_filament"})
    {
      if (auto *opt = config.option<Slic3r::ConfigOptionInt>(key, false))
        opt->value = std::clamp(opt->value, 0, slotCount);
    }
    for (const char *key : {"outer_wall_filament_id", "inner_wall_filament_id",
                            "sparse_infill_filament_id", "internal_solid_filament_id",
                            "top_surface_filament_id", "bottom_surface_filament_id"})
    {
      if (auto *opt = config.option<Slic3r::ConfigOptionInt>(key, false))
      {
        if (opt->value < 0 || opt->value > slotCount)
          opt->value = 0;
      }
    }
  }

  // Derive multicolor_method when neither preset nor plate set it explicitly.
  {
    bool explicitValue = inputs.mergedPresetConfig.contains(QStringLiteral("multicolor_method"));
    if (!explicitValue && inputs.plateDynamicConfig)
      explicitValue = inputs.plateDynamicConfig->has("multicolor_method");
    if (!explicitValue)
    {
      const auto *filamentDiameters =
          config.option<Slic3r::ConfigOptionFloats>("filament_diameter", false);
      config.set_key_value(
          "multicolor_method",
          new Slic3r::ConfigOptionBool(filamentDiameters && filamentDiameters->size() > 1));
    }
  }

  restoreGenericEnumMaps(config);
  config.normalize_fdm();

  // Clamp out-of-bed wipe-tower positions into the configured printable area
  // (accounting for brim width, rotation, non-rectangular beds, and exclusion
  // areas). Model-dependent sizing (actual depth, auto brim, cone base) is
  // further refined in fitWipeTowerToPrintableArea() after Print::apply().
  if (auto *towerX = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_x", false);
      towerX && !towerX->values.empty())
  {
    if (auto *towerY = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_y", false);
        towerY && towerY->values.size() == towerX->values.size())
    {
      if (const auto *bedPts = config.option<Slic3r::ConfigOptionPoints>(kPrintableArea, false);
          bedPts && bedPts->values.size() >= 3)
      {
        Slic3r::Polygon bedPoly;
        bedPoly.points.reserve(bedPts->values.size());
        for (const auto &p : bedPts->values)
          bedPoly.points.emplace_back(Slic3r::scaled<coord_t>(p.x()), Slic3r::scaled<coord_t>(p.y()));
        bedPoly.make_counter_clockwise();

        double towerW = 60.0;
        if (const auto *ptw = config.option<Slic3r::ConfigOptionFloat>("prime_tower_width", false);
            ptw && ptw->value > 0.0)
          towerW = ptw->value;
        double brimW = 3.0;
        if (const auto *pbw = config.option<Slic3r::ConfigOptionFloat>("prime_tower_brim_width", false))
          brimW = pbw->value >= 0.0 ? pbw->value : 3.0;
        double rotDeg = 0.0;
        if (const auto *rot = config.option<Slic3r::ConfigOptionFloat>("wipe_tower_rotation_angle", false))
          rotDeg = rot->value;

        const Slic3r::Polygon localFootprint =
            buildLocalWipeTowerFootprint({}, towerW, towerW, rotDeg, brimW);
        Slic3r::Polygons excludePolys;
        if (const auto *excl = config.option<Slic3r::ConfigOptionPoints>("bed_exclude_area", false);
            excl && !excl->values.empty())
        {
          Slic3r::PrintConfig exclCfg;
          exclCfg.apply_only(config, {"bed_exclude_area"}, true);
          excludePolys = Slic3r::get_bed_excluded_area(exclCfg);
        }

        const Slic3r::Polygons printablePolys{std::move(bedPoly)};
        for (size_t i = 0; i < towerX->values.size(); ++i)
          clampWipeTowerFootprintIntoPolygons(
              towerX->values[i], towerY->values[i], localFootprint, printablePolys, excludePolys);
      }
    }
  }

  // For Marlin with relative E distances, layer_change_gcode must reset E.
  {
    auto *useRel = config.option<Slic3r::ConfigOptionBool>("use_relative_e_distances", false);
    auto *gcodeFlavor = config.option<Slic3r::ConfigOptionEnum<Slic3r::GCodeFlavor>>("gcode_flavor", false);
    auto *layerGcode = config.option<Slic3r::ConfigOptionString>("layer_change_gcode", false);
    if (useRel && useRel->value && gcodeFlavor
        && (gcodeFlavor->value == Slic3r::gcfMarlinLegacy || gcodeFlavor->value == Slic3r::gcfMarlinFirmware)
        && layerGcode && layerGcode->value.find("G92 E0") == std::string::npos)
    {
      layerGcode->value = "G92 E0\n" + layerGcode->value;
    }
  }

  if (const auto *colours = config.option<Slic3r::ConfigOptionStrings>("filament_colour");
      colours && colours->size() > 1)
  {
    // full_print_config includes a synthetic four-slot matrix. Only a
    // supplied matrix can take precedence over authored unloading/loading.
    const auto supplied = [&](const char *key) {
      return inputs.mergedPresetConfig.contains(QString::fromLatin1(key))
          || (inputs.plateDynamicConfig && inputs.plateDynamicConfig->has(key));
    };
    if (supplied("flush_volumes_vector") && !supplied("flush_volumes_matrix"))
      config.erase("flush_volumes_matrix");
    ensureFilamentFlushConfig(config, int(colours->size()));
  }
  return config;
}

// Conservative union, before Print::apply creates the effective regions.
// Include inherited selectors, modifiers and paint without expanding meshes.
static std::set<unsigned> plateFilamentReferences(const Slic3r::DynamicPrintConfig &config,
                                                  const Slic3r::Model &model)
{
  std::set<unsigned> used;
  const auto add = [&](int id) {
    if (id > 0)
      used.insert(unsigned(id - 1));
  };
  const auto roles = [&](const Slic3r::DynamicPrintConfig &source) {
    for (const char *key : {"extruder", "outer_wall_filament_id", "inner_wall_filament_id",
                            "sparse_infill_filament_id", "internal_solid_filament_id",
                            "top_surface_filament_id", "bottom_surface_filament_id"})
      if (const auto *option = source.option(key))
        add(option->getInt());
  };
  roles(config);
  if (config.opt_bool("enable_prime_tower"))
    add(config.opt_int("wipe_tower_filament"));
  for (const auto *object : model.objects)
  {
    if (!object || std::none_of(object->instances.begin(), object->instances.end(),
                                [](const auto *inst) { return inst && inst->is_printable(); }))
      continue;
    roles(object->config.get());
    const auto effective = [&](const char *key) {
      const auto *local = object->config.option(key);
      return local ? local : config.option(key);
    };
    if (effective("enable_support")->getBool() || effective("enforce_support_layers")->getInt() > 0
        || effective("raft_layers")->getInt() > 0)
    {
      add(effective("support_filament")->getInt());
      add(effective("support_interface_filament")->getInt());
    }
    for (const auto &range : object->layer_config_ranges)
      roles(range.second.get());
    for (const auto *volume : object->volumes)
    {
      if (!volume || (!volume->is_model_part() && !volume->is_modifier()))
        continue;
      roles(volume->config.get());
      add(volume->extruder_id());
      if (!volume->material_id().empty() && volume->material())
        roles(volume->material()->config.get());
      for (size_t id : volume->get_extruders_from_multi_material_painting())
        used.insert(unsigned(id));
    }
  }
  if (auto it = model.plates_custom_gcodes.find(model.curr_plate_index); it != model.plates_custom_gcodes.end())
    for (const auto &item : it->second.gcodes)
      if (item.type == Slic3r::CustomGCode::Type::ToolChange)
        add(item.extruder);
  return used;
}

void SliceConfigBuilder::preparePlateMixes(Slic3r::DynamicPrintConfig &config,
                                           const SliceConfigInputs &inputs, const Slic3r::Model &model)
{
  auto *flags = config.option<Slic3r::ConfigOptionBools>("filament_is_mixed");
  if (!flags || !Slic3r::has_any_mixed_filament(flags->values))
    return;
  const auto &mixed = flags->values;
  const auto &components = config.option<Slic3r::ConfigOptionStrings>("filament_mixed_components")->values;
  const auto used = plateFilamentReferences(config, model);
  const size_t physical = size_t(std::count(mixed.begin(), mixed.end(), 0));
  const auto invalid = Slic3r::check_mixed_filament_integrity(mixed, components, physical);
  for (size_t index : invalid)
    if (used.count(unsigned(index)))
      throw std::runtime_error("filament_mixed_components: " + QCoreApplication::translate(
          "SlicerEngine", "Mixed filament %1 has a missing component. Reselect its physical filaments.")
          .arg(index + 1).toStdString());

  // A deleted component is retained as ID 0 in the project. Exclude only
  // dormant broken rows in this job. Never renumber slots, change a reference
  // to another virtual filament into a physical one, or skip config.validate().
  if (!invalid.empty())
  {
    std::set<unsigned> referenced;
    for (size_t i = 0; i < mixed.size() && i < components.size(); ++i)
      if (mixed[i])
        for (unsigned id : Slic3r::parse_mixed_components(components[i]))
          if (id > 0)
            referenced.insert(id - 1);
    for (size_t index : invalid)
    {
      // Only a missing reference is local to this plate. Preserve malformed
      // lists for the engine's strict validation, even when the slot is idle.
      if (referenced.count(unsigned(index)) || index >= components.size())
        continue;
      const auto ids = Slic3r::parse_mixed_components(components[index]);
      if (std::none_of(ids.begin(), ids.end(), [physical](unsigned id) { return id == 0 || id > physical; }))
        continue;
      for (const char *key : {"filament_is_mixed", "filament_mixed_gradient", "filament_mixed_gradient_per_part"})
        if (auto *column = config.option<Slic3r::ConfigOptionBools>(key); column && index < column->size())
          column->values[index] = 0;
      for (const char *key : {"filament_mixed_components", "filament_mixed_sublayer_ratios",
                              "filament_mixed_gradient_range", "filament_mixed_gradient_curve"})
        if (auto *column = config.option<Slic3r::ConfigOptionStrings>(key); column && index < column->size())
          column->values[index].clear();
    }
  }
  if (std::none_of(used.begin(), used.end(), [&](unsigned id) { return id < mixed.size() && mixed[id]; }))
    return;

  const auto &nozzles = config.option<Slic3r::ConfigOptionFloats>("nozzle_diameter")->values;
  const auto supplied = [&](const char *key) {
    return inputs.mergedPresetConfig.contains(QString::fromLatin1(key))
        || (inputs.plateDynamicConfig && inputs.plateDynamicConfig->has(key));
  };
  // The upstream SEMM option defaults to true, and multicolor_method may
  // have been synthesized for a G-code template. Neither proves hardware.
  const bool canChange = inputs.isBblPrinter || config.opt_bool("manual_filament_change")
      || (supplied("single_extruder_multi_material") && config.opt_bool("single_extruder_multi_material"))
      || (supplied("multicolor_method") && config.opt_bool("multicolor_method"));
  const auto tools = Slic3r::expand_mixed_filaments({used.begin(), used.end()}, mixed, components);
  // Defer raw slot-index bounds when an explicit filament_map or auto mode
  // can map distinct used physical filaments onto available nozzles.
  const bool autoMap = Slic3r::is_auto_filament_map_mode(config.opt_enum<Slic3r::FilamentMapMode>("filament_map_mode"));
  if (nozzles.empty() || (!canChange && tools.size() > nozzles.size()))
    throw std::runtime_error("filament_map: " + QCoreApplication::translate(
        "SlicerEngine", "Select a multi-material printer or configure manual filament changes.").toStdString());

  // The normal builder pads and clamps maps for older projects. A manual
  // assignment to a missing nozzle must not silently reroute a mixed print.
  if (autoMap)
    return;
  const std::vector<int> *authored = &inputs.plateFilamentMaps;
  Slic3r::DynamicPrintConfig preset;
  if (authored->empty())
  {
    const auto *plateMap = inputs.plateDynamicConfig
        ? inputs.plateDynamicConfig->option<Slic3r::ConfigOptionInts>("filament_map") : nullptr;
    if (plateMap)
      authored = &plateMap->values;
    else if (const auto it = inputs.mergedPresetConfig.constFind(QStringLiteral("filament_map"));
             it != inputs.mergedPresetConfig.cend())
    {
      preset.option("filament_map", true);
      injectPresetConfig(preset, {{it.key(), it.value()}});
      authored = &preset.option<Slic3r::ConfigOptionInts>("filament_map")->values;
    }
  }
  if (!authored->empty())
  {
    std::set<int> assigned;
    for (unsigned id : tools)
    {
      if (id >= authored->size() && nozzles.size() == 1 && canChange)
        continue;
      if (id >= authored->size() || authored->at(id) < 1 || size_t(authored->at(id)) > nozzles.size()
          || (!canChange && !assigned.insert(authored->at(id)).second))
        throw std::runtime_error("filament_map: " + QCoreApplication::translate(
            "SlicerEngine", "Assign an available nozzle to filament %1.").arg(id + 1).toStdString());
    }
  }
}

bool SliceConfigBuilder::fitWipeTowerToPrintableArea(Slic3r::DynamicPrintConfig &config,
                                                     const Slic3r::Print &print)
{
  if (!print.has_wipe_tower())
    return false;

  const Slic3r::Polygons printablePolys = print.get_extruder_shared_printable_polygon();
  if (printablePolys.empty())
    return false;

  const size_t filamentsCount = print.extruders(true).size();
  const Slic3r::WipeTowerData &wt = print.wipe_tower_data(filamentsCount);
  if (wt.width <= 0.0f || wt.depth <= 0.0f)
    return false;

  double maxHeight = 0.0;
  for (const Slic3r::PrintObject *object : print.objects())
    if (object)
      maxHeight = std::max(maxHeight, Slic3r::unscaled<double>(double(object->size().z())));

  const Slic3r::PrintConfig &printCfg = print.config();
  const Slic3r::Polygon baseOutline = Slic3r::estimate_wipe_tower_first_layer_outline(
      printCfg, print.wipe_tower_type(), wt.width, wt.depth, maxHeight);
  const Slic3r::Polygon localFootprint = buildLocalWipeTowerFootprint(
      baseOutline, wt.width, wt.depth, printCfg.wipe_tower_rotation_angle.value, wt.brim_width);
  const Slic3r::Polygons excludePolys = Slic3r::get_bed_excluded_area(printCfg);

  const int plateIndex = std::max(0, print.get_plate_index());
  double x = printCfg.wipe_tower_x.get_at(size_t(plateIndex));
  double y = printCfg.wipe_tower_y.get_at(size_t(plateIndex));
  if (!clampWipeTowerFootprintIntoPolygons(x, y, localFootprint, printablePolys, excludePolys))
    return false;

  auto *towerX = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_x", true);
  auto *towerY = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_y", true);
  if (towerX->values.empty())
    towerX->values.push_back(printCfg.wipe_tower_x.get_at(0));
  if (towerY->values.empty())
    towerY->values.push_back(printCfg.wipe_tower_y.get_at(0));
  if (size_t(plateIndex) >= towerX->values.size())
    towerX->values.resize(size_t(plateIndex) + 1, towerX->values.front());
  if (size_t(plateIndex) >= towerY->values.size())
    towerY->values.resize(size_t(plateIndex) + 1, towerY->values.front());
  towerX->values[size_t(plateIndex)] = x;
  towerY->values[size_t(plateIndex)] = y;
  return true;
}

} // namespace OWzx
