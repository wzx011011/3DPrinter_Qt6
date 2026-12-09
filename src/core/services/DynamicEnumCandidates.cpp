#include "core/services/DynamicEnumCandidates.h"

#include <iterator>

namespace DynamicEnumCandidates
{
namespace
{
// Upstream label for the first entry (Plater.cpp:1345, _L("Default") with the
// zh_CN catalog string of OrcaSlicer_zh_CN.po:3068-3069).
const QString kDefaultFilamentLabel = QStringLiteral("默认");
constexpr const char *kDefaultFilamentValue = "0";

// Upstream enum_values keys of input_shaping_type (PrintConfig.cpp:5579).
// The def labels are byte-identical strings for this option, so a key doubles
// as its def label when a caller needs one.
const char *const kShaperTypeKeys[] = {
    "Default", "MZV", "ZV", "ZVD", "ZVDD", "ZVDDD", "EI", "EI2",
    "2HUMP_EI", "EI3", "3HUMP_EI", "DAA", "Disable",
};

// Upstream InputShaperType enum order (PrintConfig.hpp:566-581) -- the index
// into kShaperTypeKeys of each enumerator.
enum ShaperTypeIndex
{
  stDefault = 0,
  stMZV,
  stZV,
  stZVD,
  stZVDD,
  stZVDDD,
  stEI,
  stEI2,
  stTwoHumpEI,
  stEI3,
  stThreeHumpEI,
  stDAA,
  stDisable,
};

QString shaperKey(int index)
{
  return index >= 0 && size_t(index) < std::size(kShaperTypeKeys)
             ? QString::fromLatin1(kShaperTypeKeys[index])
             : QString();
}
} // namespace

const QVector<Binding> &bindings()
{
  static const QVector<Binding> table = {
      {"support_filament", Source::PhysicalFilamentSlots},
      {"support_interface_filament", Source::PhysicalFilamentSlots},
      {"outer_wall_filament_id", Source::FilamentSlots},
      {"inner_wall_filament_id", Source::FilamentSlots},
      {"sparse_infill_filament_id", Source::FilamentSlots},
      {"internal_solid_filament_id", Source::FilamentSlots},
      {"top_surface_filament_id", Source::FilamentSlots},
      {"bottom_surface_filament_id", Source::FilamentSlots},
      {"wipe_tower_filament", Source::PhysicalFilamentSlots},
      {"input_shaping_type", Source::ShaperTypesForFlavor},
  };
  return table;
}

Candidates filamentSlots(const QStringList &filamentTypes, const QStringList &slotColours,
                         const QBitArray &mixedSlots, bool physicalOnly)
{
  Candidates out;
  out.intValues = true;
  out.openEnum = false;
  // Plater.cpp:1365-1380: slot_map[0] = 0 is "Default"; get_value beyond the
  // table returns 0.
  out.labels.append(kDefaultFilamentLabel);
  out.values.append(QLatin1String(kDefaultFilamentValue));
  out.colors.append(QString());
  const int slotCount = filamentTypes.size();
  for (int slot = 0; slot < slotCount; ++slot)
  {
    // Plater.cpp:1390-1391: physical_only skips mixed slots.
    if (physicalOnly && slot < mixedSlots.size() && mixedSlots.testBit(slot))
      continue;
    // Plater.cpp:1392-1396: the label is the preset's filament display type;
    // an empty type falls back to the bare slot number so the entry stays
    // selectable.
    const QString type = filamentTypes.at(slot);
    out.labels.append(type.isEmpty() ? QString::number(slot + 1) : type);
    out.values.append(QString::number(slot + 1));
    const QString colour = slot < slotColours.size() ? slotColours.at(slot) : QString();
    out.colors.append(colour);
  }
  return out;
}

Candidates shaperTypes(Slic3r::GCodeFlavor flavor)
{
  Candidates out;
  out.intValues = false;
  out.openEnum = false;
  // Tab.cpp:6604-6641 input_shaper_types_for_flavor.
  switch (flavor)
  {
  case Slic3r::gcfKlipper:
    for (int idx : {stDefault, stZV, stMZV, stZVD, stEI, stTwoHumpEI, stThreeHumpEI, stDisable})
      out.values.append(shaperKey(idx));
    break;
  case Slic3r::gcfRepRapFirmware:
    for (int idx : {stDefault, stMZV, stZVD, stZVDD, stZVDDD, stEI2, stEI3, stDAA, stDisable})
      out.values.append(shaperKey(idx));
    break;
  case Slic3r::gcfMarlinFirmware:
    for (int idx : {stZV, stDisable})
      out.values.append(shaperKey(idx));
    break;
  default:
    for (int idx : {stDefault, stDisable})
      out.values.append(shaperKey(idx));
    break;
  }
  return out;
}
} // namespace DynamicEnumCandidates
