// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/Preset.hpp>
#include <libslic3r/PrintConfig.hpp>

#include "SliceConfigBuilder.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace OWzx
{

void SliceConfigBuilder::injectPresetConfig(Slic3r::DynamicPrintConfig &config,
                                            const QHash<QString, QVariant> &presetValues)
{
  for (auto it = presetValues.constBegin(); it != presetValues.constEnd(); ++it)
  {
    const std::string key = it.key().toStdString();
    Slic3r::ConfigOption *opt = config.option(key, false);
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
          floatOpt->value = value.toDouble();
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
      {
        const auto list = value.toList();
        if (list.isEmpty())
          break;
        if (key == "printable_area")
        {
          if (auto *pointsOpt = dynamic_cast<Slic3r::ConfigOptionPoints *>(opt))
          {
            Q_UNUSED(pointsOpt);
            Slic3r::ConfigOptionPoints parsed;
            bool ok = true;
            for (const auto &item : list)
            {
              const QString s = item.toString();
              const qsizetype xIdx = s.indexOf(QLatin1Char('x'));
              if (xIdx <= 0) { ok = false; break; }
              bool okX = false, okY = false;
              const double x = s.left(xIdx).toDouble(&okX);
              const double y = s.mid(xIdx + 1).toDouble(&okY);
              if (!okX || !okY) { ok = false; break; }
              parsed.values.emplace_back(x * 1000.0, y * 1000.0);
            }
            if (ok && parsed.values.size() >= 3)
            {
              config.set_key_value("printable_area",
                                   new Slic3r::ConfigOptionPoints(parsed.values));
              setOk = true;
              break;
            }
          }
        }
        if (auto *stringsOpt = dynamic_cast<Slic3r::ConfigOptionStrings *>(opt))
        {
          stringsOpt->values.clear();
          for (const auto &item : list)
            stringsOpt->values.push_back(item.toString().toStdString());
          setOk = true;
          break;
        }
        QStringList parts;
        for (const auto &item : list)
          parts << item.toString();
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
      const std::string strVal = value.toString().toStdString();
      if (!strVal.empty())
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
  if (plateCfg && !plateCfg->empty())
    config.apply(*plateCfg);
  restoreGenericEnumMaps(config);
  config.normalize_fdm();
  return config;
}

Slic3r::DynamicPrintConfig SliceConfigBuilder::buildSlicePrintConfig(
    const SliceConfigInputs &inputs)
{
  Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
  restoreGenericEnumMaps(config);

  if (!inputs.bedPoints.isEmpty())
  {
    auto *bedPts = new Slic3r::ConfigOptionPoints();
    for (const QPointF &p : inputs.bedPoints)
    {
      bedPts->values.emplace_back(
          static_cast<coord_t>(p.x() * 1000.0),
          static_cast<coord_t>(p.y() * 1000.0));
    }
    config.set_key_value("bed_shape", bedPts);
  }

  if (!inputs.mergedPresetConfig.isEmpty())
    injectPresetConfig(config, inputs.mergedPresetConfig);

  // Multi-filament composition aligned with upstream PresetBundle::full_fff_config.
  if (inputs.filamentSlotValues.size() > 1
      && inputs.filamentSlotValues.size() == inputs.filamentSlotNames.size())
  {
    const int slotCount = inputs.filamentSlotValues.size();
    std::vector<Slic3r::DynamicPrintConfig> slotConfigs(size_t(slotCount), config);
    for (int i = 0; i < slotCount; ++i)
      injectPresetConfig(slotConfigs[size_t(i)], inputs.filamentSlotValues.at(i));
    for (const std::string &key : Slic3r::Preset::filament_options())
    {
      if (key == "compatible_prints" || key == "compatible_printers"
          || key == "compatible_prints_condition" || key == "compatible_printers_condition"
          || key == "inherits")
        continue;
      auto *dst = dynamic_cast<Slic3r::ConfigOptionVectorBase *>(config.option(key, false));
      if (!dst)
        continue;
      std::vector<const Slic3r::ConfigOption *> perSlot(size_t(slotCount), nullptr);
      bool complete = true;
      for (int i = 0; i < slotCount; ++i)
      {
        perSlot[size_t(i)] = slotConfigs[size_t(i)].option(key, false);
        complete = complete && perSlot[size_t(i)] != nullptr;
      }
      if (complete)
        dst->set(perSlot);
    }
    std::vector<std::string> names;
    names.reserve(size_t(slotCount));
    for (const QString &name : inputs.filamentSlotNames)
      names.push_back(name.toStdString());
    config.set_key_value("filament_settings_id", new Slic3r::ConfigOptionStrings(names));
  }

  if (!inputs.filamentSlotColours.isEmpty())
  {
    std::vector<std::string> colours;
    colours.reserve(size_t(inputs.filamentSlotColours.size()));
    for (const QString &colour : inputs.filamentSlotColours)
      colours.push_back(colour.toStdString());
    config.set_key_value("filament_colour", new Slic3r::ConfigOptionStrings(colours));
  }

  // Merge full per-plate overrides on top of preset config.
  if (inputs.plateDynamicConfig && !inputs.plateDynamicConfig->empty())
    config.apply(*inputs.plateDynamicConfig);

  // Translate 3MF printable_area into engine bed_shape when present.
  if (const auto *printableArea =
          config.option<Slic3r::ConfigOptionPoints>("printable_area", false))
  {
    if (printableArea->size() >= 3)
      config.set_key_value("bed_shape", new Slic3r::ConfigOptionPoints(printableArea->values));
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

  // Clamp out-of-bed CP-dialect wipe-tower positions into the configured bed polygon.
  if (const auto *towerX = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_x", false);
      towerX && !towerX->values.empty())
  {
    if (const auto *towerY = config.option<Slic3r::ConfigOptionFloats>("wipe_tower_y", false);
        towerY && towerY->values.size() == towerX->values.size())
    {
      if (const auto *bedPts = config.option<Slic3r::ConfigOptionPoints>("bed_shape", false);
          bedPts && bedPts->values.size() >= 3)
      {
        double bedMinX = bedPts->values.front().x(), bedMaxX = bedMinX;
        double bedMinY = bedPts->values.front().y(), bedMaxY = bedMinY;
        for (const auto &p : bedPts->values)
        {
          bedMinX = std::min(bedMinX, p.x());
          bedMaxX = std::max(bedMaxX, p.x());
          bedMinY = std::min(bedMinY, p.y());
          bedMaxY = std::max(bedMaxY, p.y());
        }
        double towerW = 60.0, towerD = 60.0;
        if (const auto *ptw = config.option<Slic3r::ConfigOptionFloat>("prime_tower_width", false);
            ptw && ptw->value > 0.0)
        {
          towerW = ptw->value;
          towerD = ptw->value;
        }
        constexpr double kMargin = 2.0;
        const auto fitInto = [kMargin](double v, double bedMin, double bedMax, double size) {
          if (v >= bedMin && v + size <= bedMax)
            return v;
          const double lo = bedMin + kMargin;
          const double hi = std::max(lo, bedMax - size - kMargin);
          return std::clamp(v, lo, hi);
        };
        auto *mutX = const_cast<Slic3r::ConfigOptionFloats *>(towerX);
        auto *mutY = const_cast<Slic3r::ConfigOptionFloats *>(towerY);
        for (auto &v : mutX->values)
          v = fitInto(v, bedMinX, bedMaxX, towerW);
        for (auto &v : mutY->values)
          v = fitInto(v, bedMinY, bedMaxY, towerD);
      }
    }
  }

  restoreGenericEnumMaps(config);
  config.normalize_fdm();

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

  return config;
}

} // namespace OWzx
