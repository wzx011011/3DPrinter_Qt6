#include "core/viewmodels/EditorViewModel.h"
#include "core/services/ProjectService.h"
#include "core/services/UndoCommands.h"
#include "core/services/UndoRedoManager.h"

#include <cmath>
#include <vector>

namespace {

struct AlignItem {
  int obj = -1;
  int inst = -1;
  QVariantMap box;
  QVector3D pos;
};

QString keyFor(int glIdx, bool minSide)
{
  const QString prefix = QString(minSide ? "min" : "max");
  return prefix + QStringLiteral("XYZ").at(glIdx);
}

double coordOf(const QVariantMap &box, const QString &mn, const QString &mx, int kind)
{
  return kind == 0 ? box.value(mn).toDouble()
         : kind == 2 ? box.value(mx).toDouble()
                     : (box.value(mn).toDouble() + box.value(mx).toDouble()) / 2;
}

QVector3D deltaFor(int glIdx, double off)
{
  return glIdx == 0 ? QVector3D(float(off), 0, 0)
         : glIdx == 1 ? QVector3D(0, float(off), 0)
                      : QVector3D(0, 0, float(off));
}

// Reference basis (pin reference_basis): first selected instance's
// rotation without scale, engine (slic3r) row-major 3x3.
std::array<double, 9> referenceBasis(ProjectService *svc, const std::vector<AlignItem> &items,
                                     bool objectCs)
{
  if (!objectCs || items.empty())
    return {1, 0, 0, 0, 1, 0, 0, 0, 1};
  return svc->instanceRotationBasis(items.front().obj, items.front().inst);
}

// toFrame (pin world_to_frame): transpose of the basis as a 4x4 row-major.
std::array<double, 16> toFrameOf(const std::array<double, 9> &basis)
{
  std::array<double, 16> out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      out[size_t(r * 4 + c)] = basis[size_t(r * 3 + c)];
  return out;
}

// Frame-space coord along engine axis a (0=X,1=Y,2=Z) mapped to GL keys:
// engine X->GL X, engine Y->GL depth (negated), engine Z->GL height.
double frameCoord(const QVariantMap &frameBox, int engineAxis, int kind)
{
  const QString mn = engineAxis == 0 ? QStringLiteral("minX") : engineAxis == 1 ? QStringLiteral("minZ") : QStringLiteral("minY");
  const QString mx = engineAxis == 0 ? QStringLiteral("maxX") : engineAxis == 1 ? QStringLiteral("maxZ") : QStringLiteral("maxY");
  const double a = frameBox.value(mn).toDouble();
  const double b = frameBox.value(mx).toDouble();
  return kind == 0 ? a : kind == 2 ? b : (a + b) / 2;
}

// World delta (GL) = basis * frameOffset along engine axis (pin basis * displacement).
QVector3D worldDeltaFromFrame(const std::array<double, 9> &basis, int engineAxis, double off)
{
  const double wx = basis[size_t(engineAxis * 3 + 0)] * off;
  const double wy = basis[size_t(engineAxis * 3 + 1)] * off;
  const double wz = basis[size_t(engineAxis * 3 + 2)] * off;
  return QVector3D(float(wx), float(wz), float(-wy));
}

// Apply + push one undo entry for instance-position moves.
bool applyInstanceMoves(EditorViewModel *self, ProjectService *svc, UndoRedoManager *undo,
                        const std::vector<AlignItem> &items, const std::vector<double> &offsets,
                        int glIdx, const std::vector<QVector3D> *worldDeltas = nullptr)
{
  QList<ArrangeUndoCommand::Entry> before, after;
  (void)self;
  for (size_t i = 0; i < items.size(); ++i)
  {
    if (std::abs(offsets[i]) <= 1e-6)
      continue;
    const auto &it = items[i];
    ArrangeUndoCommand::Entry b, a;
    b.objectIndex = it.obj; b.instanceIndex = it.inst;
    b.stableId = svc->undoObjectId(it.obj);
    b.matrix = svc->objectInstanceMatrixAt(it.obj, it.inst);
    const QVector3D np = it.pos + (worldDeltas ? (*worldDeltas)[i] : deltaFor(glIdx, offsets[i]));
    svc->setInstancePosition(it.obj, it.inst, np.x(), np.y(), np.z());
    a = b;
    a.matrix = svc->objectInstanceMatrixAt(it.obj, it.inst);
    before.append(b);
    after.append(a);
  }
  if (before.isEmpty())
    return true;
  // ArrangeUndoCommand derives target instance counts from the entry set;
  // include unchanged sibling instances (same matrix) so its count
  // adjustment never deletes unselected instances of touched objects.
  {
    QSet<int> touched;
    for (const auto &e : before) touched.insert(e.objectIndex);
    for (int oi : touched)
    {
      const int n = svc->objectInstanceCount(oi);
      for (int ii = 0; ii < n; ++ii)
      {
        bool present = false;
        for (const auto &e : before)
          if (e.objectIndex == oi && e.instanceIndex == ii) present = true;
        if (present)
          continue;
        ArrangeUndoCommand::Entry sib;
        sib.objectIndex = oi; sib.instanceIndex = ii;
        sib.stableId = svc->undoObjectId(oi);
        sib.matrix = svc->objectInstanceMatrixAt(oi, ii);
        before.append(sib);
        after.append(sib);
      }
    }
  }
  const auto snap = svc->captureArrangeSnapshotInput();
  auto *cmd = new ArrangeUndoCommand(before, snap.plates, snap.currentPlateIndex, svc, self);
  cmd->setAfter(after, snap.plates, snap.currentPlateIndex);
  if (undo)
    undo->push(cmd);
  else
    delete cmd;
  return true;
}

} // namespace

bool EditorViewModel::canAlignSelected(int kind, bool alignParent) const
{
  Q_UNUSED(kind);
  if (!projectService_) return false;
  if (m_selectedVolumeObjectSourceIndex >= 0 && !m_selectedVolumeIndices.isEmpty())
  {
    if (projectService_->objectIsCut(m_selectedVolumeObjectSourceIndex))
      return false;
    return alignParent || int(m_selectedVolumeIndices.size()) >= 2;
  }
  if (alignParent && selectedVolumeIndex() >= 0)
  {
    const int oi = selectedSourceObjectIndex();
    return oi >= 0 && !projectService_->objectIsCut(oi);
  }
  int count = 0;
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    for (const QString &k : m_selectedInstanceKeysSet)
    {
      const int oi = k.section(QLatin1Char(':'), 0, 0).toInt();
      if (projectService_->objectIsCut(oi)) return false;
      ++count;
    }
  }
  else
  {
    for (int oi : m_selectedSourceIndices)
    {
      if (projectService_->objectIsCut(oi)) return false;
      count += qMax(1, projectService_->objectInstanceCount(oi));
    }
  }
  return count >= (alignParent ? 1 : 2);
}

bool EditorViewModel::canDistributeSelected() const
{
  if (!projectService_) return false;
  if (m_selectedVolumeObjectSourceIndex >= 0 && !m_selectedVolumeIndices.isEmpty())
    return int(m_selectedVolumeIndices.size()) >= 3
        && !projectService_->objectIsCut(m_selectedVolumeObjectSourceIndex);
  int count = 0;
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    for (const QString &k : m_selectedInstanceKeysSet)
    {
      const int oi = k.section(QLatin1Char(':'), 0, 0).toInt();
      if (projectService_->objectIsCut(oi)) return false;
      ++count;
    }
  }
  else
  {
    for (int oi : m_selectedSourceIndices)
    {
      if (projectService_->objectIsCut(oi)) return false;
      count += qMax(1, projectService_->objectInstanceCount(oi));
    }
  }
  return count >= 3;
}

namespace {

// Parts-group align/distribute (pin is_parts_selection): selected volumes
// of one object/instance; parent = whole instance box. Frame math reuses
// the reference frame; volume moves go through inverse instance linear.
bool alignPartsGroup(EditorViewModel *self, ProjectService *svc, UndoRedoManager *undo,
                     int oi, int instIdx, const QSet<int> &vols, int axis, int kind, bool toParent,
                     int glIdx, const QString &mnKey, const QString &mxKey);
bool distributePartsGroup(EditorViewModel *self, ProjectService *svc, UndoRedoManager *undo,
                          int oi, int instIdx, const QSet<int> &vols, int axis, int glIdx);

} // namespace

bool EditorViewModel::alignSelected(int axis, int kind, bool alignParent)
{
  if (!projectService_ || axis < 0 || axis > 2 || kind < 0 || kind > 2) return false;
  const int glIdx = axis == 0 ? 0 : (axis == 1 ? 2 : 1);
  const QString mnKey = keyFor(glIdx, true);
  const QString mxKey = keyFor(glIdx, false);
  if (m_selectedVolumeObjectSourceIndex >= 0 && !m_selectedVolumeIndices.isEmpty()
      && int(m_selectedVolumeIndices.size()) >= 1)
  {
    const int oi = m_selectedVolumeObjectSourceIndex;
    const int instIdx = contextInstanceIndex() >= 0 ? contextInstanceIndex() : 0;
    return alignPartsGroup(this, projectService_, m_undoManager, oi, instIdx,
                           m_selectedVolumeIndices, axis, kind, alignParent, glIdx, mnKey, mxKey);
  }
  if (alignParent && selectedVolumeIndex() >= 0)
  {
    const int oi = selectedSourceObjectIndex();
    if (oi < 0 || projectService_->objectIsCut(oi)) return false;
    const int instIdx = contextInstanceIndex() >= 0 ? contextInstanceIndex() : 0;
    const int vi = selectedVolumeIndex();
    const bool parentCs = m_coordinatesType == 1;
    double off = 0;
    QVector3D worldDelta;
    if (parentCs)
    {
      AlignItem probe{oi, instIdx, {}, {}};
      const std::vector<AlignItem> probeItems{probe};
      const auto basisP = referenceBasis(projectService_, probeItems, true);
      const auto toFrameP = toFrameOf(basisP);
      const QVariantMap parentF = projectService_->instanceBoundingBoxInFrame(oi, instIdx, -1, toFrameP);
      const QVariantMap selF = projectService_->instanceBoundingBoxInFrame(oi, instIdx, vi, toFrameP);
      if (parentF.isEmpty() || selF.isEmpty()) return false;
      off = frameCoord(parentF, axis, kind) - frameCoord(selF, axis, kind);
      worldDelta = worldDeltaFromFrame(basisP, axis, off);
    }
    else
    {
      const QVariantMap parent = projectService_->instanceWorldBoundingBox(oi, instIdx, -1);
      const QVariantMap sel = projectService_->instanceWorldBoundingBox(oi, instIdx, vi);
      if (parent.isEmpty() || sel.isEmpty()) return false;
      off = coordOf(parent, mnKey, mxKey, kind) - coordOf(sel, mnKey, mxKey, kind);
      worldDelta = deltaFor(glIdx, off);
    }
    if (std::abs(off) <= 1e-6) return true;
    auto *vcmd = new VolumeTransformCommand(oi, vi, projectService_->volumePosition(oi, vi),
                                            projectService_->volumeRotation(oi, vi),
                                            projectService_->volumeScale(oi, vi), projectService_);
    // World delta -> volume local via inverse instance linear (pin translate on volume).
    QVector3D npLocal;
    {
      const auto im = projectService_->objectInstanceMatrixAt(oi, instIdx);
      Eigen::Matrix3d lin;
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
          lin(r, c) = im[size_t(r * 4 + c)];
      const Eigen::Vector3d wd(worldDelta.x(), -worldDelta.z(), worldDelta.y());
      const Eigen::Vector3d ld = lin.inverse() * wd;
      const QVector3D cur = projectService_->volumePosition(oi, vi);
      npLocal = cur + QVector3D(float(ld.x()), float(ld.z()), float(-ld.y()));
    }
    const QVector3D np = npLocal;
    if (!projectService_->setVolumePosition(oi, vi, np.x(), np.y(), np.z()))
    {
      delete vcmd;
      return false;
    }
    vcmd->setNewTransform(np, projectService_->volumeRotation(oi, vi), projectService_->volumeScale(oi, vi));
    if (m_undoManager) m_undoManager->push(vcmd); else delete vcmd;
    refreshMeshCacheAndFitHint();
    rebuildObjectEntriesFromService();
    for (int p : projectService_->platesForObjectInstances(oi))
      invalidateSliceResultsForPlate(p);
    emit stateChanged();
    return true;
  }
  std::vector<AlignItem> items;
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    for (const QString &k : m_selectedInstanceKeysSet)
    {
      const auto parts = k.split(QLatin1Char(':'));
      const int oi = parts.at(0).toInt();
      const int ii = parts.at(1).toInt();
      const QVariantMap box = projectService_->instanceWorldBoundingBox(oi, ii, -1);
      if (!box.isEmpty())
        items.push_back({oi, ii, box, projectService_->instancePosition(oi, ii)});
    }
  }
  else
  {
    const int ctxInst = contextInstanceIndex();
    for (int oi : m_selectedSourceIndices)
    {
      const int n = projectService_->objectInstanceCount(oi);
      for (int ii = 0; ii < qMax(1, n); ++ii)
      {
        if (alignParent && m_selectedSourceIndices.size() == 1 && ctxInst >= 0 && ii != ctxInst)
          continue;
        const QVariantMap box = projectService_->instanceWorldBoundingBox(oi, ii, -1);
        if (!box.isEmpty())
          items.push_back({oi, ii, box, projectService_->instancePosition(oi, ii)});
      }
    }
  }
  if (items.empty()) return false;
  {
    const int priObj = selectedSourceObjectIndex();
    const int priInst = m_primaryInstanceIndex >= 0 ? m_primaryInstanceIndex : contextInstanceIndex();
    for (size_t i = 0; i < items.size(); ++i)
    {
      if (items[i].obj == priObj && (priInst < 0 || items[i].inst == priInst))
      {
        if (i > 0) std::rotate(items.begin(), items.begin() + long(i), items.begin() + long(i) + 1);
        break;
      }
    }
  }
  if (axis == 2 && !alignParent)
    for (const auto &it : items)
      if (projectService_->objectAutoDrop(it.obj)) return false;
  std::vector<double> offsets(items.size(), 0.0);
  const bool objectCs = m_coordinatesType == 1 && !alignParent;
  const auto basis = referenceBasis(projectService_, items, objectCs);
  if (alignParent)
  {
    if (axis == 2) return false;
    const int plate = projectService_->plateIndexForObject(items.front().obj);
    if (plate < 0) return false;
    for (const auto &it : items)
      if (projectService_->plateIndexForObject(it.obj) != plate) return false;
    const QVariantMap pb = projectService_->plateWorldBoundingBox(plate);
    if (pb.isEmpty()) return false;
    const double lo = pb.value(mnKey).toDouble() + 0.1;
    const double hi = pb.value(mxKey).toDouble() - 0.1;
    const double target = kind == 0 ? lo : kind == 2 ? hi : (lo + hi) / 2;
    double glo = 1e30, ghi = -1e30;
    for (const auto &it : items) { glo = std::min(glo, it.box.value(mnKey).toDouble()); ghi = std::max(ghi, it.box.value(mxKey).toDouble()); }
    const double cur = kind == 0 ? glo : kind == 2 ? ghi : (glo + ghi) / 2;
    const double off = target - cur;
    if (std::abs(off) <= 1e-6) return true;
    for (double &o : offsets) o = off;
  }
  else
  {
  std::vector<QVariantMap> frameBoxes;
  frameBoxes.reserve(items.size());
  for (const auto &it : items)
    frameBoxes.push_back(objectCs ? projectService_->instanceBoundingBoxInFrame(it.obj, it.inst, -1, toFrameOf(basis)) : it.box);
    if (int(items.size()) < 2) return false;
    double target = 0;
    if (kind == 1)
    {
      double lo = 1e30, hi = -1e30;
      for (const auto &it : items) { lo = std::min(lo, frameCoord(frameBoxes[size_t(&it - &items[0])], axis, 0)); hi = std::max(hi, frameCoord(frameBoxes[size_t(&it - &items[0])], axis, 2)); }
      target = (lo + hi) / 2;
    }
    else
    {
      target = frameCoord(frameBoxes[0], axis, kind);
      for (const auto &it : items)
      {
        const double c = frameCoord(frameBoxes[size_t(&it - &items[0])], axis, kind);
        target = kind == 0 ? std::min(target, c) : std::max(target, c);
      }
    }
    for (size_t i = 0; i < items.size(); ++i)
      offsets[i] = target - frameCoord(frameBoxes[i], axis, kind);
  }
  std::vector<QVector3D> worldDeltas;
  worldDeltas.reserve(items.size());
  const int engineAxis = axis;
  for (double o : offsets)
    worldDeltas.push_back(objectCs ? worldDeltaFromFrame(basis, engineAxis, o) : deltaFor(glIdx, o));
  if (!applyInstanceMoves(this, projectService_, m_undoManager, items, offsets, glIdx, &worldDeltas))
    return false;
  refreshMeshCacheAndFitHint();
  rebuildObjectEntriesFromService();
  for (const auto &it : items)
    for (int p : projectService_->platesForObjectInstances(it.obj))
      invalidateSliceResultsForPlate(p);
  emit stateChanged();
  return true;
}

bool EditorViewModel::distributeSelected(int axis)
{
  if (!projectService_ || axis < 0 || axis > 2) return false;
  if (m_selectedVolumeObjectSourceIndex >= 0 && int(m_selectedVolumeIndices.size()) >= 3)
  {
    const int glIdxP = axis == 0 ? 0 : (axis == 1 ? 2 : 1);
    const int instIdxP = contextInstanceIndex() >= 0 ? contextInstanceIndex() : 0;
    return distributePartsGroup(this, projectService_, m_undoManager, m_selectedVolumeObjectSourceIndex,
                                instIdxP, m_selectedVolumeIndices, axis, glIdxP);
  }
  const int glIdx = axis == 0 ? 0 : (axis == 1 ? 2 : 1);
  const QString mnKey = keyFor(glIdx, true);
  const QString mxKey = keyFor(glIdx, false);
  struct Item { int obj; int inst; double center; double mn; double mx; QVector3D pos; };
  std::vector<Item> items;
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    for (const QString &k : m_selectedInstanceKeysSet)
    {
      const auto parts = k.split(QLatin1Char(':'));
      const int oi = parts.at(0).toInt();
      const int ii = parts.at(1).toInt();
      const QVariantMap box = projectService_->instanceWorldBoundingBox(oi, ii, -1);
      if (!box.isEmpty())
        items.push_back({oi, ii, (box.value(mnKey).toDouble() + box.value(mxKey).toDouble()) / 2,
                         box.value(mnKey).toDouble(), box.value(mxKey).toDouble(),
                         projectService_->instancePosition(oi, ii)});
    }
  }
  else for (int oi : m_selectedSourceIndices)
  {
    const int n = projectService_->objectInstanceCount(oi);
    for (int ii = 0; ii < qMax(1, n); ++ii)
    {
      const QVariantMap box = projectService_->instanceWorldBoundingBox(oi, ii, -1);
      if (!box.isEmpty())
        items.push_back({oi, ii, (box.value(mnKey).toDouble() + box.value(mxKey).toDouble()) / 2,
                         box.value(mnKey).toDouble(), box.value(mxKey).toDouble(),
                         projectService_->instancePosition(oi, ii)});
    }
  }
  if (items.size() < 3) return false;
  {
    const int priObj = 0;
    const int priInst = m_primaryInstanceIndex >= 0 ? m_primaryInstanceIndex : contextInstanceIndex();
    for (size_t i = 0; i < items.size(); ++i)
    {
      if (items[i].obj == priObj && (priInst < 0 || items[i].inst == priInst))
      {
        if (i > 0) std::rotate(items.begin(), items.begin() + long(i), items.begin() + long(i) + 1);
        break;
      }
    }
  }
  if (axis == 2)
    for (const auto &it : items)
      if (projectService_->objectAutoDrop(it.obj)) return false;
  const bool objectCsD = m_coordinatesType == 1;
  std::array<double, 9> basisD{1, 0, 0, 0, 1, 0, 0, 0, 1};
  if (objectCsD)
  {
    std::vector<AlignItem> probe;
    for (const auto &it : items) probe.push_back({it.obj, it.inst, {}, it.pos});
    basisD = referenceBasis(projectService_, probe, true);
    const auto toFrameD = toFrameOf(basisD);
    for (auto &it : items)
    {
      const QVariantMap fb = projectService_->instanceBoundingBoxInFrame(it.obj, it.inst, -1, toFrameD);
      it.center = frameCoord(fb, axis, 1);
      it.mn = frameCoord(fb, axis, 0);
      it.mx = frameCoord(fb, axis, 2);
    }
  }
  std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.center < b.center; });
  double lo = 1e30, hi = -1e30;
  for (const auto &it : items) { lo = std::min(lo, it.mn); hi = std::max(hi, it.mx); }
  const double minCenter = lo + (items.front().mx - items.front().mn) / 2;
  const double maxCenter = hi - (items.back().mx - items.back().mn) / 2;
  const double interval = (maxCenter - minCenter) / double(items.size() - 1);
  std::vector<AlignItem> moveItems;
  std::vector<double> offsets;
  for (size_t i = 0; i < items.size(); ++i)
  {
    double off = 0;
    if (i > 0 && i + 1 < items.size())
      off = (minCenter + double(i) * interval) - items[i].center;
    moveItems.push_back({items[i].obj, items[i].inst, {}, items[i].pos});
    offsets.push_back(off);
  }
  std::vector<QVector3D> worldDeltasD;
  if (objectCsD)
    for (double o : offsets) worldDeltasD.push_back(worldDeltaFromFrame(basisD, axis, o));
  if (!applyInstanceMoves(this, projectService_, m_undoManager, moveItems, offsets, glIdx,
                          objectCsD ? &worldDeltasD : nullptr))
    return false;
  refreshMeshCacheAndFitHint();
  rebuildObjectEntriesFromService();
  for (const auto &it : items)
    for (int p : projectService_->platesForObjectInstances(it.obj))
      invalidateSliceResultsForPlate(p);
  emit stateChanged();
  return true;
}

namespace {

QVector3D volumeLocalDelta(ProjectService *svc, int oi, int instIdx, const QVector3D &worldDeltaGl)
{
  const auto im = svc->objectInstanceMatrixAt(oi, instIdx);
  Eigen::Matrix3d lin;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      lin(r, c) = im[size_t(r * 4 + c)];
  const Eigen::Vector3d wd(worldDeltaGl.x(), -worldDeltaGl.z(), worldDeltaGl.y());
  const Eigen::Vector3d ld = lin.inverse() * wd;
  return QVector3D(float(ld.x()), float(ld.z()), float(-ld.y()));
}

bool alignPartsGroup(EditorViewModel *self, ProjectService *svc, UndoRedoManager *undo,
                     int oi, int instIdx, const QSet<int> &vols, int axis, int kind, bool toParent,
                     int glIdx, const QString &mnKey, const QString &mxKey)
{
  Q_UNUSED(self);
  if (svc->objectIsCut(oi))
    return false;
  AlignItem probe{oi, instIdx, {}, {}};
  const std::vector<AlignItem> probes{probe};
  const bool objectCs = self->coordinatesType() == 1;
  const auto basis = referenceBasis(svc, probes, objectCs && !toParent ? false : objectCs);
  const auto toFrame = toFrameOf(basis);
  auto boxFor = [&](int vol) {
    return objectCs ? svc->instanceBoundingBoxInFrame(oi, instIdx, vol, toFrame)
                    : svc->instanceWorldBoundingBox(oi, instIdx, vol);
  };
  const QVariantMap parentBox = boxFor(-1);
  double glo = 1e30, ghi = -1e30;
  std::vector<std::pair<int, QVariantMap>> selBoxes;
  for (int vi : vols)
  {
    const QVariantMap b = boxFor(vi);
    if (b.isEmpty())
      return false;
    selBoxes.push_back({vi, b});
    glo = std::min(glo, b.value(mnKey).toDouble());
    ghi = std::max(ghi, b.value(mxKey).toDouble());
  }
  double target = 0;
  if (toParent)
    target = frameCoord(parentBox, axis, kind);
  else if (kind == 0)
    target = glo;
  else if (kind == 2)
    target = ghi;
  else
    target = (glo + ghi) / 2;
  struct Move { int vi; QVector3D oldPos; QVector3D newPos; };
  std::vector<Move> moves;
  const double groupCur = kind == 0 ? glo : kind == 2 ? ghi : (glo + ghi) / 2;
  const double groupOff = toParent ? (target - groupCur) : 0.0;
  for (const auto &[vi, b] : selBoxes)
  {
    const double cur = frameCoord(b, axis, kind);
    const double off = toParent ? groupOff : (target - cur);
    if (std::abs(off) <= 1e-6)
      continue;
    const QVector3D wd = objectCs ? worldDeltaFromFrame(basis, axis, off) : deltaFor(glIdx, off);
    const QVector3D ld = volumeLocalDelta(svc, oi, instIdx, wd);
    moves.push_back({vi, svc->volumePosition(oi, vi), svc->volumePosition(oi, vi) + ld});
  }
  if (moves.empty())
    return true;
  // Single undo entry via macro of per-volume commands is avoided: use one
  // VolumeTransformCommand per move inside a macro? Existing pattern: push
  // first, rest as siblings is not single-step. Use QUndoStack macro via
  // UndoRedoManager when available.
  bool first = true;
  if (undo)
    undo->beginMacro(QStringLiteral("Align Parts"));
  for (const auto &mv : moves)
  {
    auto *vcmd = new VolumeTransformCommand(oi, mv.vi, mv.oldPos, svc->volumeRotation(oi, mv.vi),
                                            svc->volumeScale(oi, mv.vi), svc);
    if (!svc->setVolumePosition(oi, mv.vi, mv.newPos.x(), mv.newPos.y(), mv.newPos.z()))
    {
      delete vcmd;
      continue;
    }
    vcmd->setNewTransform(mv.newPos, svc->volumeRotation(oi, mv.vi), svc->volumeScale(oi, mv.vi));
    if (undo)
      undo->push(vcmd);
    else
      delete vcmd;
    first = false;
  }
  (void)first;
  if (undo)
    undo->endMacro();
  return true;
}

bool distributePartsGroup(EditorViewModel *self, ProjectService *svc, UndoRedoManager *undo,
                          int oi, int instIdx, const QSet<int> &vols, int axis, int glIdx)
{
  Q_UNUSED(self);
  if (svc->objectIsCut(oi) || int(vols.size()) < 3)
    return false;
  if (axis == 2 && svc->objectAutoDrop(oi))
    return false;
  AlignItem probe{oi, instIdx, {}, {}};
  const std::vector<AlignItem> probes{probe};
  const bool objectCs = self->coordinatesType() == 1;
  const auto basis = referenceBasis(svc, probes, objectCs);
  const auto toFrame = toFrameOf(basis);
  struct Entry { int vi; double center; double mn; double mx; };
  std::vector<Entry> entries;
  double lo = 1e30, hi = -1e30;
  for (int vi : vols)
  {
    const QVariantMap b = objectCs ? svc->instanceBoundingBoxInFrame(oi, instIdx, vi, toFrame)
                                   : svc->instanceWorldBoundingBox(oi, instIdx, vi);
    if (b.isEmpty())
      return false;
    const double mn = frameCoord(b, axis, 0);
    const double mx = frameCoord(b, axis, 2);
    entries.push_back({vi, (mn + mx) / 2, mn, mx});
    lo = std::min(lo, mn);
    hi = std::max(hi, mx);
  }
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.center < b.center; });
  const double minCenter = lo + (entries.front().mx - entries.front().mn) / 2;
  const double maxCenter = hi - (entries.back().mx - entries.back().mn) / 2;
  const double interval = (maxCenter - minCenter) / double(entries.size() - 1);
  if (undo)
    undo->beginMacro(QStringLiteral("Distribute Parts"));
  for (size_t i = 1; i + 1 < entries.size(); ++i)
  {
    const double off = (minCenter + double(i) * interval) - entries[i].center;
    if (std::abs(off) <= 1e-6)
      continue;
    const int vi = entries[i].vi;
    auto *vcmd = new VolumeTransformCommand(oi, vi, svc->volumePosition(oi, vi), svc->volumeRotation(oi, vi),
                                            svc->volumeScale(oi, vi), svc);
    const QVector3D wd = objectCs ? worldDeltaFromFrame(basis, axis, off) : deltaFor(glIdx, off);
    const QVector3D ld = volumeLocalDelta(svc, oi, instIdx, wd);
    const QVector3D np = svc->volumePosition(oi, vi) + ld;
    if (!svc->setVolumePosition(oi, vi, np.x(), np.y(), np.z()))
    {
      delete vcmd;
      continue;
    }
    vcmd->setNewTransform(np, svc->volumeRotation(oi, vi), svc->volumeScale(oi, vi));
    if (undo)
      undo->push(vcmd);
    else
      delete vcmd;
  }
  if (undo)
    undo->endMacro();
  return true;
}

} // namespace
