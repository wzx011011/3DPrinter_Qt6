#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace Slic3r {
class Model;
class TriangleMesh;
}

namespace OWzx::ObjColor {

// These buffers only live between import and the user's decision. A mesh
// remains shared across Model::add_object and convert_multipart_object, even
// though those operations assign fresh object and volume IDs.
struct Source {
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
  std::vector<std::array<QRgb, 3>> corners; // zero = no colour, opaque black is nonzero
};
using Sources = std::vector<Source>;

struct Face {
  std::array<quint8, 3> colors; // 1-based leaf indices, 0 = inherit
  quint8 largestAngle;
};
struct Part {
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
  std::vector<Face> faces;
};

struct Palette {
  std::vector<QRgb> colors;
  std::vector<int> rowForLeaf;
};
struct Import {
  std::vector<Part> parts;
  std::vector<Palette> levels; // level i has i+1 editable colours
  qsizetype uncoloredFaces = 0;
};

// Worker-only. Missing materials leave their triangles unassigned.
Slic3r::Model read(const QString &path, Sources &sources, const std::atomic_bool &cancel);
std::shared_ptr<const Import> prepare(Sources sources, const QList<const Slic3r::Model *> &models,
                                      const std::atomic_bool &cancel);
double distance(QRgb color, const QColor &target);

struct Paint;
std::shared_ptr<const Paint> paint(const Import &source, const QList<int> &filamentIds,
                                   const std::atomic_bool &cancel);

// UI thread. Pin the post-adoption identities and reject stale candidates
// before the first write. Undo uses the project's restored object lineage.
struct Target {
  int object;
  int volume;
  quint64 objectId;
  quint64 volumeId;
  quint64 timestamp;
};
using Targets = std::vector<Target>;
Targets locate(const Slic3r::Model &model, int first, const Import &source);
bool current(const Slic3r::Model &model, const Targets &targets, const Import &source);
QList<int> write(Slic3r::Model &model, const Targets &targets, const Paint &paint, bool forward);

} // namespace OWzx::ObjColor
