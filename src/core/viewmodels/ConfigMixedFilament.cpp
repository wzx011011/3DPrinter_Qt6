// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/FilamentMixer.hpp>
#include <libslic3r/PrintConfig.hpp>

#include "core/viewmodels/ConfigViewModel.h"

#include "core/services/MixedFilamentService.h"
#include "core/services/PresetService.h"

#include <QColor>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

// ConfigViewModel mixed-filament (v2.5.3 B4, 混色) implementation slice.
// State lives on ConfigViewModel (the FilamentSlots snapshot carries it);
// this TU holds the upstream Sidebar mixed-filament workflow
// (Plater.cpp:4335-5400 + 5897-5930) adapted to the Qt slot vectors. All
// component/ratio parsing, colour math, gradient sampling and validation
// delegate to MixedFilamentService -> Slic3r::FilamentMixer; nothing here
// re-implements engine math.

namespace
{

constexpr int kFilamentSlotLimit = 64; // MAXIMUM_EXTRUDER_NUMBER (libslic3r.h)

QString flagText(bool v)
{
  return v ? QStringLiteral("1") : QStringLiteral("0");
}

bool flagTextTrue(const QString &text)
{
  return text == QLatin1String("1");
}

// Draft -> (components, percent ratios, gradient, direction, perPart, curve).
struct MixedDraft
{
  QList<int> components;
  QList<int> ratiosPercent;
  bool gradient = false;
  int gradientDirection = 0;
  bool perPart = false;
  QVariantList curveAnchors;
  bool valid = false;

  explicit MixedDraft(const QVariantMap &draft)
  {
    const QVariantList compList = draft.value(QStringLiteral("components")).toList();
    for (const QVariant &v : compList)
      components.append(v.toInt());
    const QVariantList ratioList = draft.value(QStringLiteral("ratiosPercent")).toList();
    for (const QVariant &v : ratioList)
      ratiosPercent.append(v.toInt());
    if (ratiosPercent.isEmpty())
    {
      // Upstream dialog default: even distribution across the components.
      const int n = components.size();
      if (n > 0)
      {
        ratiosPercent.assign(n, 100 / n);
        ratiosPercent[0] += 100 - (100 / n) * n;
      }
    }
    gradient = draft.value(QStringLiteral("gradient")).toBool();
    gradientDirection = draft.value(QStringLiteral("gradientDirection")).toInt();
    perPart = draft.value(QStringLiteral("perPart")).toBool();
    curveAnchors = draft.value(QStringLiteral("curveAnchors")).toList();
    valid = components.size() >= 2 && ratiosPercent.size() == components.size();
  }

  QString componentsText() const
  {
    return OWzx::MixedFilamentService::formatComponents(components);
  }

  QString ratiosText() const
  {
    return OWzx::MixedFilamentService::formatRatios(ratiosPercent);
  }

  QString rangeText() const
  {
    if (!gradient || components.size() != 2)
      return QString();
    // Upstream edit write (Plater.cpp:5293-5301): direction 0 = "0.9000,0.1000"
    // (A->B), direction 1 = "0.1000,0.9000" (B->A).
    return gradientDirection == 0 ? QStringLiteral("0.9000,0.1000")
                                  : QStringLiteral("0.1000,0.9000");
  }

  QString curveText() const
  {
    if (!gradient || components.size() != 2)
      return QString();
    return OWzx::MixedFilamentService::serializeCurveIfCustom(
        gradientDirection, components.size(), curveAnchors);
  }
};

} // namespace

QBitArray ConfigViewModel::mixedSlotsBitArray() const
{
  const int count = filamentSlotCount();
  QBitArray mixed(std::max(count, 0), false);
  for (int i = 0; i < count && i < filamentMixedFlags_.size(); ++i)
    mixed.setBit(i, flagTextTrue(filamentMixedFlags_.at(i)));
  return mixed;
}

int ConfigViewModel::mixedMetadataSize() const
{
  int size = std::max(int(filamentMixedFlags_.size()), int(filamentMixedComponents_.size()));
  size = std::max(size, int(filamentMixedSublayerRatios_.size()));
  size = std::max(size, int(filamentMixedGradientFlags_.size()));
  size = std::max(size, int(filamentMixedGradientRange_.size()));
  size = std::max(size, int(filamentMixedGradientCurve_.size()));
  size = std::max(size, int(filamentMixedGradientPerPart_.size()));
  return size;
}

void ConfigViewModel::resizeMixedMetadata(int newCount)
{
  const int oldCount = std::max(mixedMetadataSize(), filamentSlotCount());
  const auto resize = [oldCount, newCount](QStringList &values) {
    // Upstream resize_mixed_filament_metadata lambda (PrintConfig.cpp:11473):
    // truncate to min(old_count, size), then grow; fresh columns default.
    values = values.mid(0, std::min(oldCount, int(values.size())));
    while (values.size() < newCount)
      values.append(QString());
  };
  resize(filamentMixedFlags_);
  resize(filamentMixedComponents_);
  resize(filamentMixedSublayerRatios_);
  resize(filamentMixedGradientFlags_);
  resize(filamentMixedGradientRange_);
  resize(filamentMixedGradientCurve_);
  resize(filamentMixedGradientPerPart_);
}

void ConfigViewModel::appendMixedSlotMetadata()
{
  resizeMixedMetadata(filamentSlotCount());
}

void ConfigViewModel::eraseMixedSlot(int slot)
{
  // Upstream PresetBundle::update_num_filaments tail (PresetBundle.cpp
  // :4407-4432): a deleted PHYSICAL filament is remapped out of every mix
  // (component == del -> 0 sentinel, > del -> -1) before the column erase;
  // deleting a mixed slot needs no remap (nothing references a mixed slot
  // as a component).
  const int total = filamentSlotCount();
  if (slot < 0 || slot >= total)
    return;
  if (!isMixedFilamentSlot(slot))
  {
    const int del1based = slot + 1;
    for (int i = 0; i < filamentMixedComponents_.size(); ++i)
    {
      if (!flagTextTrue(filamentMixedFlags_.value(i)) || filamentMixedComponents_.at(i).isEmpty())
        continue;
      // Slic3r::remap_mixed_components_on_delete over the stored text.
      const QList<int> comps =
          OWzx::MixedFilamentService::parseComponents(filamentMixedComponents_.at(i));
      QList<int> remapped;
      remapped.reserve(comps.size());
      for (int c : comps)
        remapped.append(c == del1based ? 0 : (c > del1based ? c - 1 : c));
      filamentMixedComponents_[i] = OWzx::MixedFilamentService::formatComponents(remapped);
    }
  }
  for (QStringList *list : {&filamentMixedFlags_, &filamentMixedComponents_,
                            &filamentMixedSublayerRatios_, &filamentMixedGradientFlags_,
                            &filamentMixedGradientRange_, &filamentMixedGradientCurve_,
                            &filamentMixedGradientPerPart_})
  {
    if (slot < list->size())
      list->removeAt(slot);
  }
  resizeMixedMetadata(total - 1);
}

int ConfigViewModel::physicalFilamentSlotCount() const
{
  const int count = filamentSlotCount();
  int physical = 0;
  for (int i = 0; i < count; ++i)
  {
    if (!isMixedFilamentSlot(i))
      ++physical;
  }
  return physical;
}

QList<int> ConfigViewModel::mixedFilamentSlotIndices() const
{
  QList<int> out;
  const int count = filamentSlotCount();
  for (int i = 0; i < count; ++i)
    if (isMixedFilamentSlot(i))
      out.append(i);
  return out;
}

bool ConfigViewModel::isMixedFilamentSlot(int slot) const
{
  return slot >= 0 && slot < filamentMixedFlags_.size()
      && flagTextTrue(filamentMixedFlags_.at(slot));
}

QStringList ConfigViewModel::physicalSlotColours() const
{
  QStringList out;
  const int count = filamentSlotCount();
  for (int i = 0; i < count; ++i)
  {
    if (isMixedFilamentSlot(i))
      continue;
    out.append(filamentColourForSlot(i));
  }
  return out;
}

QStringList ConfigViewModel::physicalSlotTypes() const
{
  // Upstream Sidebar::update_mixed_filament_list type pass
  // (Plater.cpp:4384-4402): per-slot preset display types via the engine,
  // "PLA" fallback for an unresolvable preset.
  QStringList out;
  const int count = filamentSlotCount();
  for (int i = 0; i < count; ++i)
  {
    if (isMixedFilamentSlot(i))
      continue;
    QString type = filamentTypeForPreset(filamentPresetForSlot(i));
    if (type.isEmpty())
      type = QStringLiteral("PLA");
    out.append(type);
  }
  return out;
}

bool ConfigViewModel::mixedFilamentSlotBroken(int slot) const
{
  // Slic3r::check_mixed_filament_integrity for one slot: a mixed slot must
  // parse to >= 2 components, every component in [1, num_physical]; plus the
  // type-consistency check (check_mixed_filament_type_consistency) over the
  // physical preset types.
  if (!isMixedFilamentSlot(slot))
    return false;
  const int physical = physicalFilamentSlotCount();
  const int count = filamentSlotCount();
  const QString compText = slot < filamentMixedComponents_.size()
                               ? filamentMixedComponents_.at(slot)
                               : QString();
  const QList<int> comps = OWzx::MixedFilamentService::parseComponents(compText);
  if (comps.size() < 2)
    return true;
  for (int c : comps)
  {
    if (c < 1 || c > physical)
      return true;
    const int idx = c - 1;
    if (idx >= 0 && idx < count && idx != slot && isMixedFilamentSlot(idx))
      return true; // validation rule: component references a mixed slot
  }
  // Type consistency (check_mixed_filament_type_consistency): every
  // non-sentinel component must share the first component's type.
  const QStringList types = physicalSlotTypes();
  QString refType;
  for (int c : comps)
  {
    if (c == 0)
      continue; // deleted-component sentinel
    const int idx = c - 1;
    if (idx < 0 || idx >= types.size())
      continue;
    if (refType.isEmpty())
      refType = types.at(idx);
    else if (types.at(idx) != refType)
      return true;
  }
  return false;
}

QString ConfigViewModel::mixedFilamentComputedColour(int slot) const
{
  // Fixed slots: the engine blend over the current physical colours;
  // gradient slots: the ramp midpoint (upstream sidebar swatch takes
  // gradient_ramp[size/2] behaviour for gradient rows). Non-mixed slots
  // return the stored colour ("" when unset).
  if (!isMixedFilamentSlot(slot))
    return filamentColourForSlot(slot);
  const int physical = physicalFilamentSlotCount();
  const QString compText = slot < filamentMixedComponents_.size()
                               ? filamentMixedComponents_.at(slot)
                               : QString();
  const QList<int> comps = OWzx::MixedFilamentService::parseComponents(compText);
  if (comps.size() < 2 || physical < 2)
    return {};
  const QStringList colours = physicalSlotColours();
  const auto colourAt = [&](int oneBased) -> QString {
    const int idx = oneBased - 1;
    return idx >= 0 && idx < colours.size() ? colours.at(idx) : QString();
  };
  QStringList hexColors;
  QList<int> percent;
  const QList<double> ratios = OWzx::MixedFilamentService::parseRatios(
      slot < filamentMixedSublayerRatios_.size() ? filamentMixedSublayerRatios_.at(slot)
                                                 : QString(),
      comps.size());
  for (int i = 0; i < comps.size(); ++i)
  {
    const QString c = colourAt(comps.at(i));
    if (c.isEmpty())
      return {};
    hexColors.append(c);
    percent.append(i < ratios.size() ? int(std::lround(ratios.at(i) * 100.0)) : 0);
  }
  const bool gradient = slot < filamentMixedGradientFlags_.size()
      && flagTextTrue(filamentMixedGradientFlags_.at(slot));
  if (gradient && comps.size() == 2)
  {
    const QString range = slot < filamentMixedGradientRange_.size()
                              ? filamentMixedGradientRange_.at(slot)
                              : QString();
    const QString curve = slot < filamentMixedGradientCurve_.size()
                              ? filamentMixedGradientCurve_.at(slot)
                              : QString();
    const QVariantList ramp = OWzx::MixedFilamentService::gradientRampColors(
        hexColors.at(0), hexColors.at(1), curve, range, 8);
    if (!ramp.isEmpty())
      return ramp.at(ramp.size() / 2).toString();
  }
  return OWzx::MixedFilamentService::blendMulti(hexColors, percent);
}

void ConfigViewModel::refreshMixedSlotColour(int slot)
{
  if (!isMixedFilamentSlot(slot) || slot >= filamentSlotColours_.size())
    return;
  // Broken slots keep their last colour visible (upstream sidebar skips the
  // recalculation for broken rows and shows the warning badge instead).
  if (mixedFilamentSlotBroken(slot))
    return;
  const QString blended = mixedFilamentComputedColour(slot);
  if (!blended.isEmpty())
    filamentSlotColours_[slot] = blended.toUpper();
}

QVariantList ConfigViewModel::mixedFilamentSlots() const
{
  QVariantList out;
  const int count = filamentSlotCount();
  for (int slot = 0; slot < count; ++slot)
  {
    if (!isMixedFilamentSlot(slot))
      continue;
    QVariantMap entry;
    entry.insert(QStringLiteral("slot"), slot);
    entry.insert(QStringLiteral("number"), slot + 1);
    const QString compText = slot < filamentMixedComponents_.size()
                                 ? filamentMixedComponents_.at(slot)
                                 : QString();
    const QList<int> comps = OWzx::MixedFilamentService::parseComponents(compText);
    QVariantList compsList;
    for (int c : comps)
      compsList.append(c);
    entry.insert(QStringLiteral("components"), compsList);
    QVariantList componentColors;
    for (int c : comps)
    {
      const int idx = c - 1;
      componentColors.append(idx >= 0 && idx < count ? filamentColourForSlot(idx) : QString());
    }
    entry.insert(QStringLiteral("componentColors"), componentColors);

    const QString ratioText = slot < filamentMixedSublayerRatios_.size()
                                  ? filamentMixedSublayerRatios_.at(slot)
                                  : QString();
    QList<int> percents = OWzx::MixedFilamentService::ratiosPercentFromText(ratioText);
    if (percents.size() != comps.size())
    {
      // Upstream parse fallback (Plater.cpp:4406-4416 / 5207-5218): even
      // distribution when the ratio count disagrees with the components.
      const int n = int(comps.size());
      percents.assign(size_t(std::max(n, 0)), n > 0 ? 100 / n : 0);
      if (n > 0)
        percents[0] += 100 - (100 / n) * n;
    }
    QVariantList ratioList;
    for (int p : percents)
      ratioList.append(p);
    entry.insert(QStringLiteral("ratiosPercent"), ratioList);

    const bool gradient = slot < filamentMixedGradientFlags_.size()
        && flagTextTrue(filamentMixedGradientFlags_.at(slot));
    entry.insert(QStringLiteral("gradient"), gradient);
    const QString range = slot < filamentMixedGradientRange_.size()
                              ? filamentMixedGradientRange_.at(slot)
                              : QString();
    // Direction derived from the stored range (upstream Plater.cpp:5255-5260):
    // "0.9,0.1" = A->B (0), "0.1,0.9" = B->A (1).
    int direction = 0;
    if (gradient && !range.isEmpty())
    {
      float v0 = 0.f, v1 = 0.f;
      if (std::sscanf(range.toStdString().c_str(), "%f,%f", &v0, &v1) == 2)
        direction = (v0 > v1) ? 0 : 1;
    }
    entry.insert(QStringLiteral("gradientDirection"), direction);
    entry.insert(QStringLiteral("gradientRange"), range);
    const QString curve = slot < filamentMixedGradientCurve_.size()
                              ? filamentMixedGradientCurve_.at(slot)
                              : QString();
    entry.insert(QStringLiteral("curveText"), curve);
    entry.insert(QStringLiteral("curveAnchors"),
                 OWzx::MixedFilamentService::parseGradientCurveAnchors(curve));
    entry.insert(QStringLiteral("perPart"),
                 slot < filamentMixedGradientPerPart_.size()
                     && flagTextTrue(filamentMixedGradientPerPart_.at(slot)));
    entry.insert(QStringLiteral("broken"), mixedFilamentSlotBroken(slot));
    entry.insert(QStringLiteral("color"), filamentColourForSlot(slot));
    QVariantList stops;
    if (gradient && comps.size() == 2)
    {
      const QStringList colours = physicalSlotColours();
      const auto colourAt = [&](int oneBased) -> QString {
        const int idx = oneBased - 1;
        return idx >= 0 && idx < colours.size() ? colours.at(idx) : QString();
      };
      const QString first = colourAt(comps.value(0, 0));
      const QString second = colourAt(comps.value(1, 0));
      if (!first.isEmpty() && !second.isEmpty())
        stops = OWzx::MixedFilamentService::gradientRampColors(first, second, curve, range, 12);
    }
    entry.insert(QStringLiteral("gradientStops"), stops);
    out.append(entry);
  }
  return out;
}

int ConfigViewModel::filamentSlotLimit() const
{
  return kFilamentSlotLimit;
}

QHash<QString, QVariant> ConfigViewModel::mixedFilamentConfigOverlay()
{
  // The 7 upstream s_project_options mixed keys, sized to the slot count so
  // SliceConfigBuilder can write them as engine vectors without guessing.
  resizeMixedMetadata(filamentSlotCount());
  QHash<QString, QVariant> out;
  out.insert(QStringLiteral("filament_is_mixed"), filamentMixedFlags_);
  out.insert(QStringLiteral("filament_mixed_components"), filamentMixedComponents_);
  out.insert(QStringLiteral("filament_mixed_sublayer_ratios"), filamentMixedSublayerRatios_);
  out.insert(QStringLiteral("filament_mixed_gradient"), filamentMixedGradientFlags_);
  out.insert(QStringLiteral("filament_mixed_gradient_range"), filamentMixedGradientRange_);
  out.insert(QStringLiteral("filament_mixed_gradient_curve"), filamentMixedGradientCurve_);
  out.insert(QStringLiteral("filament_mixed_gradient_per_part"), filamentMixedGradientPerPart_);
  return out;
}

QVariantMap ConfigViewModel::mixedFilamentEditorContext(int slot) const
{
  QVariantMap ctx;
  ctx.insert(QStringLiteral("physicalColors"), physicalSlotColours());
  QStringList names;
  const int count = filamentSlotCount();
  for (int i = 0; i < count; ++i)
  {
    if (isMixedFilamentSlot(i))
      continue;
    names.append(filamentPresetForSlot(i));
  }
  ctx.insert(QStringLiteral("physicalNames"), names);
  ctx.insert(QStringLiteral("physicalTypes"), physicalSlotTypes());
  ctx.insert(QStringLiteral("physicalCount"), physicalFilamentSlotCount());
  ctx.insert(QStringLiteral("maxSlots"), kFilamentSlotLimit);
  const QVariantList slotEntries = mixedFilamentSlots();
  QVariantMap existing;
  bool found = false;
  for (const QVariant &entryVar : slotEntries)
  {
    const QVariantMap entry = entryVar.toMap();
    if (entry.value(QStringLiteral("slot")).toInt() == slot)
    {
      existing = entry;
      found = true;
      break;
    }
  }
  ctx.insert(QStringLiteral("existing"), found ? QVariant(existing) : QVariant());
  ctx.insert(QStringLiteral("editing"), found);
  return ctx;
}

QVariantMap ConfigViewModel::validateMixedFilamentDraft(const QVariantMap &draft,
                                                        int editSlot) const
{
  QVariantMap result;
  result.insert(QStringLiteral("ok"), false);
  result.insert(QStringLiteral("errors"), QVariantMap{});
  const MixedDraft parsed(draft);
  const int total = filamentSlotCount();
  const int physical = physicalFilamentSlotCount();
  QVariantMap errors;
  if (!parsed.valid)
  {
    errors.insert(QStringLiteral("filament_mixed_components"),
                  tr("Select at least 2 component filaments with ratios."));
    result.insert(QStringLiteral("errors"), errors);
    return result;
  }
  if (physical < 2)
  {
    errors.insert(QStringLiteral("filament_is_mixed"),
                  tr("Mixing needs at least 2 physical filaments."));
    result.insert(QStringLiteral("errors"), errors);
    return result;
  }

  // Simulate the slot metadata the commit would produce (upstream validates
  // the full DynamicPrintConfig in DynamicPrintConfig::validate via
  // validate_mixed_filament_params; the draft check runs the same engine
  // function once over the post-commit shape).
  const int simulatedTotal = editSlot >= 0 && editSlot < total ? total : total + 1;
  QStringList components, ratios, gradientFlags, gradientRange, gradientCurve;
  QVariantList isMixedVariant;
  isMixedVariant.reserve(simulatedTotal);
  for (int i = 0; i < simulatedTotal; ++i)
  {
    const int source = i < total ? i : -1;
    isMixedVariant.append(bool(source >= 0 && isMixedFilamentSlot(source)) || source == editSlot);
    components.append(source >= 0 && source < filamentMixedComponents_.size()
                          ? filamentMixedComponents_.at(source)
                          : QString());
    ratios.append(source >= 0 && source < filamentMixedSublayerRatios_.size()
                      ? filamentMixedSublayerRatios_.at(source)
                      : QString());
    gradientFlags.append(flagText(source >= 0
                                      && source < filamentMixedGradientFlags_.size()
                                      && flagTextTrue(filamentMixedGradientFlags_.at(source))));
    gradientRange.append(source >= 0 && source < filamentMixedGradientRange_.size()
                             ? filamentMixedGradientRange_.at(source)
                             : QString());
    gradientCurve.append(source >= 0 && source < filamentMixedGradientCurve_.size()
                             ? filamentMixedGradientCurve_.at(source)
                             : QString());
  }
  if (editSlot >= 0 && editSlot < simulatedTotal)
  {
    components[editSlot] = parsed.componentsText();
    ratios[editSlot] = parsed.ratiosText();
    gradientFlags[editSlot] = flagText(parsed.gradient);
    gradientRange[editSlot] = parsed.rangeText();
    gradientCurve[editSlot] = parsed.curveText();
  }
  else
  {
    const int newSlot = simulatedTotal - 1;
    isMixedVariant[newSlot] = true;
    components[newSlot] = parsed.componentsText();
    ratios[newSlot] = parsed.ratiosText();
    gradientFlags[newSlot] = flagText(parsed.gradient);
    gradientRange[newSlot] = parsed.rangeText();
    gradientCurve[newSlot] = parsed.curveText();
  }
  QVariantList gradientFlagsVariant;
  for (const QString &f : gradientFlags)
    gradientFlagsVariant.append(flagTextTrue(f));
  const QVariantMap checked = OWzx::MixedFilamentService::validateMixedFilamentParams(
      isMixedVariant, components, ratios, gradientFlagsVariant, gradientRange, gradientCurve);

  result.insert(QStringLiteral("ok"), checked.value(QStringLiteral("ok")));
  result.insert(QStringLiteral("errors"), checked.value(QStringLiteral("errors")));
  return result;
}

QVariantMap ConfigViewModel::commitMixedFilamentSlot(int slot, const QVariantMap &draft)
{
  QVariantMap result;
  result.insert(QStringLiteral("ok"), false);
  result.insert(QStringLiteral("errors"), QVariantMap{});
  result.insert(QStringLiteral("slot"), slot);

  const MixedDraft parsed(draft);
  const int total = filamentSlotCount();
  const int physical = physicalFilamentSlotCount();
  const int editSlot = slot;

  const QVariantMap validation = validateMixedFilamentDraft(draft, editSlot);
  if (!validation.value(QStringLiteral("ok")).toBool())
  {
    result.insert(QStringLiteral("errors"), validation.value(QStringLiteral("errors")));
    return result;
  }
  if (!parsed.valid)
    return result;
  if (editSlot >= 0 && (editSlot >= total || !isMixedFilamentSlot(editSlot)))
    return result;

  if (editSlot < 0)
  {
    // Create: upstream create_mixed_filament_from_result (Plater.cpp:5042-5167)
    // -- the slot is appended, takes the first component's preset and colour,
    // and its metadata column is written.
    if (physical < 2 || total >= kFilamentSlotLimit)
      return result;
    const int newSlot = total;
    const int firstComponent = parsed.components.first();
    if (firstComponent < 1 || firstComponent > physical)
      return result;
    // The preset of the first physical component (1-based -> slot index).
    const QString presetName = filamentPresetForSlot(firstComponent - 1);
    filamentSlotPresets_.append(presetName);
    filamentSlotColours_.append(QString());
    appendMixedSlotMetadata();
    Q_ASSERT(filamentMixedFlags_.size() == filamentSlotCount());
    filamentMixedFlags_[newSlot] = flagText(true);
    filamentMixedComponents_[newSlot] = parsed.componentsText();
    filamentMixedSublayerRatios_[newSlot] = parsed.ratiosText();
    filamentMixedGradientFlags_[newSlot] = flagText(parsed.gradient);
    filamentMixedGradientRange_[newSlot] = parsed.rangeText();
    filamentMixedGradientCurve_[newSlot] = parsed.curveText();
    filamentMixedGradientPerPart_[newSlot] =
        flagText(parsed.gradient && parsed.perPart);
    refreshMixedSlotColour(newSlot);
    result.insert(QStringLiteral("slot"), newSlot);
  }
  else
  {
    // Edit: upstream Sidebar::edit_mixed_filament (Plater.cpp:5188-5343)
    // rewrites the row in place; the slot keeps its index and preset.
    filamentMixedComponents_[editSlot] = parsed.componentsText();
    filamentMixedSublayerRatios_[editSlot] = parsed.ratiosText();
    filamentMixedGradientFlags_[editSlot] = flagText(parsed.gradient);
    filamentMixedGradientRange_[editSlot] = parsed.rangeText();
    filamentMixedGradientCurve_[editSlot] = parsed.curveText();
    filamentMixedGradientPerPart_[editSlot] =
        flagText(parsed.gradient && parsed.perPart);
    refreshMixedSlotColour(editSlot);
    result.insert(QStringLiteral("slot"), editSlot);
  }

  refreshDynamicEnumOptions();
  refreshFilamentSlotCompatibility();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  result.insert(QStringLiteral("ok"), true);
  return result;
}

QString ConfigViewModel::mixedBlendPreview(const QVariantList &hexColors,
                                           const QVariantList &weightsPercent) const
{
  QStringList colors;
  QList<int> weights;
  for (const QVariant &c : hexColors)
    colors.append(c.toString());
  for (const QVariant &w : weightsPercent)
    weights.append(w.toInt());
  return OWzx::MixedFilamentService::blendMulti(colors, weights);
}

QVariantList ConfigViewModel::mixedGradientRamp(const QString &firstHex, const QString &secondHex,
                                                const QString &curveText, const QString &rangeText,
                                                int steps) const
{
  return OWzx::MixedFilamentService::gradientRampColors(firstHex, secondHex, curveText,
                                                        rangeText, steps);
}

QVariantList ConfigViewModel::mixedCurveSamples(const QString &curveText, const QString &rangeText,
                                                int steps) const
{
  return OWzx::MixedFilamentService::gradientCurveSamples(curveText, rangeText, steps);
}

QString ConfigViewModel::mixedSerializeGradientCurve(const QVariantList &anchors) const
{
  return OWzx::MixedFilamentService::serializeGradientCurve(anchors);
}

QVariantMap ConfigViewModel::mixedSlotConflictForRemoval(int from, int to) const
{
  QVariantMap out;
  const int total = filamentSlotCount();
  out.insert(QStringLiteral("fromIsMixed"), from >= 0 && from < total && isMixedFilamentSlot(from));
  out.insert(QStringLiteral("toIsMixed"),
             to >= 0 && to < total && to != from && isMixedFilamentSlot(to));

  // Upstream Sidebar::change_filament guard (Plater.cpp:5897-5930): merging
  // a physical filament into a mixed slot that lists it as a component would
  // delete the very filament the mix depends on.
  bool targetUsesSource = false;
  if (to >= 0 && to < total && to != from && !isMixedFilamentSlot(from)
      && isMixedFilamentSlot(to))
  {
    const QString compText = to < filamentMixedComponents_.size()
                                 ? filamentMixedComponents_.at(to)
                                 : QString();
    for (int c : OWzx::MixedFilamentService::parseComponents(compText))
    {
      if (c == from + 1)
      {
        targetUsesSource = true;
        break;
      }
    }
  }
  out.insert(QStringLiteral("mergeTargetUsesSource"), targetUsesSource);

  // Plain-delete impact: which mixed slots reference `from` as a component
  // (they survive with a 0 sentinel, upstream on_filaments_delete leaves the
  // broken mix in place behind the BBLMixedFilamentBroken warning).
  QVariantList referencing;
  if (from >= 0 && from < total && !isMixedFilamentSlot(from))
  {
    for (int i = 0; i < total && i < filamentMixedComponents_.size(); ++i)
    {
      if (!flagTextTrue(filamentMixedFlags_.value(i)) || i == from)
        continue;
      const QList<int> comps =
          OWzx::MixedFilamentService::parseComponents(filamentMixedComponents_.at(i));
      if (!comps.contains(from + 1))
        continue;
      QVariantMap entry;
      entry.insert(QStringLiteral("slot"), i);
      entry.insert(QStringLiteral("number"), i + 1);
      QVariantList compsList;
      for (int c : comps)
        compsList.append(c);
      entry.insert(QStringLiteral("components"), compsList);
      referencing.append(entry);
    }
  }
  out.insert(QStringLiteral("referencingSlots"), referencing);
  out.insert(QStringLiteral("hasConflict"), targetUsesSource || !referencing.isEmpty());
  return out;
}
