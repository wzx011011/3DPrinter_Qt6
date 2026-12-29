// DoctorConfigTransaction implementation — see the header for the contract.

#include "DoctorConfigTransaction.h"

#include "core/model/ConfigOptionModel.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <QDebug>
#include <QMetaType>
#include <cmath>

namespace OWzx::Doctor
{

DoctorConfigTransaction::DoctorConfigTransaction(ConfigViewModel &config)
    : m_config(config)
{
}

ConfigOptionModel *DoctorConfigTransaction::optionModelForTier(
    ConfigViewModel &config, const QString &tier)
{
  QObject *raw = nullptr;
  if (tier == QLatin1String("printer"))
    raw = config.machineOptions();
  else if (tier == QLatin1String("filament"))
    raw = config.filamentOptions();
  else if (tier == QLatin1String("print"))
    raw = config.printOptions();
  return qobject_cast<ConfigOptionModel *>(raw);
}

QString DoctorConfigTransaction::tierForKey(ConfigViewModel &config,
                                            const QString &key)
{
  if (key.isEmpty())
    return {};
  // The three option catalogs are static per session (upstream
  // printer/filament/print_options); a linear scan per call is cheap for
  // card-sized batches and cannot go stale.
  static const char *kTiers[] = {"printer", "filament", "print"};
  for (const char *tierName : kTiers) {
    if (ConfigOptionModel *model =
            optionModelForTier(config, QLatin1String(tierName))) {
      const int rows = model->rowCount();
      for (int r = 0; r < rows; ++r) {
        if (model->optKey(r) == key)
          return QLatin1String(tierName);
      }
    }
  }
  return {};
}

QString DoctorConfigTransaction::canonicalValue(const QVariant &value)
{
  switch (value.typeId()) {
    case QMetaType::Bool:
      return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
      return QString::number(value.toLongLong());
    case QMetaType::Float:
    case QMetaType::Double: {
      const double d = value.toDouble();
      // Integral doubles print without a trailing ".0" so a "2" option and a
      // 2.0 engine value compare equal on both capture and re-check.
      if (std::isfinite(d) && qAbs(d) < 1e15 && qFuzzyIsNull(d - qint64(d)))
        return QString::number(qint64(d));
      return QString::number(d, 'g', 12);
    }
    case QMetaType::QStringList: {
      const QStringList list = value.toStringList();
      QStringList parts;
      parts.reserve(list.size());
      for (const QString &part : list)
        parts.append(canonicalValue(part));
      return parts.join(QLatin1Char(','));
    }
    case QMetaType::QVariantList: {
      const QVariantList list = value.toList();
      QStringList parts;
      parts.reserve(list.size());
      for (const QVariant &part : list)
        parts.append(canonicalValue(part));
      return parts.join(QLatin1Char(','));
    }
    default:
      return value.toString().trimmed();
  }
}

DoctorBatchPlan DoctorConfigTransaction::plan(
    const QVector<DoctorChange> &changes) const
{
  DoctorBatchPlan out;
  out.rows.reserve(changes.size());
  bool allOk = true;
  QHash<QString, QVariantMap> tierValues; // tier -> {key: suggested}

  for (const DoctorChange &change : changes) {
    DoctorRowResult row;
    row.index = change.index;
    row.key = change.key;

    const QString tier = tierForKey(m_config, change.key);
    row.tier = tier;
    if (tier.isEmpty()) {
      row.stage = QStringLiteral("context");
      row.errorKind = QStringLiteral("unknown_key");
      allOk = false;
    } else {
      ConfigOptionModel *model = optionModelForTier(m_config, tier);
      int modelRow = -1;
      if (model) {
        const int rows = model->rowCount();
        for (int r = 0; r < rows; ++r) {
          if (model->optKey(r) == change.key) {
            modelRow = r;
            break;
          }
        }
      }
      if (!model || modelRow < 0) {
        // Disappeared between the tier scan and the model read: treat as
        // unknown rather than guessing a write path.
        row.stage = QStringLiteral("context");
        row.errorKind = QStringLiteral("unknown_key");
        allOk = false;
      } else if (model->optReadonly(modelRow)) {
        row.stage = QStringLiteral("context");
        row.errorKind = QStringLiteral("readonly_key");
        allOk = false;
      } else if (change.baseline.isEmpty()) {
        // The card was built without a verified live value (no config
        // backend at proposal time): refuse rather than write blind.
        row.stage = QStringLiteral("context");
        row.errorKind = QStringLiteral("unverified");
        allOk = false;
      } else {
        const QVariant liveRaw = m_config.effectiveTierValue(tier, change.key);
        const QString live = canonicalValue(liveRaw);
        row.liveValue = live;
        if (live != change.baseline) {
          // 卡片过期: the parameter moved after the card opened; the
          // proposal's premise no longer holds, so nothing may be written.
          row.stage = QStringLiteral("context");
          row.errorKind = QStringLiteral("stale_baseline");
          allOk = false;
        } else {
          row.ok = true;
          // A live object/plate scope override shadows the global preset
          // write for this key: still applied, but the caller must hint it.
          const QString scopeNote = m_config.scopeDiffSummary(change.key);
          if (!scopeNote.isEmpty())
            row.warning = scopeNote;
          tierValues[tier].insert(change.key, change.suggested);
          out.beforeValues.append(QVariantMap{
              {QStringLiteral("tier"), tier},
              {QStringLiteral("key"), change.key},
              {QStringLiteral("value"), liveRaw},
          });
        }
      }
    }
    out.rows.append(row);
  }

  if (allOk) {
    out.ok = true;
    out.tierWrites.reserve(tierValues.size());
    for (auto it = tierValues.constBegin(); it != tierValues.constEnd(); ++it)
      out.tierWrites.append(QVariantMap{
          {QStringLiteral("tier"), it.key()},
          {QStringLiteral("values"), it.value()},
      });
  }
  // !allOk: tierWrites/beforeValues stay empty — a refused batch plans no
  // writes at all (atomic refusal, 部分无效输入整批拒绝).
  return out;
}

QVector<DoctorRowResult> DoctorConfigTransaction::commit(
    const DoctorBatchPlan &batch) const
{
  QVector<DoctorRowResult> results = batch.rows;
  if (!batch.ok)
    return results;

  QVariantList committedTiers; // [{tier, values}] that landed
  for (const QVariant &entry : batch.tierWrites) {
    const QVariantMap tierBatch = entry.toMap();
    const QString tier = tierBatch.value(QStringLiteral("tier")).toString();
    const QVariantMap values =
        tierBatch.value(QStringLiteral("values")).toMap();
    const QVariantMap applied = m_config.applyPresetConfigValues(tier, values);
    if (applied.value(QStringLiteral("ok")).toBool()) {
      committedTiers.append(entry);
      continue;
    }
    // This tier refused (its own two-phase transaction restored itself).
    // Roll every earlier tier back through the same atomic path so a
    // multi-tier batch never lands half-applied (失败原子回滚).
    QStringList failedRollbackTiers;
    for (const QVariant &doneEntry : std::as_const(committedTiers)) {
      const QVariantMap doneBatch = doneEntry.toMap();
      const QString doneTier =
          doneBatch.value(QStringLiteral("tier")).toString();
      QVariantMap restore;
      for (const QVariant &beforeEntry : batch.beforeValues) {
        const QVariantMap before = beforeEntry.toMap();
        if (before.value(QStringLiteral("tier")).toString() == doneTier)
          restore.insert(before.value(QStringLiteral("key")).toString(),
                         before.value(QStringLiteral("value")));
      }
      if (!restore.isEmpty()) {
        const QVariantMap rollbackResult =
            m_config.applyPresetConfigValues(doneTier, restore);
        if (!rollbackResult.value(QStringLiteral("ok")).toBool()) {
          const QString rbMsg =
              rollbackResult.value(QStringLiteral("message")).toString();
          qWarning() << "DoctorConfigTransaction: rollback failed for tier"
                     << doneTier << rbMsg;
          failedRollbackTiers.append(
              rbMsg.isEmpty() ? doneTier
                              : QStringLiteral("%1 (%2)").arg(doneTier, rbMsg));
        }
      }
    }
    QString detail = applied.value(QStringLiteral("message")).toString();
    if (!failedRollbackTiers.isEmpty()) {
      const QString rbNote =
          QStringLiteral("Rollback failed for tier(s): %1")
              .arg(failedRollbackTiers.join(QStringLiteral(", ")));
      detail = detail.isEmpty() ? rbNote : detail + QStringLiteral("; ") + rbNote;
    }
    const QString kind = applied.value(QStringLiteral("error")).toString();
    const QString failingKey = applied.value(QStringLiteral("key")).toString();
    for (DoctorRowResult &row : results) {
      if (!row.ok)
        continue; // plan-stage refusals keep their own reason
      row.ok = false;
      row.stage = QStringLiteral("commit");
      // Attribute a value rejection to its own row; the rest of the batch
      // was dropped by the atomic refusal either way.
      row.errorKind =
          (kind == QLatin1String("invalid_value")
           && (failingKey.isEmpty() || failingKey == row.key))
              ? kind
              : QStringLiteral("commit_failed");
      row.message = detail;
    }
    return results;
  }

  // Read back what landed (the pipeline may normalize typed/enum values).
  for (DoctorRowResult &row : results) {
    if (!row.ok || row.tier.isEmpty())
      continue;
    row.appliedValue = canonicalValue(
        m_config.effectiveTierValue(row.tier, row.key));
  }
  return results;
}

} // namespace OWzx::Doctor
