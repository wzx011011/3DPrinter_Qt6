#pragma once

#include <atomic>
#include <memory>

#include <QString>

#include <libslic3r/Model.hpp>

namespace OWzx::ProjectInternal
{

// Fast memory-mapped binary STL loader with TBB radix vertex welding and
// fast extremal-sampling 3D convex hull construction for large meshes.
// Falls back cleanly (returns false) for ASCII STLs, malformed records,
// non-manifold / negative-volume meshes, or multi-shell pinch vertices so
// callers can delegate those edge cases to OrcaSlicer's full admesh repair.
bool tryReadBinaryStlFast(const QString &localPath,
                          Slic3r::LoadStrategy loadStrategy,
                          Slic3r::Model &outModel,
                          const std::shared_ptr<std::atomic_bool> &cancelFlag);

} // namespace OWzx::ProjectInternal
