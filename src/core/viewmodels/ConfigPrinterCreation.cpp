#include "ConfigViewModel.h"

#include "core/services/PresetService.h"
#include "core/util/PrintableArea.h"

#include <QtMath>

namespace {
using Values = QHash<QString, QVariant>;

bool applyBed(const QVariantMap &form, Values &printer)
{
  bool ok = false;
  const double height = form.value("height").toDouble(&ok);
  if (!ok || !std::isfinite(height) || height <= 0)
    return false;

  QList<QPointF> points;
  const int shape = form.value("shape", 0).toInt(&ok);
  if (!ok)
    return false;
  if (shape == 2) {
    points = owzx::printableAreaPointsMm(form.value("outline"));
  } else {
    const double width = form.value("width").toDouble(&ok);
    if (!ok || !std::isfinite(width) || width <= 0)
      return false;
    if (shape == 1) {
      // BedShapePanel::update_shape and BuildVolume use 72 sides.
      const double radius = width / 2;
      for (int i = 1; i <= 72; ++i) {
        const double angle = qDegreesToRadians(5.0 * i);
        points.append({radius * std::cos(angle), radius * std::sin(angle)});
      }
    } else if (shape == 0) {
      const double depth = form.value("depth").toDouble(&ok);
      if (!ok || !std::isfinite(depth) || depth <= 0)
        return false;
      const double dx = form.value("originX", 0).toDouble(&ok);
      if (!ok || !std::isfinite(dx) || dx >= width)
        return false;
      const double dy = form.value("originY", 0).toDouble(&ok);
      if (!ok || !std::isfinite(dy) || dy >= depth)
        return false;
      // CreatePrinterPresetDialog::save_printable_area_config, millimeters.
      points = {{-dx, -dy}, {width - dx, -dy}, {width - dx, depth - dy}, {-dx, depth - dy}};
    } else {
      return false;
    }
  }
  if (!owzx::isValidPrintableArea(points))
    return false;

  QStringList polygon;
  for (const QPointF &p : points)
    polygon.append(QString::number(p.x(), 'g', QLocale::FloatingPointShortest)
                   + QLatin1Char('x') + QString::number(p.y(), 'g', QLocale::FloatingPointShortest));
  printer.remove("printable_origin");
  printer.remove("print_height");
  printer["printable_area"] = polygon;
  printer["printable_height"] = height;
  return true;
}
} // namespace

bool ConfigViewModel::wizardCreateCustomPrinterPreset(const QString &name, const QVariantMap &values,
                                                       const QVariantMap &bed)
{
  lastPresetError_.clear();
  Values printer(values.cbegin(), values.cend());
  if (!applyBed(bed, printer))
    lastPresetError_ = tr("请检查打印区域、原点和打印高度。");
  else if (!presetService_ || !presetService_->createCustomPreset(PresetService::PrinterCat, name, printer))
    lastPresetError_ = tr("Failed to create custom printer preset \"%1\".").arg(name);
  else {
    refreshPresetLists();
    return true;
  }
  emit stateChanged();
  return false;
}

bool ConfigViewModel::createPrinterWithTemplates(const QString &name, const QString &base,
                                                const QVariantMap &form, const QStringList &filaments,
                                                const QStringList &processes, bool overwrite)
{
  lastPresetError_.clear();
  const auto fail = [this](const QString &message) {
    lastPresetError_ = message;
    emit stateChanged();
    return false;
  };
  const QString target = name.trimmed();
  const auto error = tr("Failed to save preset '%1' to disk.").arg(target);
  if (!presetService_ || target.isEmpty() || filaments.isEmpty() || processes.isEmpty()
      || presetService_->presetCategory(base) != PresetService::PrinterCat)
    return fail(error);

  Values printer = presetService_->presetValues(base);
  const double nozzle = form.value("nozzle").toDouble();
  if (!std::isfinite(nozzle) || nozzle <= 0)
    return fail(error);
  printer["nozzle_diameter"] = QStringList{QString::number(nozzle)};
  if (!form.value("nozzleOnly").toBool()) {
    if (!applyBed(form, printer))
      return fail(tr("请检查打印区域、原点和打印高度。"));
    printer["printer_vendor"] = form.value("vendor");
    printer["printer_model"] = form.value("model");
    printer["bed_custom_model"] = form.value("bedModel").toString();
    printer["bed_custom_texture"] = form.value("bedTexture").toString();
  }

  // PresetCollection::clone_presets resolves the base before detaching it.
  // Publish the printer and all of its selections in a single transaction.
  QList<PresetService::PresetSaveRequest> batch{{PresetService::PrinterCat, target, printer, {}, overwrite, base}};
  const auto collect = [&](int category, const QStringList &templates) {
    for (const QString &source : templates) {
      if (!presetService_->hasPreset(source) || presetService_->presetCategory(source) != category)
        return false;
      QString prefix = source.section(QStringLiteral(" @"), 0, 0).trimmed();
      prefix.replace(QLatin1Char('/'), QLatin1Char('-'));
      const auto copy = prefix + QStringLiteral(" @") + target;
      const bool exists = presetService_->hasPreset(copy);
      if (exists && !overwrite)
        return false;
      Values values = presetService_->presetValues(source);
      values["compatible_printers"] = QStringList{target};
      batch.append({category, copy, values, {}, exists, source});
    }
    return true;
  };
  if (!collect(PresetService::FilamentCat, filaments) || !collect(PresetService::PrintCat, processes)
      || !presetService_->savePresetBatch(batch))
    return fail(error);

  setCurrentPresetTierValue(QStringLiteral("printer"), target);
  refreshPresetLists();
  emit sliceAffectingConfigChanged();
  return true;
}
