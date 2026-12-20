#pragma once

#include <libslic3r/Model.hpp>
#include "core/services/project/HistoryIdentity.h"

#include <QHash>
#include <QList>
#include <QVariant>
#include <memory>
#include <optional>
#include <vector>

class ProjectService;

namespace OWzx {

// One selection is one transaction. Only deleted parts leave the model.
// Collapsing to a single part also changes the local frame and settings.
class VolumeRemoval final {
public:
  bool take(ProjectService &project, int objectIndex, QList<int> indices);
  bool restore(ProjectService &project);

private:
  struct Removed {
    int index;
    std::unique_ptr<Slic3r::ModelVolume> volume;
  };
  struct Collapse {
    explicit Collapse(const Slic3r::ModelVolume &volume) : before(volume) {}
    HistoryIdentity before, after;
    Slic3r::Geometry::Transformation local;
    std::vector<Slic3r::Geometry::Transformation> instances;
    Slic3r::ModelConfig objectConfig, volumeConfig;
  };

  int objectIndex_ = -1;
  quint64 model_ = 0, host_ = 0;
  QList<quint64> before_, after_;
  std::vector<Removed> removed_;
  std::optional<Collapse> collapse_;
  QHash<int, QHash<QString, QVariant>> overrides_;
};

} // namespace OWzx
