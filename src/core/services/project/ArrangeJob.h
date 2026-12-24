#pragma once

// ArrangeJob: snapshot/compute/apply split for ProjectService arrangement
// (AU-1). prepareArrangeJob/prepareFillBedJob (GUI thread) extract copies of
// the arrange polygons plus a full-model signature; computeArrangeJob runs
// the expensive libslic3r nesting on those copies on a worker thread and
// honours a shared cancel flag through ArrangeParams::stopcondition;
// applyArrangeJob (GUI thread) re-verifies the signature against the live
// model and only then mutates instances, so a result computed over a model
// that changed (or was deleted from) in the meantime is discarded instead
// of committed stale.

#include <QString>
#include <QVector>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace Slic3r
{
class Model;
class ModelInstance;
}  // namespace Slic3r

#include <libslic3r/Arrange.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Point.hpp>

#include <QVector3D>

namespace OWzx {

class PartPlateList;

struct ArrangeItemId
{
  int objectIndex = -1; // dispatch-time index (hint/fallback)
  int instanceIndex = -1;
  // Stable object identity captured at dispatch. Resolution at apply
  // time goes through this ID (pin captures instance pointers; the Qt
  // analogue re-resolves by ObjectID), so an index shift caused by an
  // unrelated deletion can never misdirect a placement. 0 = legacy
  // index-only resolution (worker-internal temp-model maps).
  quint64 stableId = 0;
};

struct ArrangeSignatureVolume
{
  const void *mesh = nullptr; // shared mesh identity (no traversal)
  std::array<double, 16> matrix{};
  int type = 0;
  bool operator==(const ArrangeSignatureVolume &other) const
  {
    return mesh == other.mesh && matrix == other.matrix && type == other.type;
  }
};

// Exact arrange-dependency signature: stable object identity, full
// instance matrix (sub-mm moves and scale changes count), printability,
// plate assignment, and per-volume geometry identity (shared mesh handle
// + exact volume matrix + type). Captured for included instances only
// (movable + fixed obstacles of this run); unrelated edits elsewhere do
// not stale the result.
struct ArrangeSignatureEntry
{
  quint64 stableId = 0;
  int instanceIndex = -1;
  int plateIndex = 0;
  bool printable = true;
  std::array<double, 16> matrix{};
  QVector<ArrangeSignatureVolume> volumes;
  bool operator==(const ArrangeSignatureEntry &other) const
  {
    return stableId == other.stableId && instanceIndex == other.instanceIndex
        && plateIndex == other.plateIndex && printable == other.printable
        && matrix == other.matrix && volumes == other.volumes;
  }
};

// GUI-thread captured arrange inputs: shared immutable mesh handles plus
// value copies (matrices, configs, plate metadata). The worker builds a
// temporary model from these -- no deep mesh copies, no live-model reads.
struct ArrangeSourceVolume
{
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
  // Ready 3D convex hull shared from the source volume (patch 0025
  // ModelVolume::get_convex_hull_shared_ptr_if_ready); null while the
  // volume's hull is deferred or absent. The worker temp model shares it
  // by pointer -- capturing never triggers qhull.
  std::shared_ptr<const Slic3r::TriangleMesh> hull;
  Slic3r::ModelVolumeType type = Slic3r::ModelVolumeType::MODEL_PART;
  Slic3r::Transform3d volumeMatrix;
  Slic3r::ModelConfig config;
};

struct ArrangeSourceObject
{
  int objectIndex = -1;
  quint64 stableId = 0;
  std::string name;
  Slic3r::ModelConfig config;
  QVector<ArrangeSourceVolume> volumes;
  // Per-instance matrices in model order (parallel to instances).
  QVector<Slic3r::Transform3d> instanceMatrices;
  QVector<char> instancePrintable;
};

// Per-instance plate assignment captured on the GUI thread (values only).
struct ArrangeInstancePlateInfo
{
  int plateIndex = 0;
  bool locked = false;
  double gridOffX = 0.0;
  double gridOffY = 0.0;
};

// Worker-side temporary model from captured sources (ArrangeCompute.cpp).
// Declared here so the tests can lock the HULL-DEFER contract directly:
// temp volumes share the captured meshes and ready hulls (no copies, no
// synchronous qhull), and hull-less volumes defer instead.
Slic3r::Model buildTempArrangeModel(const QVector<ArrangeSourceObject> &sources);

// Value snapshot of one plate for the arrange snapshot stream (mirrors the
// capturePlateListSnapshot field layout exactly).
struct ArrangePlateMeta
{
  int printIndex = -1;
  std::optional<Slic3r::CustomGCode::Info> codes;
  bool present = false;
  QString name;
  bool locked = false;
  bool printable = true;
  int bedType = 0;
  int printSequence = 0;
  int spiralMode = 0;
  int firstLayerSeqChoice = 0;
  QList<int> firstLayerSeqOrder;
  int otherLayersSeqChoice = 0;
  struct SeqEntry { int beginLayer = 0; int endLayer = 0; QList<int> order;
    bool operator==(const SeqEntry &o) const { return beginLayer == o.beginLayer && endLayer == o.endLayer && order == o.order; } };
  QList<SeqEntry> otherEntries;
  QList<int> filamentMaps;
  int filamentMapMode = 0;
  QList<std::pair<int, int>> members;
  QList<std::pair<QString, QString>> configSerialized; // key -> serialize()
  bool operator==(const ArrangePlateMeta &o) const
  {
    return printIndex == o.printIndex && codes == o.codes
        && present == o.present && name == o.name && locked == o.locked
        && printable == o.printable && bedType == o.bedType
        && printSequence == o.printSequence && spiralMode == o.spiralMode
        && firstLayerSeqChoice == o.firstLayerSeqChoice
        && firstLayerSeqOrder == o.firstLayerSeqOrder
        && otherLayersSeqChoice == o.otherLayersSeqChoice
        && otherEntries == o.otherEntries && filamentMaps == o.filamentMaps
        && filamentMapMode == o.filamentMapMode && members == o.members
        && configSerialized == o.configSerialized;
  }
};

struct ArrangeSnapshotObjectMeta
{
  int index = -1;
  quint64 stableId = 0;
  QString name;
  QVector3D pos, rot, scl;
  bool printable = true;
  bool visible = true;
  int plateIndex = -1;
};

struct ArrangeSnapshotInput
{
  QList<ArrangePlateMeta> plates;
  int currentPlateIndex = 0;
  QStringList allObjectNames;
  QList<quint64> stableIds;
  QVector<ArrangeSnapshotObjectMeta> objects; // sorted plate-object union
};

struct ArrangeJob
{
  enum class Kind { Arrange, FillBed };

  Kind kind = Kind::Arrange;
  bool valid = false;
  // No usable bed polygon: the job packs against an InfiniteBed instead
  // (whole model, no plate grid) — still computed/applied through the
  // snapshot split so user-triggered runs never block the GUI thread. The
  // synchronous ProjectService wrapper uses the same job.
  bool legacySync = false;
  bool infiniteBed = false;
  // Single-object centering fast path: result already computed at prepare.
  bool centerSingle = false;
  double centerWorldX = 0.0;
  double centerWorldY = 0.0;
  double centerRotationZ = 0.0;
  ArrangeItemId centerItem;

  int onlyPlateIndex = -1;
  Slic3r::arrangement::ArrangeParams params;
  Slic3r::arrangement::ArrangePolygons input;  // movable items, virtualized to bed-0 frame
  Slic3r::arrangement::ArrangePolygons fixed;  // locked instances + exclude areas + wipe towers
  Slic3r::BoundingBox bedBb;
  // Parallel to `input` for Kind::Arrange (existing instances only, in
  // input order). For Kind::FillBed, parallel to the existing-instance
  // prefix of `input`; candidates carry no item id.
  QVector<ArrangeItemId> itemIds;

  bool hasBedShape = false;
  int plateWidthMm = 0;
  int plateDepthMm = 0;
  int plateCountBefore = 0;

  // Full-model signature captured at prepare (every instance offset/rotation
  // plus plate count/locks/size); re-verified at apply.
  QVector<ArrangeSignatureEntry> signature;
  int signaturePlateCount = 0;
  QVector<char> signaturePlateLocked;
  // Full object identity sequence at dispatch (all objects, in order):
  // any deletion/reorder anywhere stales the run, so dispatch-time
  // indices in itemIds/plate metas stay aligned at apply time.
  QVector<quint64> signatureObjectIds;
  // Per-extruder print-volume snapshot identity (preset change mid-run
  // must stale, like plate sizes): sanitized areas/heights at dispatch.
  std::vector<Slic3r::Pointfs> signatureExtruderAreas;
  std::vector<double> signatureExtruderHeights;
  // Shared printable_height (mm) for the arrange height gate (pin
  // check_unprintable); 0 disables the gate.
  double printableHeightMm = 0.0;
  quint64 fillObjectStableId = 0; // FillBed template identity
  int signaturePlateWidthMm = 0;
  int signaturePlateDepthMm = 0;
  QVector<QList<std::pair<int, int>>> signaturePlateMembers;

  // Captured mesh sources + plate metadata (GUI thread, values only);
  // the worker builds its temporary model from these.
  QVector<ArrangeSourceObject> sources;
  QVector<ArrangeInstancePlateInfo> instancePlateInfo; // parallel to all instances in model order
  ArrangeSnapshotInput snapshotInput;
  // Single-center preconditions captured at prepare (worker computes the
  // actual center from the shared meshes).
  bool centerPossible = false;

  // FillBed only.
  int fillObjectIndex = -1;
  int fillPlateIndex = 0;
  size_t existingCount = 0;
  double plateShiftX = 0.0;
  double plateShiftY = 0.0;
  // FillBed mode: false = upstream FillBedJob(true) (instances of the
  // template object), true = upstream FillBedJob(false) (new distinct
  // ModelObjects named "<name> <seq>", FillBedJob.cpp:208-217). The
  // packing is identical for both; only the apply step differs.
  bool fillWithObjects = false;
  // Prepare-time failure code mirroring the legacy fillBedWithInstances
  // return contract (-1 invalid input, 0 plate full/locked).
  int failCode = 0;
};

struct ArrangeOutcome
{
  bool computed = false;
  bool cancelled = false;
  // Nothing movable (all locked / off-plate / no existing fill items):
  // the caller treats this as the old prepare-time invalid job (silent
  // no-op for Arrange; fillBed failCode 0 for FillBed).
  bool nothingMovable = false;
  bool hasFillFailCode = false;
  int fillFailCode = -1;
  QString error;
  Slic3r::arrangement::ArrangePolygons packed;
};

enum class ArrangeApplyStatus { Applied, Partial, Failed, Stale, Cancelled };

struct ArrangeApplyResult
{
  ArrangeApplyStatus status = ArrangeApplyStatus::Failed;
  int addedCount = 0;  // FillBed only
  // FillBed with fillWithObjects: indices of the newly created objects, in
  // packed order (the undo carrier needs the exact added-object set).
  QList<int> addedObjectIndices;
};

// Runs the nesting core on the job's copies. Safe to call from a worker
// thread: touches only the job copies and the shared cancel flag.
ArrangeOutcome computeArrangeJob(const std::shared_ptr<ArrangeJob> &job,
                                 const std::shared_ptr<std::atomic_bool> &cancel,
                                 const std::function<void(int)> &progress = {});

// Arrange snapshot capture/serialization (ProjectSnapshotStore.cpp):
// captureArrangeSnapshotSource gathers value-state + shared mesh handles
// from the live model (GUI thread, cheap); serializeArrangeSnapshot writes
// the exact capturePlateListSnapshot stream layout from captured values
// plus per-object full-3MF payloads (worker-safe: no live model access).
// (captureArrangeSnapshotInput is a ProjectService method -- it reads the
// GL-facing transform mirrors; see ProjectService.h.)

// Signature capture/verification + identity resolution (ArrangeCompute.cpp).
QVector<ArrangeSignatureEntry> captureArrangeSignature(const Slic3r::Model &model,
                                                       const PartPlateList *plateList,
                                                       const ArrangeJob &job);
QVector<quint64> captureArrangeObjectSequence(const Slic3r::Model &model);
Slic3r::ModelObject *findObjectByStableId(Slic3r::Model &model, quint64 stableId);
bool arrangeSignatureMatches(const ArrangeJob &job, const Slic3r::Model &model,
                             const PartPlateList *plateList);
std::map<const Slic3r::ModelInstance *, ArrangeItemId> buildInstanceIdMap(
    const Slic3r::Model &model);
Slic3r::ModelInstance *resolveInstance(Slic3r::Model &model, const ArrangeItemId &id);
void fillArrangeSignatureMeta(ArrangeJob &job, const PartPlateList *plateList);

}  // namespace OWzx
