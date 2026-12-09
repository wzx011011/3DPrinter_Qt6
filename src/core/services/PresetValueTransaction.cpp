#include "core/services/PresetValueTransaction.h"

#include "core/model/ConfigOptionModel.h"

#include <QSet>
#include <functional>

namespace PresetValueTransaction
{
Plan plan(const ConfigOptionModel &model,
          const std::function<bool(const QString &key)> &keyBelongsToTier,
          const QVector<QPair<QString, QVariant>> &values)
{
  Plan result;
  result.writes.reserve(values.size());
  QSet<QString> seen;
  for (const auto &entry : values)
  {
    const QString &key = entry.first;
    // Duplicate keys are rejected so the transaction never resolves an
    // incidental write order (Tab.hpp:448-449).
    if (seen.contains(key))
    {
      result.errorKey = key;
      result.errorKind = QStringLiteral("unknown_key");
      result.errorMessage = QObject::tr("'%1' appears more than once in the batch.").arg(key);
      return result;
    }
    seen.insert(key);
    // Unknown keys never deserialize upstream (std::invalid_argument,
    // Tab.cpp:1715-1721); keys outside the tier's option set are the same
    // "would not deserialize into this preset" rejection.
    if (!keyBelongsToTier || !keyBelongsToTier(key))
    {
      result.errorKey = key;
      result.errorKind = QStringLiteral("unknown_key");
      result.errorMessage = QObject::tr("'%1' is not an option of this preset type.").arg(key);
      return result;
    }
    const int row = model.indexOfKey(key);
    if (row < 0)
    {
      // The tier owns the key but this build's schema has no editable row:
      // same failure surface as a missing field (nothing to write through).
      result.errorKey = key;
      result.errorKind = QStringLiteral("unknown_key");
      result.errorMessage = QObject::tr("'%1' has no editable field in this preset type.").arg(key);
      return result;
    }
    const QString reason = model.validateValue(row, entry.second);
    if (!reason.isEmpty())
    {
      result.errorKey = key;
      result.errorKind = model.optReadonly(row) ? QStringLiteral("readonly_key")
                                                : QStringLiteral("invalid_value");
      result.errorMessage = reason;
      return result;
    }
    PlannedWrite write;
    write.row = row;
    write.key = key;
    write.value = entry.second;
    result.writes.append(write);
  }
  result.ok = true;
  return result;
}

bool commit(const QVector<PlannedWrite> &writes,
            const std::function<bool(int row, const QVariant &value)> &commitOne,
            const std::function<void()> &restore)
{
  try
  {
    for (const PlannedWrite &write : writes)
    {
      if (!commitOne || !commitOne(write.row, write.value))
      {
        if (restore)
          restore();
        return false;
      }
    }
  }
  catch (const std::exception &)
  {
    if (restore)
      restore();
    return false;
  }
  catch (...)
  {
    if (restore)
      restore();
    return false;
  }
  return true;
}
} // namespace PresetValueTransaction
