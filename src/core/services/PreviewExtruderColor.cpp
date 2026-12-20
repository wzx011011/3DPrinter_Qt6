#include "core/services/PreviewRenderPackage.h"

#include <QColor>

namespace OWzx::PreviewStyle
{
constexpr float kLegacyExtruderColors[][3] = {
    {0.95f, 0.55f, 0.22f},
    {0.22f, 0.55f, 0.87f},
    {0.30f, 0.69f, 0.46f},
    {0.61f, 0.35f, 0.71f},
    {0.91f, 0.30f, 0.24f},
    {0.10f, 0.74f, 0.61f},
    {0.95f, 0.77f, 0.06f},
    {0.91f, 0.12f, 0.55f},
};
constexpr int kLegacyExtruderColorCount = 8;

PreviewColorRgb effectiveExtruderColor(int extruderId, const QStringList &configured)
{
  if (extruderId >= 0 && extruderId < configured.size())
  {
    const QColor c(configured.at(extruderId));
    if (c.isValid())
      return {float(c.redF()), float(c.greenF()), float(c.blueF())};
  }
  const int idx = ((extruderId % kLegacyExtruderColorCount) + kLegacyExtruderColorCount) % kLegacyExtruderColorCount;
  const auto &tc = kLegacyExtruderColors[idx];
  return {tc[0], tc[1], tc[2]};
}
} // namespace OWzx::PreviewStyle
