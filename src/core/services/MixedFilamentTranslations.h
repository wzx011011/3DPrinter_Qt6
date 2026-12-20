#pragma once

#include <QCoreApplication>

// lupdate scans src/ only. Keep the untranslated engine templates (including
// the percent delimiters) in sync with the pinned engine and patch 0030.
namespace OWzx {
[[maybe_unused]] inline constexpr const char *mixedFilamentMessages[] = {
    QT_TRANSLATE_NOOP("SlicerEngine", "Cannot separate painted regions. Check the model and repaint the affected areas."),
    QT_TRANSLATE_NOOP("SlicerEngine", "A painted region has an invalid setting. Select a valid setting and repaint the region."),
    QT_TRANSLATE_NOOP("SlicerEngine", "A mixed filament cannot be resolved. Reselect its physical filaments before slicing."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Change filament G-code selects a virtual mixed filament. Select a physical tool instead."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Change filament G-code ends on tool T%1% instead of T%2%. Select the correct tool or pause for manual filament change after the selection."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Manual filament change uses an unverified firmware command. Check that the macro pauses or switches filament at every change before printing."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Manual change from filament %1% to %2% contains no pause or matching tool selection. Add M600, PAUSE or the printer's filament change command to Change filament G-code."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Object '%1%' (ID %2%), layer %3% at Z=%4% mm: mixed filament %5% cannot fit %6% colors in %7% mm at a minimum of %8% mm each. Increase the layer height, reduce the number of colors or lower Minimum mixed sublayer thickness."),
    QT_TRANSLATE_NOOP("SlicerEngine", "No tool for filament %1%. Assign a physical tool or configure multi-material or manual filament changes."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Complete the filament to nozzle mapping before slicing this mixed plate."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Assign an available nozzle to filament %1% or configure filament changes."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Use nozzles of the same diameter for all filaments printed on this mixed plate."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Mixed filament %1% has a missing component. Reselect the physical filaments."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Select filaments of the same material type for mixed filament %1%."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Disable Z contouring on '%1%' to print mixed sublayers."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Disable scarf joint seams on '%1%' to print mixed sublayers."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Minimum mixed sublayer thickness"),
    QT_TRANSLATE_NOOP("SlicerEngine", "Adjust mixed and gradient ratios to keep each sublayer at least this thick. The total layer height stays the same. Set to 0 to disable the limit."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Use a finite, non-negative thickness in mm."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Mixed color sublayer"),
    QT_TRANSLATE_NOOP("SlicerEngine", "Enable mixed color sublayer splitting. When enabled, layers containing mixed color filaments will be split into sub-layers to achieve color mixing effects."),
};
} // namespace OWzx
