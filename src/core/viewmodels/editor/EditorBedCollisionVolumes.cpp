// EditorBedCollisionVolumes.cpp — the EditorViewModel collision-volume prism
// surface (v2.5.3 batch B2), split from EditorViewModel.cpp (PHASE-E-SIZE:
// per-TU <= 2000 lines).
//
// Contents:
//  - refreshCollisionVolumes: resolves bed_exclude_volumes /
//    bed_exclude_volume_mode / extruder_bed_exclude_volumes / extruder_offset
//    through the REAL upstream resolver Slic3r::get_bed_excluded_regions_
//    by_extruder (PrintConfig.cpp:14207) on the resolved plate config and
//    publishes the prism payload the renderer draws.
//
// Source truth: third_party/OrcaSlicer PartPlate.cpp:2145-2160 (per-nozzle
// preview dedup) + PrintConfig.cpp:13890-14290 (region parsing / per-extruder
// resolution) — see docs/源码对照迁移任务追踪.md 批次 B2.

#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include <libslic3r/ExclusionVolumeGeometry.hpp>

using namespace OWzx::EditorInternal;

// v2.5.3 collision volumes (B2): the prism payload resolves the same way the
// slicer resolves its travel-avoidance obstacles — one shared resolver, so
// the drawn volumes can never drift from the ones the engine checks against.
// Only Purpose::CollisionVolume regions enter the payload: the legacy
// bed_exclude_area keep-out keeps its flat bed overlay (EXCLAREA) and, being
// bed-fixed and shared, repeats in every nozzle group exactly like upstream's
// preview dedup (PartPlate.cpp:2152-2160) — collision-only filtering drops
// those duplicates at the source.
void EditorViewModel::refreshCollisionVolumes()
{
  QVariantList volumes;
  if (configViewModel_)
  {
    try
    {
      const Slic3r::DynamicPrintConfig *plateCfg =
          projectService_ ? projectService_->plateDynamicConfig(currentPlateIndex()) : nullptr;
      const Slic3r::DynamicPrintConfig resolved =
          OWzx::SliceConfigBuilder::makeResolvedPlateConfig(
              configViewModel_->mergedConfigValues(), plateCfg);

      const std::vector<std::vector<Slic3r::BedExcludeRegion>> regionsByExtruder =
          Slic3r::get_bed_excluded_regions_by_extruder(resolved);
      const Slic3r::BedExcludeVolumeMode mode =
          Slic3r::active_bed_exclude_volume_mode(resolved);

      // Upstream preview loop (PartPlate.cpp:2153-2160): shared mode keeps a
      // single copy; the nozzle-specific modes resolve one group per physical
      // nozzle (toolhead_offset already carries each nozzle's XY translation,
      // per_extruder each nozzle's own spec).
      for (size_t extruderId = 0; extruderId < regionsByExtruder.size(); ++extruderId)
      {
        if (mode == Slic3r::BedExcludeVolumeMode::Shared && extruderId > 0)
          break;
        for (const Slic3r::BedExcludeRegion &region : regionsByExtruder[extruderId])
        {
          if (!region.is_collision_volume() || region.polygon.points.size() < 3)
            continue;
          QVariantMap entry;
          QVariantList points;
          for (const Slic3r::Point &pt : region.polygon.points)
          {
            // Scaled slic3r µm -> bed-local mm (same units the flat
            // bed_exclude_area overlay and the slicer geometry use).
            points.append(Slic3r::unscale<double>(pt.x()));
            points.append(Slic3r::unscale<double>(pt.y()));
          }
          entry.insert(QStringLiteral("points"), points);
          // The parser fills z_min/z_max with the full printable height when
          // the spec carries no Z range (PrintConfig.cpp:14034-14037), so the
          // region fields are the prism heights verbatim.
          entry.insert(QStringLiteral("zMin"), region.z_min);
          entry.insert(QStringLiteral("zMax"), region.z_max);
          entry.insert(QStringLiteral("extruder"), int(extruderId));
          volumes.append(entry);
        }
      }
    }
    catch (...)
    {
      // Unresolvable config: keep the previous surface untouched below.
    }
  }

  if (m_collisionVolumes == volumes)
    return;
  m_collisionVolumes = volumes;
  emit collisionVolumesChanged();
}
