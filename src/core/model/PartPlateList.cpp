// PartPlateList implementation.
// Source truth: third_party/OrcaSlicer/src/slic3r/GUI/PartPlate.hpp:559-937 (PartPlateList),
// PartPlate.cpp:4407 (create_plate), :4554 (delete_plate).

#include "PartPlateList.h"
#include "core/services/project/MeshBounds.h"

#include <libslic3r/PrintConfig.hpp> // get_shared_poly

#include <limits>
#include <QSet>  // for distinct-object collapse in objectIndicesOnPlate

namespace OWzx {

// Q8(5): the 1/5 plate-gap constant moved to PartPlateGridLayout
// (PartPlateList.h) so the model grid and the renderer grid share ONE copy;
// the file-private LOGICAL_PART_PLATE_GAP duplicate is gone.

PartPlateList::PartPlateList() {
  // Upstream starts with a single default plate; Qt6 preserves the same invariant
  // (a project always has >= 1 plate). createPlate handles index assignment.
  createPlate();
  m_current_plate = 0;
}

PartPlate* PartPlateList::plate(int index) {
  if (index < 0 || index >= plateCount()) return nullptr;
  return m_plate_list[index].get();
}

const PartPlate* PartPlateList::plate(int index) const {
  if (index < 0 || index >= plateCount()) return nullptr;
  return m_plate_list[index].get();
}

void PartPlateList::setCurrentPlateIndex(int index) {
  if (index < 0 || index >= plateCount()) return;
  m_current_plate = index;
  if (m_model) m_model->curr_plate_index = index;
}

PartPlate* PartPlateList::createPlate(bool moveInstances) {
  // Upstream create_plate guards against exceeding MAX_PLATE_COUNT.
  if (plateCount() >= kMaxPlateCount) return nullptr;
  if (m_model)
    m_model->plates_custom_gcodes.erase(plateCount());
  const auto dock = moveInstances ? parkedInstances() : PartPlate{};
  const int oldCols = m_plate_cols;
  auto p = std::make_unique<PartPlate>(plateCount());
  p->setPrintIndex(m_next_print_index++);
  PartPlate* raw = p.get();
  m_plate_list.push_back(std::move(p));
  // Keep grid geometry consistent with the new count (Phase 29 D-29-4).
  updatePlateCols();
  updatePlateOrigins(moveInstances && oldCols != m_plate_cols);
  if (!dock.empty()) translateMembers(dock, dockOrigin());
  return raw;
}

void PartPlateList::setPrintVolumeSnapshot(std::vector<Slic3r::Vec2d> bedShape,
                                           double printableHeight,
                                           std::vector<Slic3r::Pointfs> extruderAreas,
                                           std::vector<double> extruderHeights)
{
  m_printable_area_points = std::move(bedShape);
  m_printable_height = printableHeight > 0.0 && std::isfinite(printableHeight) ? printableHeight : 0.0;
  // Drop degenerate groups (< 3 points cannot bound a volume; pin asserts
  // and clears everything -- we keep the usable remainder instead).
  std::vector<Slic3r::Pointfs> areas;
  areas.reserve(extruderAreas.size());
  for (auto &group : extruderAreas)
    if (group.size() >= 3)
      areas.push_back(std::move(group));
  m_extruder_areas = std::move(areas);
  m_extruder_heights.clear();
  m_extruder_heights.reserve(m_extruder_areas.size());
  for (size_t i = 0; i < m_extruder_areas.size(); ++i)
  {
    const double h = i < extruderHeights.size() ? extruderHeights[i] : 0.0;
    m_extruder_heights.push_back(
        (std::isfinite(h) && h > 0.0) ? h : m_printable_height);
  }
  if (m_printable_area_points.size() >= 3)
    m_build_volume = Slic3r::BuildVolume(m_printable_area_points, m_printable_height,
                                         m_extruder_areas, m_extruder_heights);
  else
    m_build_volume = Slic3r::BuildVolume();
}

Slic3r::Polygon PartPlateList::sharedPrintablePolygon() const
{
  if (m_extruder_areas.empty())
    return {};
  // Pin semantics exactly (libslic3r::get_shared_poly, v2.5.3): sequential
  // intersection of the extruder areas; degenerate (<3 point) areas mean
  // "this extruder reaches the whole bed" and are skipped, and with no
  // limiting area at all the pin returns the bed shape instead of an empty
  // polygon. An empty intersection (disjoint areas) still yields an empty
  // polygon -- callers fall back to the bed shape either way.
  Slic3r::Polygon shared = Slic3r::get_shared_poly(m_extruder_areas, m_printable_area_points);
  if (shared.points.empty() || shared.area() <= 0)
    return {};
  return shared;
}

bool PartPlateList::deletePlate(int index) {
  if (plateCount() <= 1) return false;  // upstream invariant: keep >= 1 plate
  if (index < 0 || index >= plateCount()) return false;

  const auto previous = printOrder();
  const auto dock = parkedInstances();
  auto removed = std::move(m_plate_list[index]);
  m_plate_list.erase(m_plate_list.begin() + index);
  remapCustomGcodes(previous);
  reindex();
  // MP6 (dev plan 多盘 2026-10-20): upstream delete_plate current-plate rule
  // (PartPlate.cpp:4888-4900) -- the deleted plate's successor must not
  // silently inherit "current": current > index shifts down with the list,
  // current == index falls back to the predecessor (plate 0 keeps 0).
  if (m_current_plate > index)
    --m_current_plate;
  else if (m_current_plate == index && index > 0)
    m_current_plate = index - 1;
  if (m_current_plate >= plateCount()) {
    m_current_plate = plateCount() - 1;
  }
  // Keep grid geometry consistent with the new count (Phase 29 D-29-4).
  updatePlateCols();
  updatePlateOrigins(true);
  translateMembers(*removed, dockOrigin());
  translateMembers(dock, dockOrigin());
  if (m_model) m_model->curr_plate_index = m_current_plate;
  return true;
}

bool PartPlateList::renamePlate(int index, const std::string& name) {
  PartPlate* p = plate(index);
  if (!p) return false;
  p->setName(name);
  return true;
}

void PartPlateList::setPlateLocked(int index, bool locked) {
  PartPlate* p = plate(index);
  if (p) p->setLocked(locked);
}

bool PartPlateList::movePlate(int oldIndex, int newIndex) {
  // Geometry recompute via updatePlateCols() + updatePlateOrigins()
  // (Phase 29 D-29-14, closes Phase 17 D-07 deferral).
  if (oldIndex < 0 || oldIndex >= plateCount()) return false;
  if (newIndex < 0 || newIndex >= plateCount()) return false;
  if (oldIndex == newIndex) return false;

  const auto previous = printOrder();
  // Extract the plate, shift the in-between elements, reinsert at newIndex.
  std::unique_ptr<PartPlate> moved = std::move(m_plate_list[oldIndex]);
  if (oldIndex < newIndex) {
    for (int i = oldIndex; i < newIndex; ++i)
      m_plate_list[i] = std::move(m_plate_list[i + 1]);
  } else {
    for (int i = oldIndex; i > newIndex; --i)
      m_plate_list[i] = std::move(m_plate_list[i - 1]);
  }
  m_plate_list[newIndex] = std::move(moved);
  reindex();
  // Recompute grid geometry for the new plate order (Phase 29 D-29-14).
  updatePlateCols();
  updatePlateOrigins(true);
  remapCustomGcodes(previous);

  // Track the current plate through the shift.
  if (m_current_plate == oldIndex) {
    m_current_plate = newIndex;
  } else if (oldIndex < newIndex) {
    // shift was [old+1..new] -> [old..new-1]; current in (old, new] decrements
    if (m_current_plate > oldIndex && m_current_plate <= newIndex)
      --m_current_plate;
  } else {  // oldIndex > newIndex
    // shift was [new..old-1] -> [new+1..old]; current in [new, old) increments
    if (m_current_plate >= newIndex && m_current_plate < oldIndex)
      ++m_current_plate;
  }
  if (m_model) m_model->curr_plate_index = m_current_plate;
  return true;
}

void PartPlateList::setPlatePrintable(int index, bool printable) {
  PartPlate* p = plate(index);
  if (p) p->setPrintable(printable);
}

int PartPlateList::plateIndexForObject(int objIdx) const {
  for (int i = 0; i < plateCount(); ++i) {
    if (m_plate_list[i]->hasObject(objIdx)) return i;
  }
  return -1;
}

int PartPlateList::findInstance(int objectIndex, int instanceIndex) const {
  for (int i = 0; i < plateCount(); ++i) {
    if (m_plate_list[i]->containsInstance(objectIndex, instanceIndex))
      return i;
  }
  return -1;
}

int PartPlateList::findInstanceBelongs(int objectIndex, int instanceIndex) const {
  for (int i = 0; i < plateCount(); ++i) {
    if (m_plate_list[i]->containsInstanceTotally(objectIndex, instanceIndex))
      return i;
  }
  return -1;
}

// -- Print-volume geometry (upstream PartPlateList overloads) ----------------

int PartPlateList::findInstance(const Slic3r::BoundingBoxf3& boundingBox) const {
  // PartPlate.cpp:4131-4149: first plate whose print volume intersects.
  for (int i = 0; i < plateCount(); ++i) {
    if (m_plate_list[i]->intersects(boundingBox)) return i;
  }
  return -1;
}

PartPlateList::InstanceHit PartPlateList::findInstanceAt(
    const Slic3r::Vec3d& point) const {
  // Upstream find_instance loop structure (PartPlate.cpp:4110-4129: first hit
  // wins). The unprintable shared plate is excluded: upstream keeps it out of
  // m_plate_list (PartPlate.hpp:541), so find_instance can never return it;
  // the printable flag reproduces that filter (see header).
  if (!m_instance_bounds_fn) return {};
  for (int i = 0; i < plateCount(); ++i) {
    const PartPlate* p = m_plate_list[i].get();
    if (!p || !p->isPrintable()) continue;
    const std::pair<int, int> key = p->findInstance(point, m_instance_bounds_fn);
    if (key.first >= 0) return {i, key.first, key.second};
  }
  return {};
}

bool PartPlateList::contains(const Slic3r::BoundingBoxf3& boundingBox) const {
  // PartPlate.cpp:3956-3964 (the upstream loop never breaks; same boolean).
  bool result = false;
  for (const auto& plate : m_plate_list) {
    if (plate && plate->contains(boundingBox)) result = true;
  }
  return result;
}

bool PartPlateList::intersects(const Slic3r::BoundingBoxf3& boundingBox) const {
  // PartPlate.cpp:3948-3954.
  bool result = false;
  for (const auto& plate : m_plate_list) {
    if (plate && plate->intersects(boundingBox)) result = true;
  }
  return result;
}

bool PartPlateList::isAllPlatesReadyForSlice() const {
  for (const auto& plate : m_plate_list) {
    if (plate && plate->canSlice())
      return true;
  }
  return false;
}

// -- All-plates print/export readiness aggregates (B3) ----------------------
// Loop structure mirrors upstream PartPlate.cpp:4989-5044 exactly.

bool PartPlateList::isAllSliceResultsValid() const {
  for (const auto& plate : m_plate_list) {
    if (plate && !plate->sliceResultValid())
      return false;
  }
  return true;
}

bool PartPlateList::isAllSliceResultsReadyForPrint() const {
  bool res = false;
  for (const auto& plate : m_plate_list) {
    if (!plate) continue;
    if (!plate->empty()) {
      if (plate->isAllInstancesUnprintable())
        continue;  // skipped plates impose no mandatory check
      if (!plate->isSliceResultReadyForPrint())
        return false;  // mandatory: a loaded printable plate must be sliced
    }
    if (plate->isSliceResultReadyForPrint())
      res = true;  // at least one ready plate required
  }
  return res;
}

bool PartPlateList::isAllSliceResultReadyForExport() const {
  bool res = false;
  for (const auto& plate : m_plate_list) {
    if (!plate) continue;
    if (!plate->empty()) {
      if (plate->isAllInstancesUnprintable())
        continue;  // skipped plates impose no mandatory check
      if (!plate->isSliceResultReadyForPrint())
        return false;  // mandatory: a loaded printable plate must be sliced
    }
    if (plate->isSliceResultReadyForPrint()) {
      // Export-only extra (PartPlate.cpp:5035-5039): a ready plate whose
      // printable instances all stick out of the bed blocks file export.
      if (!plate->hasPrintableInstances())
        return false;
      res = true;
    }
  }
  return res;
}

QList<int> PartPlateList::objectIndicesOnPlate(int plateIndex) const {
  QList<int> result;
  const PartPlate* p = plate(plateIndex);
  if (!p) return result;
  // Collapse instance pairs to distinct object indices, preserving first-seen order.
  QSet<int> seen;
  for (const auto& pair : p->objToInstanceSet()) {
    if (!seen.contains(pair.first)) {
      seen.insert(pair.first);
      result.append(pair.first);
    }
  }
  return result;
}

void PartPlateList::swapLayout(PartPlateList &other) {
  m_plate_list.swap(other.m_plate_list);
  std::swap(m_current_plate, other.m_current_plate);
  // Swapping a document back must not rewind the allocator on a redo branch.
  m_next_print_index = other.m_next_print_index =
      std::max(m_next_print_index, other.m_next_print_index);
  updatePlateCols();
  updatePlateOrigins();
}

void PartPlateList::resetForProject() {
  // A project owns plates, memberships and slice results. The printer
  // snapshot is driven independently by ConfigViewModel, which will not
  // resend unchanged values on every load.
  m_plate_list.clear();
  m_current_plate = 0;
  m_model = nullptr;
  m_plate_width = m_plate_depth = m_plate_height = 0;
  m_exclude_areas.clear();
  createPlate();
}

void PartPlateList::resetToSinglePlate() {
  // Keep the invariant: always >= 1 plate. Used by the 3MF load path.
  if (m_plate_list.empty()) {
    createPlate();
    m_current_plate = 0;
    return;
  }
  // Erase all but the first, then clear its state for a fresh load.
  m_plate_list.erase(m_plate_list.begin() + 1, m_plate_list.end());
  PartPlate* first = m_plate_list[0].get();
  first->clearInstances();
  first->setName({});
  first->setPlateIndex(0);
  first->setLocked(false);
  // B3: a fresh load has no slice results; drop any stale validity so the
  // all-plates print/export aggregates start fail-closed.
  first->setSliceResultValid(false);
  m_current_plate = 0;
}

void PartPlateList::reindex() {
  for (int i = 0; i < plateCount(); ++i) {
    m_plate_list[i]->setPlateIndex(i);
  }
}

// ── Plate-grid geometry (v3.2 Phase 29) ────────────────────────────────────
// Mirrors upstream PartPlate.cpp:4836-4870 (stride + update_plate_cols),
// :3905-3964 (compute_shape_position + compute_origin),
// :4872-4892 (update_all_plates_pos_and_size core loop),
// :5365-5376 (compute_plate_index).

void PartPlateList::setPlateSize(int width, int depth, int height) {
  m_plate_width = width;
  m_plate_depth = depth;
  m_plate_height = height;
  updatePlateOrigins();
}

double PartPlateList::plateStrideX() const {
  // Q8(5): single-source stride (PartPlate.cpp:4841) via PartPlateGridLayout.
  return PartPlateGridLayout::strideX(m_plate_width);
}

double PartPlateList::plateStrideY() const {
  // Q8(5): single-source stride (PartPlate.cpp:4849) via PartPlateGridLayout.
  return PartPlateGridLayout::strideY(m_plate_depth);
}

Slic3r::Vec2d PartPlateList::computeShapePosition(int index, int cols) const {
  // Q8(5): the stride (size * (1 + 1/5)) and the gap constant live once in
  // PartPlateGridLayout; this member only owns the row/col decode for its
  // caller-supplied col count (the list's m_plate_cols, NOT recomputed).
  const int safeCols = cols > 0 ? cols : 1;
  const int row = index / safeCols;
  const int col = index % safeCols;
  return Slic3r::Vec2d(col * PartPlateGridLayout::strideX(m_plate_width),
                       -row * PartPlateGridLayout::strideY(m_plate_depth));
}

Slic3r::Vec3d PartPlateList::computeOrigin(int index, int cols) const {
  Slic3r::Vec2d pos = computeShapePosition(index, cols);
  return Slic3r::Vec3d(pos.x(), pos.y(), 0.0);
}

int PartPlateList::computePlateIndex(double translationX_mm, double translationY_mm) const {
  // Decodes the grid slot each world offset lands on. Slots span
  // [col*stride, col*stride + width] / [row*-stride, row*-stride + depth]
  // (computeShapePosition PartPlate.cpp:5365-5376 + the 1/5 gap), so the
  // cell center is slot + size/2: round((coord - center)/stride). The old
  // unshifted round(coord/stride) left a DEAD ZONE -- an object in the far
  // 40% of its plate (coord > stride/2 = 0.6 * size) decoded to the
  // neighboring (or negative) row and docked. MP7 (dev plan 多盘 2026-10-20)
  // made this visible: the nester legitimately places items across the
  // whole bed, and every far-half placement vanished from its plate.
  const double strideX = plateStrideX();
  const double strideY = plateStrideY();
  // Defensive: if plate size was never set (stride 0), everything is on plate 0.
  if (strideX <= 0.0 || strideY <= 0.0) return 0;
  const float col_value = static_cast<float>(
      (translationX_mm - m_plate_width * 0.5) / strideX);
  const float row_value = static_cast<float>(
      (m_plate_depth * 0.5 - translationY_mm) / strideY);
  int row = static_cast<int>(std::round(row_value));
  int col = static_cast<int>(std::round(col_value));
  if (row < 0 || col < 0) return -1;  // left/above the grid: the dock
  const int index = row * m_plate_cols + col;
  return index < kMaxPlateCount ? index : -1;  // past the cap: the dock
}

void PartPlateList::updatePlateCols() {
  // PartPlate.cpp:4863-4870 (BOOST_LOG dropped).
  m_plate_count = static_cast<int>(m_plate_list.size());
  m_plate_cols = compute_colum_count(m_plate_count);
}

QList<int> PartPlateList::printOrder() const {
  QList<int> ids;
  ids.reserve(plateCount());
  for (const auto &p : m_plate_list)
    ids.append(p->printIndex());
  return ids;
}

void PartPlateList::remapCustomGcodes(const QList<int> &previous) {
  if (!m_model || m_model->plates_custom_gcodes.empty()) return;
  auto &codes = m_model->plates_custom_gcodes;
  decltype(m_model->plates_custom_gcodes) remapped;
  for (int i = 0; i < plateCount(); ++i) {
    const int old = previous.indexOf(plate(i)->printIndex());
    if (old < 0) continue;
    if (auto node = codes.extract(old); !node.empty()) {
      node.key() = i;
      remapped.insert(std::move(node));
    }
  }
  codes.swap(remapped);
}

void PartPlateList::restorePrintOrder(const QList<int> &order) {
  const auto previous = printOrder();
  if (order == previous || order.isEmpty() || order.size() > kMaxPlateCount) return;
  QSet<int> unique;
  for (int id : order) {
    if (id < 0 || id == std::numeric_limits<int>::max() || unique.contains(id)) return;
    unique.insert(id);
  }
  std::vector<std::unique_ptr<PartPlate>> restored;
  restored.reserve(size_t(order.size()));
  for (int id : order) {
    const int old = previous.indexOf(id);
    if (old >= 0) {
      restored.push_back(std::move(m_plate_list[size_t(old)]));
    } else {
      restored.push_back(std::make_unique<PartPlate>(int(restored.size())));
      restored.back()->setPrintIndex(id);
      m_next_print_index = std::max(m_next_print_index, id + 1);
    }
  }
  m_plate_list.swap(restored);
  reindex();
  updatePlateCols();
  // History supplies exact transforms, including the unprintable dock.
  updatePlateOrigins();
  remapCustomGcodes(previous);
}

Slic3r::Vec3d PartPlateList::dockOrigin() const {
  // PartPlate.cpp:6069. A full square will grow a column at the next add.
  const int square = m_plate_cols * m_plate_cols;
  return plateCount() == square
      ? computeOrigin(square + m_plate_cols - 1, m_plate_cols + 1)
      : computeOrigin(plateCount(), m_plate_cols);
}

PartPlate PartPlateList::parkedInstances() const {
  // The unprintable slot is not a real bed. Derive it from unassigned
  // instances at the old dock before another plate takes that grid slot.
  PartPlate dock;
  if (!m_model || !plateCount() || m_plate_width <= 0 || m_plate_depth <= 0) return dock;
  dock.setOrigin(dockOrigin());
  for (int oi = 0; oi < int(m_model->objects.size()); ++oi) {
    const auto *object = m_model->objects[size_t(oi)];
    if (!object) continue;
    for (int ii = 0; ii < int(object->instances.size()); ++ii) {
      const auto *inst = object->instances[size_t(ii)];
      if (!inst) continue;
      const auto bounds = instanceWorldBounds(*object, ii);
      const Slic3r::Vec3d center = bounds.defined ? bounds.center() : inst->get_offset();
      const Slic3r::Vec3d local = center - dock.origin();
      if (std::abs(local.x() - m_plate_width * .5) <= plateStrideX() * .5 &&
          std::abs(local.y() - m_plate_depth * .5) <= plateStrideY() * .5 &&
          findInstance(oi, ii) < 0)
        dock.addInstance(oi, ii);
    }
  }
  return dock;
}

void PartPlateList::translateMembers(const PartPlate &p, const Slic3r::Vec3d &target) {
  if (!m_model || p.empty()) return;
  const Slic3r::Vec3d delta = target - p.origin();
  if (delta.isZero()) return;
  for (const auto &[oi, ii] : p.objToInstanceSet()) {
    if (size_t(oi) >= m_model->objects.size()) continue;
    auto *object = m_model->objects[size_t(oi)];
    if (!object || size_t(ii) >= object->instances.size()) continue;
    auto *instance = object->instances[size_t(ii)];
    if (!instance) continue;
    instance->set_offset(instance->get_offset() + delta);
    object->invalidate_bounding_box();
  }
}

void PartPlateList::updatePlateOrigins(bool moveInstances) {
  for (int i = 0; i < plateCount(); ++i) {
    PartPlate *p = plate(i);
    const auto origin = computeOrigin(i, m_plate_cols);
    if (moveInstances) translateMembers(*p, origin);
    p->setSize(m_plate_width, m_plate_depth, m_plate_height);
    p->setOrigin(origin);
  }
}

void PartPlateList::remapMembers(const std::function<InstanceKey(InstanceKey)> &remap) {
  for (const auto &p : m_plate_list) {
    std::set<InstanceKey> members, outside;
    for (auto key : p->objToInstanceSet()) {
      const auto next = remap(key);
      if (next.first < 0 || next.second < 0) continue;
      members.insert(next);
      if (p->instanceOutsideSet().count(key)) outside.insert(next);
    }
    if (members == p->objToInstanceSet()) continue;
    const bool removed = members.size() != p->objToInstanceSet().size();
    // Pure renumbering leaves rendered plate contents unchanged.
    const auto main = p->thumbnail(), top = p->topThumbnail();
    const auto pick = p->pickThumbnail(), unlit = p->noLightThumbnail();
    p->clearInstances();
    for (auto [obj, inst] : members) p->addInstance(obj, inst);
    for (auto [obj, inst] : outside) p->setInstanceOutside(obj, inst, true);
    if (removed) {
      p->setSliceResultValid(false);
    } else {
      p->setThumbnail(main);
      p->setTopThumbnail(top);
      p->setPickThumbnail(pick);
      p->setNoLightThumbnail(unlit);
    }
  }
}

bool PartPlateList::containsInstanceFootprint(
    const PartPlate &plate, const Slic3r::BoundingBoxf3 &bounds) const
{
  if (!bounds.defined)
    return false;
  Slic3r::BoundingBoxf bed;
  for (const auto &point : m_printable_area_points)
    bed.merge(point);
  if (!bed.defined)
    bed = Slic3r::BoundingBoxf(Slic3r::Vec2d::Zero(),
                              Slic3r::Vec2d(m_plate_width, m_plate_depth));
  const Slic3r::Vec2d min = bounds.min.head<2>() - plate.origin().head<2>();
  const Slic3r::Vec2d max = bounds.max.head<2>() - plate.origin().head<2>();
  constexpr double eps = 0.01;
  return (min.array() >= (bed.min.array() - eps)).all()
      && (max.array() <= (bed.max.array() + eps)).all();
}

void PartPlateList::completeLoadedMembership(Slic3r::Model *model) {
  setModel(model);
  if (!model) return;
  for (int oi = 0; oi < int(model->objects.size()); ++oi) {
    const auto *object = model->objects[size_t(oi)];
    if (!object) continue;
    for (int ii = 0; ii < int(object->instances.size()); ++ii) {
      const auto *inst = object->instances[size_t(ii)];
      if (!inst) continue;
      const auto bounds = instanceWorldBounds(*object, ii);
      if (!bounds.defined) continue;
      const int recorded = findInstance(oi, ii);
      auto *previous = plate(recorded);
      if (previous && (previous->isLocked() || containsInstanceFootprint(*previous, bounds)))
        continue;
      // Old projects can have the correct geometry saved against the plate
      // of the transform origin. Repair only when another bed contains it.
      for (const auto &candidate : m_plate_list) {
        if (!containsInstanceFootprint(*candidate, bounds))
          continue;
        if (previous && previous != candidate.get())
          previous->removeInstance(oi, ii);
        candidate->addInstance(oi, ii);
        candidate->setInstanceOutside(oi, ii, false);
        break;
      }
    }
  }
}

void PartPlateList::rebuildPlatesAfterArrangement(bool exceptLocked, bool recyclePlates) {
  // Mirrors upstream rebuild_plates_after_arrangement (PartPlate.cpp:6096-6139),
  // Reconstruct the bed from the world footprint. The instance translation
  // is its mesh origin and can lie on another plate for off-origin meshes.
  if (!m_model) return;

  const auto dock = parkedInstances();

  // 1. CLEAR non-locked memberships (preserve locked when exceptLocked=true).
  //    Mirrors upstream clear(false,false,except_locked,...) at PartPlate.cpp:5261.
  for (int i = 0; i < plateCount(); ++i) {
    PartPlate* p = plate(i);
    if (!p) continue;
    if (!(exceptLocked && p->isLocked())) p->clearInstances();
  }

  // 2. RE-DISTRIBUTE via computePlateIndex on each instance's world offset.
  //    Upstream sorts by arrange_order before reload (PartPlate.cpp:6103); Qt6
  //    decodes plate index from each instance's translation directly, so
  //    ordering is irrelevant (D-29-5 divergence).
  for (int objIdx = 0; objIdx < int(m_model->objects.size()); ++objIdx) {
    const auto& obj = m_model->objects[size_t(objIdx)];
    if (!obj) continue;
    for (int instIdx = 0; instIdx < int(obj->instances.size()); ++instIdx) {
      const auto& inst = obj->instances[size_t(instIdx)];
      if (!inst || dock.containsInstance(objIdx, instIdx)) continue;
      if (exceptLocked) {
        const auto *owner = plate(findInstance(objIdx, instIdx));
        if (owner && owner->isLocked()) continue;
      }
      const auto bounds = instanceWorldBounds(*obj, instIdx);
      const Slic3r::Vec3d center = bounds.defined ? bounds.center() : inst->get_offset();
      const int plateIdx = computePlateIndex(center.x(), center.y());
      // Q8(3): a decode outside the plate grid (negative row/col from objects
      // parked left/above the grid, or an index >= kMaxPlateCount) is the
      // unprintable case: upstream reload_all_objects parks instances that
      // intersect NO plate on the shared unprintable plate
      // (PartPlate.cpp:6399-6404); Qt keeps that shared plate out of
      // m_plate_list (PartPlate.hpp:541), so "no membership" is the dock
      // equivalent. The old code clamped negatives onto plate 0 (gluing
      // far-away objects onto the first plate) and silently dropped
      // >= kMaxPlateCount decodes AFTER fabricating a full 36-plate grid for
      // them. Both now take the unprintable dock without touching the grid.
      if (plateIdx >= 0 && plateIdx < kMaxPlateCount) {
        // Create plates up to plateIdx if needed (createPlate caps the total
        // at kMaxPlateCount, so this cannot exceed the grid).
        while (plateCount() <= plateIdx) {
          createPlate(false);  // Positions are already in the new grid.
        }
        auto *owner = plate(plateIdx);
        owner->addInstance(objIdx, instIdx);
        owner->setInstanceOutside(objIdx, instIdx, bounds.defined && !containsInstanceFootprint(*owner, bounds));
      }
    }
  }

  translateMembers(dock, dockOrigin());

  // 3. RECYCLE trailing empty/non-printable non-locked plates
  //    (recyclePlates=true). Mirrors upstream PartPlate.cpp:6385-6401
  //    (rebuild_plates_after_arrangement recycle branch): reverse iteration
  //    down to i==1 (plate 0 NEVER deleted), delete when the plate is empty
  //    OR has no printable instances (upstream
  //    `m_plate_list[i]->empty() || !m_plate_list[i]->has_printable_instances()`,
  //    PartPlate.cpp:6387-6390), `continue` on locked plates so they are never
  //    deleted, and `break` on the first plate that is neither recyclable nor
  //    locked -- so only a CONTIGUOUS trailing run is recycled. The old Qt
  //    copy dropped the has_printable_instances half, keeping trailing plates
  //    that hold only unprintable/outside-bed instances alive.
  if (recyclePlates) {
    for (int i = plateCount() - 1; i > 0; --i) {
      PartPlate* p = plate(i);
      if (!p) continue;
      if (p->isLocked()) continue;
      if (p->empty() || !p->hasPrintableInstances()) {
        deletePlate(i);
      } else {
        break;  // contiguous trailing run only
      }
    }
  }

  // 4. Refresh origins for all surviving plates' new grid positions.
  updatePlateCols();
  updatePlateOrigins();
}

}  // namespace OWzx
