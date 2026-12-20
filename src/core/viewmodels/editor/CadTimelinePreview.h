#pragma once

#include <QObject>
#include <QPointer>
#include <memory>

class EditorViewModel;

namespace OWzx {
class CadParametricService;
class SceneRenderStore;
struct MeshChunk;

// A temporary substitution in the immutable render snapshot. The document,
// its mesh pool, undo history and any snapshots always see the finished CAD.
class CadTimelinePreview final : public QObject {
public:
  CadTimelinePreview(EditorViewModel &editor, CadParametricService &cad);
  void clear();

private:
  void sync();

  EditorViewModel &editor_;
  QPointer<CadParametricService> cad_;
  QPointer<SceneRenderStore> store_;
  std::shared_ptr<const MeshChunk> original_;
  std::shared_ptr<const MeshChunk> displayed_;
  quint64 generation_ = 0;
  quint64 recordSerial_ = 0;
  int step_ = -1;
};
} // namespace OWzx
