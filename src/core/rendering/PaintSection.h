#pragma once

#include "GizmoVertex.h"
#include <QObject>
#include <QVector4D>
#include <array>
#include <memory>
#include <vector>

namespace OWzx {
struct SceneSnapshot;
struct PaintClippingState;

// GUI-side owner. Only immutable mesh handles and value transforms cross
// into the slicing job. A moving slider can queue at most one replacement.
class PaintSection final : public QObject
{
  Q_OBJECT
public:
  using Scene = std::shared_ptr<const SceneSnapshot>;
  using Vertices = std::vector<GizmoVertex>;
  using Fill = std::shared_ptr<const Vertices>;

  void refresh(const Scene &source, int object, int instance, double ratio,
               const QVector4D &anchor, const QVector3D &forward);
  const Scene &scene() const { return scene_; }
  const Fill &fill() const { return fill_; }
  const auto &plane() const { return plane_; }

signals:
  void fillChanged();

private:
  void startPending();
  Scene source_, scene_;
  int object_ = -1, instance_ = -1;
  std::array<float, 4> plane_{};
  Fill fill_;
  std::shared_ptr<const PaintClippingState> pending_;
  quint64 generation_ = 0;
  bool running_ = false;
};
} // namespace OWzx
