#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QLocale>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <cmath>

namespace owzx {

// File import and overwrite decisions never authorize a shell command.
// Clear after resolving parents. An explicit empty list also masks inherited
// commands without touching the user's own source preset.
inline bool clearImportedScripts(QVariantHash &values)
{
  auto scripts = values.find(QStringLiteral("post_process"));
  if (scripts == values.end())
    return false;
  const auto value = scripts.value();
  scripts.value() = QStringList{};
  return !(value.canConvert<QStringList>() ? value.toStringList().join(QString()) : value.toString())
              .trimmed().isEmpty();
}

// Only call this for schema-declared booleans. The same words can be
// meaningful enum labels or verbatim strings in other options.
inline QString projectBoolToken(const QString &value)
{
  const QString token = value.trimmed().toLower();
  if (token == QLatin1String("true") || token == QLatin1String("enabled")
      || token == QLatin1String("yes") || token == QLatin1String("on"))
    return QStringLiteral("1");
  if (token == QLatin1String("false") || token == QLatin1String("disabled")
      || token == QLatin1String("no") || token == QLatin1String("off"))
    return QStringLiteral("0");
  return value;
}

inline QString projectBoolValues(const QString &text)
{
  if (!text.contains(QLatin1Char(',')))
    return projectBoolToken(text);
  auto tokens = text.split(QLatin1Char(','));
  for (auto &token : tokens)
    token = projectBoolToken(token);
  return tokens.join(QLatin1Char(','));
}

// Format a scalar QVariant into the string form expected by PrintConfig
// deserializers and ConfigBase::save_to_json. Bools serialize as "1"/"0",
// floating-point values use shortest round-trip decimal representation, and
// strings pass through verbatim without altering script escaping.
inline bool formatProjectConfigScalar(const QVariant &value, QString &out)
{
  out.clear();
  if (!value.isValid() || value.isNull())
    return false;

  switch (static_cast<QMetaType::Type>(value.typeId()))
  {
    case QMetaType::Bool:
      out = value.toBool() ? QStringLiteral("1") : QStringLiteral("0");
      return true;
    case QMetaType::Double:
    case QMetaType::Float:
    {
      const double d = value.toDouble();
      if (!std::isfinite(d))
        return false;
      out = QString::number(d == 0.0 ? 0.0 : d, 'g', QLocale::FloatingPointShortest);
      return true;
    }
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Short:
    case QMetaType::UShort:
      out = value.toString();
      return true;
    case QMetaType::QString:
      out = value.toString();
      return true;
    case QMetaType::QVariantList:
    case QMetaType::QStringList:
    case QMetaType::QVariantMap:
    case QMetaType::QVariantHash:
      return false;
    default:
      out = value.toString();
      return !out.isEmpty();
  }
}

// Convert a QStringList or QVariantList of scalar config values into a
// QStringList preserving positional empty entries and verbatim strings.
// Returns false for non-list inputs or lists containing nested containers or
// non-finite floats.
inline bool formatProjectConfigArray(const QVariant &value, QStringList &out)
{
  out.clear();
  if (value.typeId() == QMetaType::QStringList)
  {
    out = value.toStringList();
    return true;
  }
  if (value.typeId() != QMetaType::QVariantList)
    return false;

  const QVariantList list = value.toList();
  out.reserve(list.size());
  for (const QVariant &item : list)
  {
    if (!item.isValid() || item.isNull())
    {
      out.append(QString());
      continue;
    }
    QString formatted;
    if (!formatProjectConfigScalar(item, formatted))
    {
      out.clear();
      return false;
    }
    out.append(formatted);
  }
  return true;
}

// Convert a flat JSON array (strings, numbers, bools, nulls) into a
// QStringList with "1"/"0" booleans and verbatim string elements.
inline bool formatProjectConfigJsonArray(const QJsonArray &array, QStringList &out)
{
  out.clear();
  out.reserve(array.size());
  for (const QJsonValue &item : array)
  {
    if (item.isString())
    {
      out.append(item.toString());
    }
    else if (item.isBool())
    {
      out.append(item.toBool() ? QStringLiteral("1") : QStringLiteral("0"));
    }
    else if (item.isDouble())
    {
      const double d = item.toDouble();
      if (!std::isfinite(d))
      {
        out.clear();
        return false;
      }
      out.append(QString::number(d == 0.0 ? 0.0 : d, 'g', QLocale::FloatingPointShortest));
    }
    else if (item.isNull() || item.isUndefined())
    {
      out.append(QString());
    }
    else
    {
      out.clear();
      return false;
    }
  }
  return true;
}

// Append config values into a 3MF project_settings overlay without replacing
// keys already populated by higher-priority callers (e.g. active GUI filament
// slots, colours, and mixed-filament metadata). Keeps printable_area intact
// for the typed ConfigOptionPoints writer.
inline void appendProjectConfigOverlay(QVariantMap &overlay,
                                       const QHash<QString, QVariant> &values)
{
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
  {
    const QString &key = it.key();
    if (overlay.contains(key))
      continue;
    const QVariant &v = it.value();
    if (key == QLatin1String("printable_area"))
    {
      overlay.insert(key, v);
      continue;
    }
    if (v.typeId() == QMetaType::QStringList || v.typeId() == QMetaType::QVariantList)
    {
      QStringList items;
      // Preserve an explicitly cleared empty post_process list so it masks
      // any inherited parent script on reopen without restoring it.
      if (formatProjectConfigArray(v, items) &&
          (!items.isEmpty() || key == QLatin1String("post_process")))
        overlay.insert(key, items);
      continue;
    }
    QString scalar;
    // An explicitly cleared machine script suppresses the preset command.
    // Omitting the key would restore that command on the next open.
    if (formatProjectConfigScalar(v, scalar) &&
        (!scalar.isEmpty() || key.endsWith(QLatin1String("_gcode"))))
      overlay.insert(key, scalar);
  }
}

} // namespace owzx
