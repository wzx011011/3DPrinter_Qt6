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
#include <map>
#include <memory>

namespace Slic3r
{
class Model;
class ModelInstance;
}  // namespace Slic3r

#include <libslic3r/Arrange.hpp>
#include <libslic3r/Point.hpp>

namespace OWzx {

class PartPlateList;

struct ArrangeItemId
{
  int objectIndex = -1;
  int instanceIndex = -1;
};

struct ArrangeSignatureEntry
{
  int objectIndex = -1;
  int instanceIndex = -1;
  long long offsetX = 0;
  long long offsetY = 0;
  double rotationZ = 0.0;
  bool operator==(const ArrangeSignatureEntry &other) const
  {
    return objectIndex == other.objectIndex && instanceIndex == other.instanceIndex
        && offsetX == other.offsetX && offsetY == other.offsetY
        && rotationZ == other.rotationZ;
  }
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
  int signaturePlateWidthMm = 0;
  int signaturePlateDepthMm = 0;

  // FillBed only.
  int fillObjectIndex = -1;
  int fillPlateIndex = 0;
  size_t existingCount = 0;
  double plateShiftX = 0.0;
  double plateShiftY = 0.0;
  // Prepare-time failure code mirroring the legacy fillBedWithInstances
  // return contract (-1 invalid input, 0 plate full/locked).
  int failCode = 0;
};

struct ArrangeOutcome
{
  bool computed = false;
  bool cancelled = false;
  QString error;
  Slic3r::arrangement::ArrangePolygons packed;
};

enum class ArrangeApplyStatus { Applied, Partial, Failed, Stale, Cancelled };

struct ArrangeApplyResult
{
  ArrangeApplyStatus status = ArrangeApplyStatus::Failed;
  int addedCount = 0;  // FillBed only
};

// Runs the nesting core on the job's copies. Safe to call from a worker
// thread: touches only the job copies and the shared cancel flag.
ArrangeOutcome computeArrangeJob(const std::shared_ptr<ArrangeJob> &job,
                                 const std::shared_ptr<std::atomic_bool> &cancel);

// Signature capture/verification + identity resolution (ArrangeCompute.cpp).
QVector<ArrangeSignatureEntry> captureArrangeSignature(const Slic3r::Model &model);
bool arrangeSignatureMatches(const ArrangeJob &job, const Slic3r::Model &model,
                             const PartPlateList *plateList);
std::map<const Slic3r::ModelInstance *, ArrangeItemId> buildInstanceIdMap(
    const Slic3r::Model &model);
Slic3r::ModelInstance *resolveInstance(Slic3r::Model &model, const ArrangeItemId &id);
void fillArrangeSignatureMeta(ArrangeJob &job, const PartPlateList *plateList);

}  // namespace OWzx
