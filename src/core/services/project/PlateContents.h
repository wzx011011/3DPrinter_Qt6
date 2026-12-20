#pragma once

#include <libslic3r/Model.hpp>

#include <QHash>
#include <QList>
#include <QVariant>
#include <map>
#include <memory>
#include <vector>

class ProjectService;

namespace OWzx {

// Own only the geometry absent from the live document. Whole objects retain
// their original parent model and IDs while detached. A partial removal keeps
// the original instance, including its assembly transform and printable bit.
class PlateContents final {
 public:
  bool take(ProjectService &project, int plateIndex);
  bool takeObjects(ProjectService &project, const QList<int> &indices);
  bool restore(ProjectService &project);

 private:
  bool takeSelection(ProjectService &project, const std::map<int, std::vector<int>> &removed);
  struct Member {
    int printIndex, object, instance;
    bool outside;
  };
  bool wholeObjects_ = false;
  std::vector<Member> members_;
  struct RemovedObject {
    int index;
    quint64 origin;
  };
  struct RemovedInstance {
    int objectIndex, instanceIndex;
    quint64 origin;
    std::unique_ptr<Slic3r::ModelInstance> instance;
  };

  quint64 modelId_ = 0;
  std::vector<RemovedObject> objects_;
  std::vector<RemovedInstance> instances_;
  Slic3r::Model detached_;
  QHash<int, QHash<QString, QVariant>> objectOverrides_, volumeOverrides_;
};

} // namespace OWzx
