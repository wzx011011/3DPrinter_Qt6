#pragma once

#include <libslic3r/ObjectID.hpp>

namespace OWzx {

// Undo may replay a geometry ID while keeping the live configuration and
// annotation objects. Ordinary copies must always use the engine's new IDs.
struct HistoryIdentity final : Slic3r::ObjectBase {
  HistoryIdentity() = default;
  explicit HistoryIdentity(Slic3r::ObjectID id) : ObjectBase(id) {}
  explicit HistoryIdentity(const Slic3r::ObjectBase &source) : ObjectBase(source.id()) {}
  void restore(Slic3r::ObjectBase &target) const { target = *this; }
};

} // namespace OWzx
