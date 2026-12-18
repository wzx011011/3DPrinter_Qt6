#pragma once

// AiToolHelpers — internal helpers shared by the AppToolRegistry domain
// translation units (AppToolRegistry.cpp, AiSceneTools.cpp,
// AiPresetSliceTools.cpp, AiCadTools.cpp). Moved verbatim out of the
// AppToolRegistry.cpp anonymous namespace when the tool registrations were
// split per domain. Not part of any public surface: do not include from
// outside src/core/ai. Pure C++ core layer — NO qml_gui headers here
// (AppToolRegistry.h design contract).

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector3D>

#include "core/services/SliceService.h"
#include "core/util/PrintableArea.h" // owzx::flatPointCoordsString (XxY preset

namespace OWzx {
namespace AiTools {

// ── JSON Schema helpers (MCP-compatible "object" schemas) ──────────────────
inline QJsonObject objSchema(QJsonObject props, QJsonArray required = {}) {
  QJsonObject s;
  s.insert(QStringLiteral("type"), QStringLiteral("object"));
  s.insert(QStringLiteral("properties"), props);
  if (!required.isEmpty())
    s.insert(QStringLiteral("required"), required);
  return s;
}

inline QJsonObject prop(const QString &type, const QString &description) {
  QJsonObject p;
  p.insert(QStringLiteral("type"), type);
  p.insert(QStringLiteral("description"), description);
  return p;
}

inline QJsonObject numberProp(const QString &description) {
  return prop(QStringLiteral("number"), description);
}

inline QJsonObject intProp(const QString &description) {
  return prop(QStringLiteral("integer"), description);
}

inline QJsonObject stringProp(const QString &description) {
  return prop(QStringLiteral("string"), description);
}

inline QJsonObject enumProp(const QString &description, const QStringList &values) {
  QJsonObject p = prop(QStringLiteral("string"), description);
  QJsonArray arr;
  for (const QString &v : values)
    arr.append(v);
  p.insert(QStringLiteral("enum"), arr);
  return p;
}

inline QJsonObject boolProp(const QString &description) {
  return prop(QStringLiteral("boolean"), description);
}

inline QJsonObject dictProp(const QString &description) {
  QJsonObject p = prop(QStringLiteral("object"), description);
  p.insert(QStringLiteral("properties"), QJsonObject{});
  return p;
}

inline QJsonObject vec3Prop(const QString &description) {
  QJsonObject xyz;
  xyz.insert(QStringLiteral("x"), numberProp(QStringLiteral("X component")));
  xyz.insert(QStringLiteral("y"), numberProp(QStringLiteral("Y component")));
  xyz.insert(QStringLiteral("z"), numberProp(QStringLiteral("Z component")));
  QJsonObject p = prop(QStringLiteral("object"), description);
  p.insert(QStringLiteral("properties"), xyz);
  return p;
}

inline QString sliceStateName(SliceService::State state) {
  switch (state) {
    case SliceService::State::Idle: return QStringLiteral("idle");
    case SliceService::State::Slicing: return QStringLiteral("slicing");
    case SliceService::State::Exporting: return QStringLiteral("exporting");
    case SliceService::State::Completed: return QStringLiteral("completed");
    case SliceService::State::Cancelled: return QStringLiteral("cancelled");
    case SliceService::State::Error: return QStringLiteral("error");
  }
  return QStringLiteral("unknown");
}

inline QJsonObject vec3ToJson(const QVector3D &v) {
  QJsonObject o;
  o.insert(QStringLiteral("x"), v.x());
  o.insert(QStringLiteral("y"), v.y());
  o.insert(QStringLiteral("z"), v.z());
  return o;
}

inline QJsonArray intListToJson(const QList<int> &list) {
  QJsonArray a;
  for (int v : list) a.append(v);
  return a;
}

inline QString normalizePrintableArea(const QVariant &value) {
  // Preset points serialize as "0x0,300x0,..." (QVariantList or flat string)
  // while arrangeObjects consumes flat coordinate pairs separated by commas
  // — shared normalization in core/util/PrintableArea.h.
  return owzx::flatPointCoordsString(value);
}

}  // namespace AiTools
}  // namespace OWzx
