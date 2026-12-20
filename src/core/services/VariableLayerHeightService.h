#pragma once

#include <QColor>
#include <QVariantList>
#include <QVector>
#include <vector>

namespace Slic3r {
class ModelObject;
struct SlicingParameters;
}

namespace OWzx {

struct VariableLayerHeightBand {
  double zMin = 0.0;
  double zMax = 0.0;
  double height = 0.0;
  float normalized = 0.0f; // -1 coarse .. 0 nominal .. +1 fine
  QColor color;
};

class VariableLayerHeightService
{
public:
  static Slic3r::SlicingParameters makeSlicingParameters(
      Slic3r::ModelObject &obj,
      const QHash<QString, QVariant> &mergedConfig);

  static bool applyAdaptive(Slic3r::ModelObject &obj,
                            const Slic3r::SlicingParameters &params,
                            float qualityFactor);
  static bool applySmooth(Slic3r::ModelObject &obj,
                          const Slic3r::SlicingParameters &params,
                          unsigned int radius,
                          bool keepMin);
  static bool resetProfile(Slic3r::ModelObject &obj);
  static bool sculptAtZ(Slic3r::ModelObject &obj,
                        const Slic3r::SlicingParameters &params,
                        double zMm,
                        double radiusMm,
                        double deltaMm);

  static QVector<VariableLayerHeightBand> sampleBands(
      const Slic3r::ModelObject &obj,
      const Slic3r::SlicingParameters &params,
      int maxSamples = 256);

  static QVariantList bandsToVariantList(const QVector<VariableLayerHeightBand> &bands);
  static int estimateLayerCount(const Slic3r::ModelObject &obj, const Slic3r::SlicingParameters &params);
  static QColor colorForNormalized(float normalized);
};

} // namespace OWzx
