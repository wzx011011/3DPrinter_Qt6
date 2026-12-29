#pragma once

#include <QUndoCommand>
#include <QPointer>
#include <QVariantMap>
#include <array>
#include <QByteArray>
#include <QVector3D>
#include <QSet>
#include "core/services/project/ArrangeJob.h"
#include "core/services/project/AssemblyTransform.h"
#include "core/services/project/ObjectPlacement.h"
#include <memory>
#include <optional>
#include <libslic3r/TriangleSelector.hpp>
#include <QString>

class ProjectService;
class EditorViewModel;
namespace Slic3r { class TriangleMesh; class ModelVolume; }
namespace OWzx {
class CadParametricService;
class PlateContents;
class VolumeRemoval;
struct CadParametricRecord;
}

// Created when the background model reader commits. Geometry is retained
// only while the import is undone, without a project-wide 3MF round trip.
class ModelImportCommand final : public QUndoCommand
{
public:
  ModelImportCommand(ProjectService *project, bool replacesEmptyScene, const QString &label);
  ~ModelImportCommand() override;
  bool finish();
  void undo() override;
  void redo() override;

private:
  struct State;
  std::unique_ptr<State> state_;
  void publish(bool restoring);
};

// ── TransformCommand ────────────────────────────────────────────────────────
/// Records before/after position/rotation/scale for one object.
/// On undo, restores the old transform. On redo, applies the new transform.
class TransformCommand : public QUndoCommand
{
public:
  /// Stores the old transform in constructor; call setNewTransform() before push().
  TransformCommand(int objectIndex,
                   const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                   ProjectService *service,
                   QUndoCommand *parent = nullptr);

  void setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale);

  void undo() override;
  void redo() override;
  int id() const override { return 1; }
  bool mergeWith(const QUndoCommand *other) override;

private:
  int m_objectIndex;
  QVector3D m_oldPos, m_oldRot, m_oldScale;
  QVector3D m_newPos, m_newRot, m_newScale;
  ProjectService *m_service;
};

// A single assembly gesture is already applied when pushed. Discrete
// operations may merge, while a named drag is its own history boundary.
class AssembleTransformCommand final : public QUndoCommand
{
public:
  AssembleTransformCommand(ProjectService *service, const OWzx::AssemblyTransform &before,
                           const OWzx::AssemblyTransform &after, const QString &dragLabel = {});
  void undo() override;
  void redo() override;
  int id() const override { return m_mergeable ? 7 : -1; }
  bool mergeWith(const QUndoCommand *other) override;

private:
  QPointer<ProjectService> m_service;
  OWzx::AssemblyTransform m_before;
  OWzx::AssemblyTransform m_after;
  bool m_mergeable;
  bool m_firstRedo = true;
};

// ── VolumeTransformCommand ─────────────────────────────────────────────────
/// Records before/after position/rotation/scale for a single ModelVolume.
/// Distinct id (14) so mergeWith never crosses instance/assemble transforms.
class VolumeTransformCommand : public QUndoCommand
{
public:
  VolumeTransformCommand(int objectIndex,
                         int volumeIndex,
                         const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                         ProjectService *service,
                         QUndoCommand *parent = nullptr);

  void setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale);

  void undo() override;
  void redo() override;
  void setHostPlacement(QList<OWzx::ObjectDropState> hosts);
  int id() const override { return m_hosts.isEmpty() ? 14 : -1; }
  bool mergeWith(const QUndoCommand *other) override;

private:
  bool exchangeHosts();
  QList<OWzx::ObjectDropState> m_hosts;
  bool m_firstRedo = true;
  int m_objectIndex;
  int m_volumeIndex;
  QVector3D m_oldPos, m_oldRot, m_oldScale;
  QVector3D m_newPos, m_newRot, m_newScale;
  ProjectService *m_service;
};

// ── InstanceTransformCommand (PER-INSTANCE-SEL) ────────────────────────────
/// Records before/after position/rotation/scale for ONE ModelInstance row of
/// an object (upstream Selection moves the clicked instance, not instance 0).
/// Distinct id (15) so mergeWith never crosses object/volume/assemble
/// transforms; two instance commands merge only on the same
/// (objectIndex, instanceIndex) pair.
class InstanceTransformCommand : public QUndoCommand
{
public:
  InstanceTransformCommand(int objectIndex,
                           int instanceIndex,
                           const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                           ProjectService *service,
                           QUndoCommand *parent = nullptr);

  void setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale);

  void undo() override;
  void redo() override;
  int id() const override { return 15; }
  bool mergeWith(const QUndoCommand *other) override;

private:
  int m_objectIndex;
  int m_instanceIndex;
  QVector3D m_oldPos, m_oldRot, m_oldScale;
  QVector3D m_newPos, m_newRot, m_newScale;
  ProjectService *m_service;
};

// ── MultiTransformCommand ───────────────────────────────────────────────────
/// Records before/after transforms for multiple objects (e.g. uniform scale).
class MultiTransformCommand : public QUndoCommand
{
public:
  MultiTransformCommand(ProjectService *service,
                        QUndoCommand *parent = nullptr);

  /// Add an object transform pair. Must be called before push().
  void addTransform(int objectIndex,
                    const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                    const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale);

  void undo() override;
  void redo() override;

private:
  struct Entry {
    int index;
    QVector3D oldPos, oldRot, oldScale;
    QVector3D newPos, newRot, newScale;
  };
  QList<Entry> m_entries;
  ProjectService *m_service;
};

// Commands that rebuild the scene and invalidate affected plates on replay.
// EditorViewModel can skip the general all-plate fallback for these commands.
class PlateScopedEditCommand : public QUndoCommand
{
protected:
  using QUndoCommand::QUndoCommand;
};

// ── DeleteObjectsCommand ────────────────────────────────────────────────────
// Execute remove() before pushing. Failed selections leave no stack entry.
class DeleteObjectsCommand final : public PlateScopedEditCommand
{
public:
  DeleteObjectsCommand(const QList<int> &indices, ProjectService *service,
                       EditorViewModel *editor, QUndoCommand *parent = nullptr);
  ~DeleteObjectsCommand() override;
  bool remove();
  void undo() override;
  void redo() override;

private:
  ProjectService *m_service;
  EditorViewModel *m_editor;
  QList<int> m_indices;
  QList<quint64> m_origins;
  quint64 m_modelId;
  std::unique_ptr<OWzx::PlateContents> m_removed;
};

// ── AddObjectCommand ────────────────────────────────────────────────────────
// An added object is owned by the command only while the add is undone.
class AddObjectCommand final : public QUndoCommand
{
public:
  AddObjectCommand(int objectIndex, const QString &objectName, ProjectService *service,
                   QUndoCommand *parent = nullptr);
  ~AddObjectCommand() override;
  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  quint64 m_origin;
  ProjectService *m_service;
  std::unique_ptr<OWzx::PlateContents> m_removed;
};

// ── SelectionCommand ────────────────────────────────────────────────────────
/// Records before/after selection state. On undo/redo, restores selection.
class SelectionCommand : public QUndoCommand
{
public:
  SelectionCommand(const QSet<int> &oldSelection, int oldPrimary,
                   const QSet<int> &newSelection, int newPrimary,
                   EditorViewModel *viewModel,
                   QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  QSet<int> m_oldSelection, m_newSelection;
  int m_oldPrimary, m_newPrimary;
  EditorViewModel *m_viewModel;
};

// ── RenameCommand ───────────────────────────────────────────────────────────
/// Records object index, old name, new name. On undo/redo, swaps.
class RenameCommand : public QUndoCommand
{
public:
  RenameCommand(int objectIndex, const QString &oldName, const QString &newName,
                ProjectService *service,
                QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  QString m_oldName;
  QString m_newName;
  ProjectService *m_service;
};

// ── MoveObjectCommand ───────────────────────────────────────────────────────
/// Records fromIndex/toIndex for object reordering (upstream "Object order
/// changed" snapshot, GUI_ObjectList.cpp:2005). undo()/redo() walk the reorder
/// as ADJACENT service steps in either direction -- ProjectService::moveObject
/// only keeps model_ (adjacent swap walk) and the parallel arrays (single
/// swap) consistent for adjacent moves (see UndoCommands.cpp walkObjectOrder).
/// Callers pre-apply the reorder before push() (the established two-phase
/// pattern), so redo() skips its first invocation — QUndoStack::push() runs
/// redo() once and a pre-applied swap would be swapped right back (X6).
class MoveObjectCommand : public QUndoCommand
{
public:
  MoveObjectCommand(int fromIndex, int toIndex,
                    ProjectService *service,
                    QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_fromIndex;
  int m_toIndex;
  ProjectService *m_service;
  /// QUndoStack::push() invokes redo() once while the reorder is already
  /// applied — skip that first call (Qt skip-first pattern, same as
  /// CloneCommand; a swap is not idempotent like Rename/Printable).
  bool m_firstRedoDone = false;
};

// ── CloneCommand ────────────────────────────────────────────────────────────
/// Records the cloned object index. On undo, deletes the clone.
/// On redo, re-creates the clone from the source.
class CloneCommand : public QUndoCommand
{
public:
  CloneCommand(int sourceIndex, int clonedIndex,
               ProjectService *service,
               QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_sourceIndex;
  int m_clonedIndex;
  ProjectService *m_service;
  /// Skip-first-redo flag: the clone ran before push() (see redo()).
  bool m_firstRedoDone = false;
};

// ── VolumeDeleteCommand ─────────────────────────────────────────────────────
// The complete selection is validated before the first part is removed.
class VolumeDeleteCommand final : public PlateScopedEditCommand
{
public:
  VolumeDeleteCommand(int objectIndex, const QList<int> &indices, ProjectService *service,
                      EditorViewModel *editor, QUndoCommand *parent = nullptr);
  ~VolumeDeleteCommand() override;
  bool remove();
  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  QList<int> m_indices;
  ProjectService *m_service;
  EditorViewModel *m_editor;
  std::unique_ptr<OWzx::VolumeRemoval> m_parts;
  bool m_removed = false;
};

// ── BooleanCommand ──────────────────────────────────────────────────────────
/// Records source mesh before boolean operation and tool object snapshot.
/// On undo: restores the source mesh and re-inserts the deleted tool object.
/// On redo: re-executes the boolean operation.
class BooleanCommand : public QUndoCommand
{
public:
  /// Volume-level boolean (pin GLGizmoMeshBoolean): captures FULL 3MF
  /// snapshots of BOTH objects before the operation (same pattern as
  /// DeleteObjectsCommand). Undo deletes the post-op objects and
  /// restores both snapshots at their original indices when the tool was
  /// consumed/modified; redo re-executes on the restored layout.
  BooleanCommand(int srcObjectIndex, int srcVolumeIndex,
                 int toolObjectIndex, int toolVolumeIndex,
                 int operation, bool deleteToolVolume, bool keepPainting,
                 ProjectService *service, EditorViewModel *viewModel,
                 QUndoCommand *parent = nullptr);
  /// Post-op object indices (toolAfter = -1 when the tool object was
  /// deleted). Set by the executor after a successful run.
  void setPostOpIndices(int srcAfter, int toolAfter) { m_srcAfter = srcAfter; m_toolAfter = toolAfter; }

  void undo() override;
  void redo() override;

private:
  struct ObjectSnapshot {
    QString name;
    QVector3D pos, rot, scale;
    bool printable = true;
    bool visible = true;
    int plateIndex = -1;
    int originalIndex = -1;
    QByteArray full3mf;
    // Per-volume material ids: the single-object 3MF snapshot round-trip
    // does not preserve them, so undo reapplies them by volume index.
    QStringList volumeMaterialIds;
  };
  int m_srcObjectIndex;
  int m_srcVolumeIndex;
  int m_toolObjectIndex;
  int m_toolVolumeIndex;
  int m_operation; ///< 0=union, 1=diff, 2=intersect
  bool m_deleteToolVolume;
  bool m_keepPainting = false;
  int m_srcAfter = -1;
  int m_toolAfter = -1;
  bool m_firstRedoDone = false;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
  ObjectSnapshot m_srcSnapshot;
  ObjectSnapshot m_toolSnapshot;
};

/// Lightweight arrange undo: records per-instance matrices before/after
/// plus plate metadata before/after (values only -- no mesh serialization).
/// Arrange never adds/removes instances in the Arrange kind, so undo/redo
/// are exact transform + plate-list restores.
class ArrangeUndoCommand : public QUndoCommand
{
public:
  struct Entry
  {
    int objectIndex = -1; // dispatch-time index (fallback when stableId == 0)
    int instanceIndex = -1;
    std::array<double, 16> matrix{};
    quint64 stableId = 0; // object identity; apply re-resolves by ID
  };
  ArrangeUndoCommand(QList<Entry> before,
                     QList<OWzx::ArrangePlateMeta> beforePlates, int beforeCurrentPlate,
                     ProjectService *service, EditorViewModel *viewModel,
                     QUndoCommand *parent = nullptr);
  void setAfter(QList<Entry> after,
                QList<OWzx::ArrangePlateMeta> afterPlates, int afterCurrentPlate);
  const QList<Entry> &beforeEntries() const { return m_before; }

  void undo() override;
  void redo() override;

private:
  void apply(QList<Entry> &entries, QList<OWzx::ArrangePlateMeta> &plates, int currentPlate);
  QList<Entry> m_before;
  QList<Entry> m_after;
  QList<OWzx::ArrangePlateMeta> m_beforePlates;
  QList<OWzx::ArrangePlateMeta> m_afterPlates;
  int m_beforeCurrent = 0;
  int m_afterCurrent = 0;
  bool m_firstRedoDone = false;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
};

// ── DrillCommand ────────────────────────────────────────────────────────────
/// Records object mesh before drilling. On undo, restores the original mesh.
/// On redo, re-executes the drill operation.
class DrillCommand : public QUndoCommand
{
public:
  /// Captures the object mesh snapshot before drilling.
  DrillCommand(int objectIndex, float radius, float depth,
               int shape, int direction, bool oneLayerOnly,
               ProjectService *service, EditorViewModel *viewModel,
               QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  float m_radius;
  float m_depth;
  int m_shape;
  int m_direction;
  bool m_oneLayerOnly;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
  QByteArray m_meshSnapshot;
  bool m_firstRedoDone = false;
};

// ── SimplifyCommand ───────────────────────────────────────────────────────
/// Records object mesh before simplification. On undo, restores the original mesh.
/// On redo, re-executes the simplify operation.
namespace Slic3r { class TriangleSelector; }
struct SimplifyUndoState {
  std::optional<Slic3r::TriangleSelector::SavedPainting> painting;
  std::vector<std::array<double, 16>> instanceMatrices;
  quint64 volumeId = 0;
};

struct MultiVolumePartSnapshot {
  QString name;
  int extruderId = 0;  // 1-based extruder id (0 = inherit/unset)
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
  std::array<double, 16> volumeMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
  std::optional<Slic3r::TriangleSelector::SavedPainting> painting;
};

struct MultiVolumeUndoState {
  std::vector<MultiVolumePartSnapshot> parts;
  std::vector<std::array<double, 16>> instanceMatrices;
};

class SimplifyCommand : public QUndoCommand
{
public:
  /// Captures the object mesh snapshot before simplification.
  SimplifyCommand(int objectIndex, int wantedCount, float maxError,
                  ProjectService *service, EditorViewModel *viewModel,
                  QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;
  void setAfterSnapshot(const QByteArray &after) { m_meshAfter = after; }
  /// Lightweight value binding (pin apply): shared before/after handles.
  void setMeshHandles(int volumeIndex,
                      const std::shared_ptr<const Slic3r::TriangleMesh> &before,
                      const std::shared_ptr<const Slic3r::TriangleMesh> &after)
  {
    m_volumeIndex = volumeIndex;
    m_meshBefore = before;
    m_meshAfterHandle = after;
  }
  void setExactStates(const SimplifyUndoState &before,
                      const SimplifyUndoState &after)
  {
    m_stateBefore = before;
    m_stateAfter = after;
    m_hasExact = true;
  }

private:
  int m_objectIndex;
  int m_wantedCount;
  float m_maxError;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
  QByteArray m_meshSnapshot;
  QByteArray m_meshAfter;
  int m_volumeIndex = -1;
  std::shared_ptr<const Slic3r::TriangleMesh> m_meshBefore;
  std::shared_ptr<const Slic3r::TriangleMesh> m_meshAfterHandle;
  SimplifyUndoState m_stateBefore;
  SimplifyUndoState m_stateAfter;
  bool m_hasExact = false;
  bool m_firstRedoDone = false;
};

// ── AddVolumeCommand ──────────────────────────────────────────────────────
/// Records object state before adding a text/SVG/emboss volume. On undo, removes
/// the added volume. On redo, re-executes the add operation.

// ── UpdateVolumeMeshCommand ────────────────────────────────────────────────
// Phase 240 (GIZ-06): in-place text-volume re-generation undo (upstream
// GLGizmoEmboss takes an UndoRedo snapshot per emboss edit). Captures the
// volume mesh snapshot BEFORE the update; undo restores it, redo re-applies
// the AFTER snapshot (captured post-update via setAfterSnapshot).
class UpdateVolumeMeshCommand : public QUndoCommand
{
public:
  UpdateVolumeMeshCommand(int objectIndex, int volumeIndex,
                          const QString &volumeName,
                          ProjectService *service,
                          EditorViewModel *viewModel,
                          QUndoCommand *parent = nullptr);

  /// Call AFTER the update succeeded with the post-update snapshot.
  void setAfterSnapshot(const QByteArray &after);
  void setAfterState(const QByteArray &after, const QString &afterName,
                     const QVariantMap &afterTextCfg);
  void setVolumeType(int type);

  void undo() override;
  void redo() override;
  int id() const override { return 12; }

private:
  int m_objectIndex;
  int m_volumeIndex;
  QString m_volumeName;
  QString m_afterVolumeName;
  int m_volumeType = 0;
  QByteArray m_before;
  QByteArray m_after;
  QVariantMap m_beforeTextCfg;
  QVariantMap m_afterTextCfg;
  bool m_firstRedoDone = false;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
};

class AddVolumeCommand : public QUndoCommand
{
public:
  AddVolumeCommand(int objectIndex, ProjectService *service, EditorViewModel *viewModel);
  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  int m_volumeIndex = -1;
  quint64 m_hostId = 0;
  quint64 m_volumeId = 0;
  std::shared_ptr<Slic3r::ModelVolume> m_detached;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
  /// QUndoStack::push() calls redo() once while the volume is already added.
  bool m_firstRedoDone = false;
};

// ── PlateCommand ────────────────────────────────────────────────────────────
namespace OWzx { class PlateContents; }

// Layout changes only store membership, transforms and per-plate settings.
// Geometry is held by the command only while absent from the live model.
class PlateCommand : public QUndoCommand
{
public:
  enum Action {
    AddPlate = 0,
    DeletePlate,
    MovePlate,
    ClonePlate,
    LockPlate,
    SetPrintable,
    ClearPlate
  };

  PlateCommand(Action action, ProjectService *service,
               EditorViewModel *viewModel, QUndoCommand *parent = nullptr);

  ~PlateCommand() override;
  bool clearPlate(int plateIndex);
  bool replaysPlateContentsOnly() const { return m_action == ClearPlate && m_viewModel; }

  /// Captures the AFTER snapshot. Call after the operation succeeded and
  /// before push() (two-phase construction, same as TransformCommand).
  void setAfterState();

  void undo() override;
  void redo() override;

private:
  void apply(bool undoing);
  Action m_action;
  int m_printIndex = -1;
  quint64 m_modelId = 0;
  std::unique_ptr<OWzx::PlateContents> m_contents;
  QByteArray m_before;
  QByteArray m_after;
  /// QUndoStack::push() invokes redo() once while the operation's result is
  /// already applied — skip that first call (Qt skip-first pattern, same as
  /// DeleteObjectsCommand / VolumeDeleteCommand).
  bool m_firstRedoDone = false;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
};

// ── PaintCommand ────────────────────────────────────────────────────────────
// v5.16 (UNDO-04): paint strokes enter the undo stack. Upstream truth: the
// painter gizmos commit each stroke through Plater::_take_snapshot(
// GizmoAction) (GLGizmoPainterBase). Qt6 equivalent: every paintAtFacet call
// pushes a command holding the FacetsAnnotation serialization (kind-specific
// supported/seam/mmu_segmentation facets) before and after the stroke;
// consecutive commands on the same (object, volume, kind) merge via
// mergeWith so one drag = one undo step (TransformCommand coalescing
// pattern). undo/redo also re-sync the PaintEngine's cached TriangleSelector
// so the overlay keeps rendering the restored state.
class PaintCommand : public QUndoCommand
{
public:
  /// `before` is captured before the stroke modifies the FacetsAnnotation;
  /// call setNewResult() with the post-stroke capture before push().
  /// textureSlot: the PaintKind::TextureDisplacement layer slot (0..7) the
  /// stroke targets; ignored (pass the default) by the other kinds. Commands
  /// on different slots never merge (each slot is its own annotation).
  PaintCommand(int objectIndex, int volumeIndex, int kind,
               const QByteArray &before, ProjectService *service,
               EditorViewModel *viewModel, int textureSlot = -1,
               QUndoCommand *parent = nullptr);

  void setNewResult(const QByteArray &after);

  void undo() override;
  void redo() override;
  int id() const override { return 8; }
  bool mergeWith(const QUndoCommand *other) override;

private:
  int m_objectIndex;
  int m_volumeIndex;
  int m_kind;  ///< 0=Support, 1=Seam, 2=Mmu, 3=FuzzySkin, 4=TextureDisplacement
  int m_textureSlot = -1;  ///< B5-A: layer slot for kind 4 (-1 = not a slot stroke)
  QByteArray m_before;
  QByteArray m_after;
  /// QUndoStack::push() invokes redo() once while the paint is already
  /// applied — skip that first call (Qt skip-first pattern).
  bool m_firstRedoDone = false;
  ProjectService *m_service;
  EditorViewModel *m_viewModel;
};

// ── MirrorCommand (P16.8) ──────────────────────────────────────────────────
/// Per-object mirror undo (upstream Plater::mirror -> Selection::mirror takes
/// a snapshot; GUI_Factories.cpp:1109-1125 menu). Stored separately from
/// TransformCommand so the gizmo drag coalescing (id 1) never touches the
/// mirror vector. undo restores the old mirror, redo re-applies the new one.
class MirrorCommand : public QUndoCommand
{
public:
  /// Captures the full instance matrix before/after the flip; push after the
  /// mirror was applied. A flip pivots on the bbox centre (moves the offset)
  /// and composes with rotation (mirror X + Y == 180 deg), so neither a mirror
  /// vector nor a position pair restores it -- the exact matrix does.
  MirrorCommand(int objectIndex,
                const std::array<double, 16> &oldMatrix, const std::array<double, 16> &newMatrix,
                ProjectService *service,
                QUndoCommand *parent = nullptr);
  void undo() override;
  void redo() override;
  int id() const override { return 13; }
private:
  int m_objectIndex;
  std::array<double, 16> m_oldMatrix;
  std::array<double, 16> m_newMatrix;
  ProjectService *m_service;
};

// ── SceneSnapshotCommand (P16.8) ───────────────────────────────────────────
/// Whole-scene structural undo for Assemble / Merge-to-single / Split to
/// objects / Split to parts. Upstream truth: those flows each take a
/// whole-model snapshot (Plater::TakeSnapshot "Assemble", GUI_ObjectList.cpp:
/// 2674; "Merge parts to an object", :2799; Plater::priv::split_object) because
/// object indices shift wholesale. Qt6 equivalent: capture the deep
/// plate-list snapshot (capturePlateListSnapshot(deep=true), the same
/// fidelity DeletePlate undo uses) before the operation and swap the two
/// snapshots on undo/redo.
class SceneSnapshotCommand : public QUndoCommand
{
public:
  /// Captures the BEFORE deep snapshot. Construct BEFORE the structural
  /// operation runs. \a text is the undo history label ("Assemble", ...).
  /// (The arrange worker path no longer uses this command: arrangement
  /// undo is the lightweight ArrangeUndoCommand; deferred byte-supply
  /// was removed with its last caller.)
  SceneSnapshotCommand(const QString &text, ProjectService *service,
                       QUndoCommand *parent = nullptr);

  /// Captures the AFTER snapshot. Call after the operation succeeded, before
  /// push() (two-phase construction, same as TransformCommand/PlateCommand).
  void setAfterState();

  void undo() override;
  void redo() override;

private:
  QByteArray m_before;
  QByteArray m_after;
  /// QUndoStack::push() invokes redo() once while the operation result is
  /// already applied — skip that first call (Qt skip-first pattern).
  bool m_firstRedoDone = false;
  ProjectService *m_service;
};

// ── PrintableCommand (P16.8 / P16.11) ──────────────────────────────────────
/// Per-object or per-instance printable undo. Upstream truth:
/// toggle_printable_state / set_printable take a snapshot
/// (GUI_ObjectList.cpp:5830, Selection.cpp:519). instanceIndex < 0 targets
/// every instance of the object (itObject branch), otherwise the single
/// itInstance row (GUI_ObjectList.cpp:5843-5846).
class PrintableCommand : public QUndoCommand
{
public:
  PrintableCommand(int objectIndex, int instanceIndex,
                   bool oldPrintable, bool newPrintable,
                   ProjectService *service,
                   QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  int m_instanceIndex;  ///< -1 = whole object (all instances)
  bool m_oldPrintable;
  bool m_newPrintable;
  ProjectService *m_service;
};

// ── ObjectSnapshotCommand (P16.8) ──────────────────────────────────────────
/// In-place single-object mesh/config replacement undo, used by unit
/// conversion (ModelObject::convert_units, GUI_ObjectList convert-unit menu)
/// and Reload from disk (Plater::reload_from_disk). Upstream takes a snapshot
/// before both (Plater::TakeSnapshot in convert_unit / reload paths). Qt6
/// equivalent: capture a single-object 3MF snapshot before, run the in-place
/// replacement, capture again, and swap by delete+restore-at-index.
class ObjectSnapshotCommand : public QUndoCommand
{
public:
  /// Captures the BEFORE snapshot. Construct BEFORE the replacement runs.
  ObjectSnapshotCommand(int objectIndex, const QString &text,
                        ProjectService *service,
                        QUndoCommand *parent = nullptr);

  /// Captures the AFTER snapshot. Call after the replacement succeeded,
  /// before push().
  void setAfterState();

  void undo() override;
  void redo() override;

private:
  struct Entry {
    QString name;
    bool printable = true;
    bool visible = true;
    int plateIndex = -1;
    QByteArray full3mf;
  };
  int m_objectIndex;
  Entry m_before;
  Entry m_after;
  bool m_hasAfter = false;
  /// QUndoStack::push() invokes redo() once while the replacement is already
  /// applied — skip that first call (Qt skip-first pattern).
  bool m_firstRedoDone = false;
  ProjectService *m_service;
};

// ── InstanceCountCommand (P16.8) ───────────────────────────────────────────
/// "Set number of instances" undo (upstream instances manipulations take a
/// snapshot via Plater::TakeSnapshot, GUI_ObjectList instance handlers).
/// undo restores the old count, redo re-applies the new count. Position
/// changes caused by the follow-up arrange ride along as sibling
/// TransformCommand entries inside the caller's macro.
class InstanceCountCommand : public QUndoCommand
{
public:
  InstanceCountCommand(int objectIndex, int oldCount, int newCount,
                       ProjectService *service,
                       QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  int m_oldCount;
  int m_newCount;
  ProjectService *m_service;
};

// ── BrimPointsCommand (AU-3) ────────────────────────────────────────────────
/// Painted brim-ear point list replacement (upstream snapshot around gizmo
/// edits). Stores before/after QVariantList forms ({x,y,z,r} object space)
/// and re-applies through ProjectService::setObjectBrimPoints. Callers
/// pre-apply then push (two-phase pattern); redo is idempotent.
class BrimPointsCommand : public QUndoCommand
{
public:
  BrimPointsCommand(int objectIndex, const QVariantList &before,
                    const QVariantList &after, ProjectService *service,
                    QUndoCommand *parent = nullptr);

  void undo() override;
  void redo() override;

private:
  int m_objectIndex;
  QVariantList m_before;
  QVariantList m_after;
  ProjectService *m_service;
};

// ── CadParametricUpdateCommand ──────────────────────────────────────────────
/// In-place mesh + parametric-record snapshot undo/redo for build123d PARAMS
/// updates. Preserves the object's Slic3r::ObjectID (stableId), plate
/// membership, and user transforms while rolling back both the STL mesh and
/// the CadParametricService record state.
class CadParametricUpdateCommand : public QUndoCommand
{
public:
  struct State {
    State(ProjectService &project, int index, const OWzx::CadParametricRecord &snapshot);
    std::shared_ptr<const Slic3r::TriangleMesh> mesh;
    SimplifyUndoState state;
    MultiVolumeUndoState multiVolumeState;
    bool isMultiVolume = false;
    std::shared_ptr<const OWzx::CadParametricRecord> record;
  };

  CadParametricUpdateCommand(State before, State after, EditorViewModel *viewModel,
                             OWzx::CadParametricService *cadService);

  void undo() override;
  void redo() override;

private:
  void applyState(const State &snapshot);

  State m_before;
  State m_after;
  bool m_firstRedoDone = false;
  QPointer<EditorViewModel> m_viewModel;
  QPointer<OWzx::CadParametricService> m_cadService;
  quint64 m_projectEpoch;
};
