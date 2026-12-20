#include "core/services/project/ObjColorImport.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/TexturePainting.hpp>

#include <QHash>
#include <QSet>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace OWzx::ObjColor {
namespace {
constexpr int maxPaint = int(Slic3r::EnforcerBlockerType::ExtruderMax);
using Annotation = Slic3r::TriangleSelector::TriangleSplittingData;

struct Sample {
  QRgb key;
  quint64 weight = 0;
  std::array<quint64, 3> sum{};
  void add(QRgb rgb) {
    ++weight;
    sum[0] += qRed(rgb);
    sum[1] += qGreen(rgb);
    sum[2] += qBlue(rgb);
  }
  QRgb color() const {
    const auto mean = [&](int ch) { return int((sum[ch] + weight / 2) / weight); };
    return qRgb(mean(0), mean(1), mean(2));
  }
};

// Preserve exact colours of low-palette assets. Bound the working set of
// photographic vertex colours by binning only after the exact table fills.
struct Histogram {
  QHash<QRgb, int> index;
  std::vector<Sample> samples;
  QRgb mask = 0xffffffff;
  int lookup(QRgb color) {
    const auto key = color & mask;
    auto it = index.constFind(key);
    if (it != index.cend())
      return it.value();
    const auto i = int(samples.size());
    index.insert(key, i);
    samples.push_back({key});
    return i;
  }
  void add(QRgb color) {
    const int row = lookup(color);
    samples[size_t(row)].add(color);
    if (samples.size() > 65536 && mask == 0xffffffff) {
      mask = 0xfff8f8f8;
      auto previous = std::move(samples);
      samples.clear();
      index.clear();
      for (const auto &entry : previous) {
        const int i = lookup(entry.key);
        samples[i].weight += entry.weight;
        for (int ch = 0; ch < 3; ++ch)
          samples[i].sum[ch] += entry.sum[ch];
      }
    }
  }
};

struct Box {
  int begin, end, axis = 0;
  quint64 priority = 0;
  Sample mean{};
  Box(const std::vector<Sample> &samples, int first, int last) : begin(first), end(last) {
    int lo[] = {255, 255, 255}, hi[] = {0, 0, 0};
    for (int i = first; i < last; ++i) {
      const auto &s = samples[i];
      mean.weight += s.weight;
      for (int c = 0; c < 3; ++c) {
        mean.sum[c] += s.sum[c];
        const int value = int(s.sum[c] / s.weight);
        lo[c] = std::min(lo[c], value);
        hi[c] = std::max(hi[c], value);
      }
    }
    for (int c = 0; c < 3; ++c) {
      const quint64 score = mean.weight * (hi[c] - lo[c]) * (hi[c] - lo[c]);
      if (score > priority) {
        priority = score;
        axis = c;
      }
    }
  }
};

// Weighted median cut. Store the small split history so changing the limit
// never walks a model, quantizes its colours a second time or reparses a file.
void cluster(Histogram &hist, Import &result)
{
  auto &samples = hist.samples;
  std::vector<Box> boxes{Box(samples, 0, int(samples.size()))};
  std::vector<int> parents;
  for (;;) {
    auto &level = result.levels.emplace_back();
    for (const auto &box : boxes)
      level.colors.push_back(box.mean.color());
    if (boxes.size() == samples.size() || boxes.size() == maxPaint)
      break;
    const auto box = std::max_element(boxes.begin(), boxes.end(),
        [](const Box &a, const Box &b) { return a.priority < b.priority; });
    const int first = box->begin, last = box->end;
    std::sort(samples.begin() + first, samples.begin() + last, [axis = box->axis](const auto &a, const auto &b) {
      const auto av = a.sum[axis] / a.weight;
      const auto bv = b.sum[axis] / b.weight;
      return av != bv ? av < bv : a.key < b.key;
    });
    quint64 weight = 0;
    int mid = first;
    while (mid < last - 1 && weight * 2 < box->mean.weight)
      weight += samples[mid++].weight;
    parents.push_back(int(box - boxes.begin()));
    *box = Box(samples, first, mid);
    boxes.emplace_back(samples, mid, last);
  }
  for (int i = 0; i < int(boxes.size()); ++i) {
    for (int j = boxes[i].begin; j < boxes[i].end; ++j)
      hist.index[samples[j].key] = i + 1;
    int row = i;
    for (int level = int(boxes.size()) - 1; level >= 0; --level) {
      if (row > level)
        row = parents[row - 1];
      result.levels[level].rowForLeaf.push_back(row);
    }
  }
}

// Mirror Model::obj_import_vertex_color_deal and TriangleSelector::serialize.
// Children are stored last-to-first. State zero is an unpainted subtriangle,
// including where a user left just one of the three vertex colours unmapped.
void encode(Annotation &data, const std::array<int, 3> &ids, int angle)
{
  const auto nibble = [&](int n) {
    for (int bit = 0; bit < 4; ++bit)
      data.bitstream.push_back(n & (1 << bit));
  };
  const auto leaf = [&](int id) {
    nibble(std::min(id, 3) << 2);
    if (id >= 3)
      nibble(std::min(id - 3, 15));
    if (id >= 18)
      nibble(id - 18);
  };
  if (ids[0] == ids[1] && ids[1] == ids[2]) {
    leaf(ids[0]);
    return;
  }
  for (int i = 0; i < 3; ++i) {
    const int other = ids[(i + 1) % 3];
    if (other == ids[(i + 2) % 3]) {
      nibble((i << 2) | 2);
      leaf(other);
      leaf(other);
      leaf(ids[i]);
      return;
    }
  }
  nibble(3);
  const int side = (angle + 1) % 3;
  nibble((side << 2) | 1);
  // Model.cpp uses the opposite child order for the first corner.
  leaf(ids[angle == 0 ? 2 : side]);
  leaf(ids[angle == 0 ? 1 : (side + 1) % 3]);
  leaf(ids[2]);
  leaf(ids[1]);
  leaf(ids[0]);
}

} // namespace

std::shared_ptr<const Import> prepare(Sources sources, const QList<const Slic3r::Model *> &models,
                                      const std::atomic_bool &cancel)
{
  if (sources.empty())
    return {};
  QSet<const Slic3r::TriangleMesh *> live;
  for (const auto *model : models)
    for (const auto *object : model->objects)
      for (const auto *volume : object->volumes)
        live.insert(&volume->mesh());

  auto result = std::make_shared<Import>();
  Histogram hist;
  for (const auto &source : sources) {
    if (!live.contains(source.mesh.get()))
      continue;
    for (const auto &colors : source.corners) {
      if (cancel.load())
        return {};
      if (!(colors[0] || colors[1] || colors[2]))
        ++result->uncoloredFaces;
      for (const auto color : colors)
        if (color)
          hist.add(color);
    }
  }
  if (hist.samples.empty())
    return {};
  cluster(hist, *result);
  for (auto &source : sources) {
    if (!live.contains(source.mesh.get()))
      continue;
    const auto &its = source.mesh->its;
    if (source.corners.size() != its.indices.size())
      throw std::runtime_error("OBJ face and colour count mismatch");
    Part part{source.mesh, {}};
    part.faces.reserve(source.corners.size());
    bool any = false;
    for (size_t i = 0; i < source.corners.size(); ++i) {
      if (cancel.load())
        return {};
      Face face{};
      auto &c = face.colors;
      for (int k = 0; k < 3; ++k) {
        const QRgb rgb = source.corners[i][k];
        if (rgb) {
          c[k] = quint8(hist.index.value(rgb & hist.mask));
          any = true;
        }
      }
      if (c[0] != c[1] && c[1] != c[2] && c[0] != c[2]) {
        const auto &idx = its.indices[i];
        float longest = -1;
        for (int k = 0; k < 3; ++k) {
          const float length = (its.vertices[idx[(k + 1) % 3]] - its.vertices[idx[(k + 2) % 3]]).squaredNorm();
          if (length > longest) {
            longest = length;
            face.largestAngle = quint8(k);
          }
        }
      }
      part.faces.push_back(face);
    }
    decltype(source.corners)().swap(source.corners);
    if (any)
      result->parts.push_back(std::move(part));
  }
  return result;
}

double distance(QRgb color, const QColor &target)
{
  return Slic3r::compute_delta_e({size_t(qRed(color)), size_t(qGreen(color)), size_t(qBlue(color))},
                                 {target.redF(), target.greenF(), target.blueF(), 1.f});
}

struct Paint {
  std::vector<Annotation> annotations;
};

std::shared_ptr<const Paint> paint(const Import &source, const QList<int> &filamentIds,
                                   const std::atomic_bool &cancel)
{
  if (filamentIds.empty() || size_t(filamentIds.size()) > source.levels.size())
    return {};
  std::array<int, maxPaint + 1> targets{};
  int leaf = 0;
  for (const int row : source.levels[filamentIds.size() - 1].rowForLeaf) {
    const int id = filamentIds[row];
    if (id < 0 || id > maxPaint)
      return {};
    targets[++leaf] = id;
  }

  auto result = std::make_shared<Paint>();
  for (const auto &part : source.parts) {
    auto &data = result->annotations.emplace_back();
    data.triangles_to_split.reserve(part.faces.size());
    data.bitstream.reserve(part.faces.size() * 4);
    for (size_t i = 0; i < part.faces.size(); ++i) {
      if (cancel.load())
        return {};
      const auto &face = part.faces[i];
      const auto &c = face.colors;
      const std::array<int, 3> ids{targets[c[0]], targets[c[1]], targets[c[2]]};
      if (!(ids[0] || ids[1] || ids[2]))
        continue;
      if (i > size_t(std::numeric_limits<int>::max()) ||
          data.bitstream.size() > size_t(std::numeric_limits<int>::max() - 68))
        return {};
      data.triangles_to_split.emplace_back(int(i), int(data.bitstream.size()));
      encode(data, ids, face.largestAngle);
    }
    if (!data.bitstream.empty() && !data.update_used_states(0))
      return {};
  }
  return result;
}

Targets locate(const Slic3r::Model &model, int first, const Import &source)
{
  Targets targets;
  QHash<const Slic3r::TriangleMesh *, Target> adopted;
  for (int i = std::max(first, 0); i < int(model.objects.size()); ++i) {
    auto *object = model.objects[i];
    for (int j = 0; j < int(object->volumes.size()); ++j) {
      const auto *volume = object->volumes[j];
      adopted.insert(&volume->mesh(), Target{i, j, quint64(object->id().id), quint64(volume->id().id),
                                            quint64(volume->mmu_segmentation_facets.timestamp())});
    }
  }
  for (const auto &part : source.parts) {
    const auto it = adopted.constFind(part.mesh.get());
    if (it == adopted.cend())
      return {};
    targets.push_back(it.value());
  }
  return targets;
}

bool current(const Slic3r::Model &model, const Targets &targets, const Import &source)
{
  if (targets.empty() || targets.size() != source.parts.size())
    return false;
  for (size_t i = 0; i < targets.size(); ++i) {
    const auto &target = targets[i];
    if (size_t(target.object) >= model.objects.size())
      return false;
    const auto *object = model.objects[target.object];
    if (object->id().id != target.objectId || size_t(target.volume) >= object->volumes.size())
      return false;
    const auto *volume = object->volumes[target.volume];
    if (volume->id().id != target.volumeId || &volume->mesh() != source.parts[i].mesh.get()
        || volume->mmu_segmentation_facets.timestamp() != target.timestamp
        || !volume->mmu_segmentation_facets.empty())
      return false;
  }
  return true;
}

QList<int> write(Slic3r::Model &model, const Targets &targets, const Paint &paint, bool forward)
{
  QList<int> changed;
  for (size_t i = 0; i < targets.size(); ++i) {
    const auto &target = targets[i];
    auto &data = model.objects[target.object]->volumes[target.volume]->mmu_segmentation_facets;
    if (!paint.annotations[i].triangles_to_split.empty()) {
      data.set_data(forward ? Annotation(paint.annotations[i]) : Annotation{});
      if (changed.isEmpty() || changed.last() != target.object)
        changed.append(target.object);
    }
  }
  return changed;
}

} // namespace OWzx::ObjColor
