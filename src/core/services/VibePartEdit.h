#pragma once

#include "core/services/VibeSurface.h"
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>
#include <array>
#include <vector>

class EditorViewModel;
class ProjectService;
namespace Slic3r { class TriangleMesh; }

namespace OWzx {
struct OrbitScene;
using PartMesh = std::shared_ptr<const Slic3r::TriangleMesh>;
struct PartFrame {
  PartMesh mesh;
  std::array<double, 16> matrix;
};

struct PartTarget {
  int object = -1;
  int volume = -1;
  quint64 objectId = 0;
  quint64 volumeId = 0;
  quint64 revision = 0;
  PartFrame selected;
  std::vector<PartFrame> others;
  bool current(ProjectService *project, EditorViewModel *editor) const;
  QString dimensions() const;
};

struct PartPreview {
  PartMesh replacement;
  QString name;
  QStringList images;
  QString error;
  bool preserveLocalFrame = false;
};

struct Contact {
  std::array<double, 3> point{};
  double volume = 0;
};
Contact partContact(const PartTarget &, const Slic3r::TriangleMesh *candidate = nullptr);
bool attachPart(const PartTarget &, Slic3r::TriangleMesh &, const Contact &);
enum class Fit { Original, Center, Grip };
bool editablePart(ProjectService *project, int object, int volume);
PartTarget capturePart(ProjectService *project, int object, int volume);
std::shared_ptr<const OrbitScene> buildOrbitScene(const PartTarget &target);
QImage orbitSceneImage(const OrbitScene &scene, double yaw, double pitch, SurfaceView &map);
QString orbitTarget(const PartTarget &, double yaw, double pitch, SurfaceView &map);
QStringList previewTarget(const PartTarget &target, QVector<SurfaceView> *maps = nullptr,
                          QVector<QImage> *images = nullptr,
                          std::shared_ptr<const OrbitScene> *cachedScene = nullptr);
PartPreview previewPart(const PartTarget &target, const QString &path, const QString &name,
                        Fit fit, Contact contact = {});
PartPreview comparePart(const PartTarget &, PartMesh, const QString &);
PartPreview sculptPart(const PartTarget &, const SurfaceView &, const SurfaceMask &,
                       int mode, double mm, const QString &name);
bool commitPart(ProjectService *project, EditorViewModel *editor,
                const PartTarget &target, const PartPreview &preview);
}
