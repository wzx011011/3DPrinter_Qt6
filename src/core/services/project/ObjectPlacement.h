#pragma once

#include <QList>

namespace OWzx {
// One object-level flag and the exact Z offsets of all its instances.
// The origin survives deep undo restoration, but not duplication.
struct ObjectDropState {
  int objectIndex;
  quint64 origin;
  bool autoDrop;
  QList<double> instanceZ;
};
} // namespace OWzx
