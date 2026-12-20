#include "core/services/VibeQuality.h"
#include "core/services/VibeQualityContacts.h"
#include "core/services/VibeMeshRepair.h"
#include <libslic3r/TriangleMesh.hpp>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx::VibeVision {
namespace {
using Mesh = Slic3r::TriangleMesh;

bool validCandidate(const Mesh &mesh, bool replacement)
{
  const auto &s = mesh.stats();
  const auto &v = mesh.its.vertices;
  if (mesh.its.indices.empty() || mesh.its.indices.size() != s.number_of_facets
      || !s.manifold() || !std::isfinite(s.volume) || s.volume <= 0
      || !s.size.allFinite() || s.size.minCoeff() <= 0) return false;
  for (const auto &p : v)
    if (!p.allFinite()) return false;
  for (const auto &f : mesh.its.indices) {
    if (f.minCoeff() < 0 || size_t(f.maxCoeff()) >= v.size()
        || !((v[f[1]] - v[f[0]]).cross(v[f[2]] - v[f[0]]).squaredNorm() > 0)) return false;
  }
  // The sculpt and segment workers already reject self-intersections.
  // Independent replacements also need to bound a single closed solid.
  return !replacement || (validEditSolid(mesh) && !mesh.is_splittable());
}

QByteArray fingerprint(const Mesh &mesh)
{
  QCryptographicHash hash(QCryptographicHash::Sha256);
  const auto add = [&](const auto &items) {
    hash.addData(QByteArrayView(reinterpret_cast<const char *>(items.data()),
                                qsizetype(items.size() * sizeof(items.front()))));
  };
  add(mesh.its.vertices);
  add(mesh.its.indices);
  return hash.result();
}

double distance(const Contact &a, const Contact &b)
{
  return std::hypot(a.point[0] - b.point[0], a.point[1] - b.point[1], a.point[2] - b.point[2]);
}

// A warning threshold, not a print tolerance. Allow half a characteristic
// joint width or one sample diagonal, whichever is larger.
double allowance(const Contact &joint, double resolution)
{
  return std::max(.5 * std::cbrt(joint.volume), resolution);
}

void compareContacts(Geometry &g, const ContactSamples &samples, double resolution)
{
  g.incomplete = samples.incomplete;
  const auto &original = samples.original;
  const auto main = std::max_element(original.begin(), original.end(), [](const auto &a, const auto &b) {
    return a.joint.volume < b.joint.volume;
  });
  if (main != original.end()) {
    g.reference = main->joint;
    g.tolerance = allowance(g.reference, resolution);
  }
  // Match each candidate region to its nearest original region on the
  // same sibling. A new collision must never substitute for a lost joint.
  for (const auto &region : samples.candidate) {
    auto nearest = original.end();
    double shift = std::numeric_limits<double>::infinity();
    for (auto it = original.begin(); it != original.end(); ++it) {
      if (it->sibling != region.sibling) continue;
      const double d = distance(it->joint, region.joint);
      if (d < shift) {
        nearest = it;
        shift = d;
      }
    }
    if (nearest == original.end() || shift > 2 * allowance(nearest->joint, resolution)) {
      ++g.conflicts;
      g.outsideVolume += region.joint.volume;
    } else if (nearest == main && (g.joint.volume == 0 || shift < g.offset)) {
      g.joint = region.joint;
      g.offset = shift;
    }
  }
}

// Rank an absent primary joint behind a displaced one. Extra overlaps
// break ties, and only then does the visual score decide.
int risk(const Geometry &g)
{
  return (g.missing() ? 4 : g.shifted() ? 2 : 0) + (g.conflicts > 0 ? 1 : 0);
}
}

Geometry evaluateGeometry(const PartTarget &target, const PartMesh &candidate, bool replacement)
{
  Geometry g;
  try {
    if (!target.selected.mesh || !candidate || !validCandidate(*candidate, replacement)) return {};
    g.fingerprint = fingerprint(*candidate);
    const auto &stats = candidate->stats();
    g.meshMetrics = QStringLiteral("XYZ %1 x %2 x %3 mm, volume %4 mm^3, %5 triangles, manifold=%6. ")
                        .arg(stats.size.x()).arg(stats.size.y()).arg(stats.size.z()).arg(stats.volume)
                        .arg(stats.number_of_facets).arg(stats.manifold());
    g.assembly = replacement && !target.others.empty();
    if (g.assembly) {
      const auto diagonal = [](const Mesh &m) {
        const auto &s = m.stats().size;
        return std::hypot(double(s.x()), double(s.z())) / ContactSamples::resolution;
      };
      compareContacts(g, sampleContacts(target, *candidate),
                      std::max(diagonal(*target.selected.mesh), diagonal(*candidate)));
    }
    g.valid = true;
  } catch (...) {
    return {};
  }
  return g;
}

QString Geometry::measurements() const
{
  if (!valid) return QStringLiteral("Candidate solid validation failed.");
  if (!assembly) return meshMetrics + QStringLiteral("Separate-part joint checks do not apply.");
  auto text = meshMetrics + QStringLiteral("Sampled positive-volume overlaps in selected local coordinates. "
                                           "Surface-only contact and strength are unknown. ");
  if (incomplete) text += QStringLiteral("Incomplete assembly data. ");
  if (reference.volume > 0) {
    text += QStringLiteral("Main original joint XYZ (%1, %2, %3) mm, volume %4 mm^3. ")
                .arg(reference.point[0]).arg(reference.point[1]).arg(reference.point[2]).arg(reference.volume);
    if (missing()) text += QStringLiteral("No matching joint detected. ");
    else text += QStringLiteral("Candidate XYZ (%1, %2, %3) mm, volume %4 mm^3, "
                                "offset %5 mm (warning above %6 mm). ")
                     .arg(joint.point[0]).arg(joint.point[1]).arg(joint.point[2]).arg(joint.volume)
                     .arg(offset).arg(tolerance);
  } else {
    text += QStringLiteral("No reference overlap detected. Do not assume attachment is required. ");
  }
  return text + QStringLiteral("New remote overlaps: %1, total %2 mm^3.").arg(conflicts).arg(outsideVolume);
}

QString Geometry::summary() const
{
  if (!valid) return QCoreApplication::translate("VibeQuality", "无法验证候选网格。");
  if (!assembly) return {};
  QStringList notes;
  if (incomplete) notes << QCoreApplication::translate("VibeQuality", "装配检查不完整");
  if (reference.volume == 0) notes << QCoreApplication::translate("VibeQuality", "未测到原件交叠");
  else if (missing()) notes << QCoreApplication::translate("VibeQuality", "未测到原连接处交叠");
  else {
    notes << QCoreApplication::translate("VibeQuality", "连接交叠约 %1 mm³，偏移 %2 mm")
                 .arg(joint.volume, 0, 'g', 3).arg(offset, 0, 'f', 2);
    if (shifted()) notes << QCoreApplication::translate("VibeQuality", "连接偏移较大");
  }
  if (conflicts)
    notes << QCoreApplication::translate("VibeQuality", "其他位置新增 %1 处交叠，约 %2 mm³")
                 .arg(conflicts).arg(outsideVolume, 0, 'g', 3);
  return notes.join(QStringLiteral(" · "));
}

Decision ReviewLoop::step(quint64 serial, const Geometry &g, const Review &review)
{
  if (stopped_) return *stopped_;
  ++rounds_;
  auto stop = [&](Outcome result, const QString &reason) {
    stopped_ = Decision{false, bestSerial_, reason, {}, result};
    return *stopped_;
  };
  if (!serial || !g.valid || g.fingerprint.isEmpty() || !review.valid(true))
    return stop(Outcome::Invalid, QCoreApplication::translate("VibeQuality", "评审数据无效，已停止。"));
  if (g.incomplete)
    return stop(Outcome::Uncertain, QCoreApplication::translate("VibeQuality", "装配检查不完整，已停止。"));
  if (seen_.contains(g.fingerprint))
    return stop(Outcome::Repeated, QCoreApplication::translate("VibeQuality", "候选网格重复，已停止。"));
  seen_.append(g.fingerprint);

  const int currentRisk = risk(g);
  if (bestSerial_ && (currentRisk > bestRisk_ || (currentRisk == bestRisk_ && review.score < bestScore_)))
    return stop(Outcome::Regression, QCoreApplication::translate("VibeQuality", "装配风险升高或评分下降，已保留较佳候选。"));
  if (!bestSerial_ || currentRisk < bestRisk_ || review.score > bestScore_ || review.accept) {
    bestSerial_ = serial;
    bestRisk_ = currentRisk;
    bestScore_ = review.score;
  }
  if (review.accept) {
    if (currentRisk)
      return stop(Outcome::Uncertain, QCoreApplication::translate("VibeQuality", "仍有装配风险，请手动核对。"));
    return stop(Outcome::Accepted, QCoreApplication::translate("VibeQuality", "已达到评审目标。"));
  }
  if (rounds_ >= maxRounds)
    return stop(Outcome::Limit, QCoreApplication::translate("VibeQuality", "已达到评审轮数上限。"));
  const auto normalized = review.prompt.simplified().toCaseFolded();
  if (prompts_.contains(normalized))
    return stop(Outcome::Repeated, QCoreApplication::translate("VibeQuality", "修订建议重复，已停止。"));
  prompts_.append(normalized);
  return {true, bestSerial_, review.reason, review.prompt.trimmed(), Outcome::Revise};
}
}
