#pragma once

#include <QtGlobal>
#include <libslic3r/Point.hpp>

namespace OWzx {

// An unset assembly pose follows the print transform. Its effective matrix is
// a starting point for edits only and must never be written back on undo.
struct AssemblyTransform
{
  int objectIndex;
  int instanceIndex;
  quint64 modelId;
  quint64 objectOrigin;
  quint64 instanceId;
  Slic3r::Transform3d matrix;
  Slic3r::Vec3d offsetToAssembly;
  bool initialized;

  bool sameTarget(const AssemblyTransform &other) const
  {
    return objectIndex == other.objectIndex && instanceIndex == other.instanceIndex
        && modelId == other.modelId && objectOrigin == other.objectOrigin && instanceId == other.instanceId;
  }

  bool operator==(const AssemblyTransform &other) const
  {
    return sameTarget(other) && initialized == other.initialized && offsetToAssembly == other.offsetToAssembly
        && (!initialized || matrix.matrix() == other.matrix.matrix());
  }
};

} // namespace OWzx
