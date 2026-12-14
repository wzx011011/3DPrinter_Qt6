#pragma once

#include <QHash>
#include <QList>
#include <QLocale>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <cmath>
#include <limits>

namespace owzx {

// Upstream ConfigOptionPoints serializes unscaled millimeters as "XxY".
// Preset values also arrive as numeric pairs or flat coordinate sequences.
inline QList<double> flatPointCoordsMm(const QVariant &value)
{
  QList<double> coords;
  const auto appendCoordinate = [&coords](const QVariant &token) {
    bool ok = false;
    const double coord = token.toDouble(&ok);
    if (token.typeId() == QMetaType::Bool || !ok || !std::isfinite(coord))
      return false;
    coords.append(coord);
    return true;
  };
  const auto appendText = [&](const QString &token) {
    const qsizetype split = token.indexOf(QLatin1Char('x'));
    if (split < 0)
      return appendCoordinate(token);
    return coords.size() % 2 == 0 &&
           appendCoordinate(token.left(split)) && appendCoordinate(token.mid(split + 1));
  };

  if (value.typeId() == qMetaTypeId<QList<QPointF>>()) {
    const QList<QPointF> points = value.value<QList<QPointF>>();
    coords.reserve(points.size() * 2);
    for (const QPointF &point : points)
      if (!appendCoordinate(point.x()) || !appendCoordinate(point.y()))
        return {};
  } else if (value.typeId() == QMetaType::QVariantList) {
    const QVariantList tokens = value.toList();
    coords.reserve(tokens.size());
    for (const QVariant &token : tokens) {
      if (token.typeId() == QMetaType::QVariantList || token.typeId() == QMetaType::QStringList) {
        const QVariantList pair = token.toList();
        if (coords.size() % 2 != 0 || pair.size() != 2 ||
            !appendCoordinate(pair[0]) || !appendCoordinate(pair[1]))
          return {};
      } else if (token.typeId() == QMetaType::QString) {
        if (!appendText(token.toString()))
          return {};
      } else if (!appendCoordinate(token)) {
        return {};
      }
    }
  } else {
    const QStringList tokens = value.typeId() == QMetaType::QStringList
        ? value.toStringList() : value.toString().split(QLatin1Char(','));
    coords.reserve(tokens.size());
    for (const QString &token : tokens)
      if (!appendText(token))
        return {};
  }
  return coords.size() % 2 == 0 ? coords : QList<double>{};
}

template <typename Points>
bool isValidPrintableArea(const Points &points)
{
  if (points.size() < 3)
    return false;
  const double originX = points.front().x();
  const double originY = points.front().y();
  double area = 0.0;
  double previousX = 0.0, previousY = 0.0;
  for (const auto &point : points) {
    const double x = point.x() - originX;
    const double y = point.y() - originY;
    area += previousX * y - previousY * x;
    previousX = x;
    previousY = y;
  }
  return std::isfinite(area) && area != 0.0;
}

inline QList<QPointF> printableAreaPointsMm(const QVariant &value)
{
  const QList<double> coords = flatPointCoordsMm(value);
  QList<QPointF> points;
  points.reserve(coords.size() / 2);
  for (qsizetype i = 0; i < coords.size(); i += 2)
    points.append(QPointF(coords[i], coords[i + 1]));
  return isValidPrintableArea(points) ? points : QList<QPointF>{};
}

inline QList<QPointF> printableAreaPointsMm(const QHash<QString, QVariant> &presetValues)
{
  auto points = printableAreaPointsMm(presetValues.value(QStringLiteral("printable_area")));
  if (points.isEmpty())
    points = printableAreaPointsMm(presetValues.value(QStringLiteral("bed_shape")));
  return points;
}

inline QList<float> flatPointCoords(const QVariant &value)
{
  const QList<double> coords = flatPointCoordsMm(value);
  QList<float> result;
  result.reserve(coords.size());
  for (double coord : coords) {
    if (std::abs(coord) > std::numeric_limits<float>::max())
      return {};
    result.append(static_cast<float>(coord));
  }
  return result;
}

// ProjectService::arrangeObjects consumes flat "x1,y1,x2,y2,..." strings.
inline QString flatPointCoordsString(const QVariant &value)
{
  const QList<double> coords = flatPointCoordsMm(value);
  QStringList parts;
  parts.reserve(coords.size());
  for (double coord : coords)
    parts.append(QString::number(coord, 'g', QLocale::FloatingPointShortest));
  return parts.join(QLatin1Char(','));
}

template <typename Points>
QString formatPrintableArea(const Points &points)
{
  QStringList parts;
  parts.reserve(points.size() * 2);
  for (const auto &point : points) {
    parts.append(QString::number(point.x(), 'g', QLocale::FloatingPointShortest));
    parts.append(QString::number(point.y(), 'g', QLocale::FloatingPointShortest));
  }
  return parts.join(QLatin1Char(','));
}

inline QString flatPointCoordsString(const QList<QPointF> &points)
{
  return formatPrintableArea(points);
}

}  // namespace owzx
