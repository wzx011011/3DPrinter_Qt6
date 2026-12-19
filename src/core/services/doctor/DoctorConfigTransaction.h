#pragma once

#include <QHash>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVector>

class ConfigViewModel;
class ConfigOptionModel;

namespace OWzx::Doctor
{

// DoctorConfigTransaction — the ONE write path for slice-doctor proposed
// parameter changes (切片医生参数变更事务).
//
// Contract (replaces the former per-item set_config_value loop):
//   1. 显式确认  The caller (AiSliceDoctorCard) only ever applies rows the
//      user explicitly checked; nothing here writes without that call.
//   2. 重验上下文 plan() resolves every key's owning tier against the live
//      option models and re-reads the EFFECTIVE value. A row whose live value
//      no longer matches the baseline captured when the card opened is
//      stale and refuses the batch (卡片过期).
//   3. 原子校验 + 原子回滚 Each tier group commits through
//      ConfigViewModel::applyPresetConfigValues (the upstream
//      Tab::apply_preset_config_values two-phase port: whole-batch validate,
//      all-or-nothing write, snapshot restore on failure). A later tier
//      failing rolls the earlier tiers back through the pre-batch values, so
//      a mixed printer/filament/print batch never lands half-applied
//      (部分无效输入 → 整批拒绝，失败原子回滚).
//   4. 单步撤销 The committed plan carries the pre-batch effective values;
//      undo re-runs plan()+commit() with those values (baselines = the
//      applied values), so the whole batch reverts in ONE step and a moved
//      context refuses honestly instead of stomping newer edits.
//
// The transaction only reads ConfigViewModel's public API. It never touches
// disk, presets stores or the scene, and it is GUI-thread only (its backend
// is). All user-facing text is composed by the caller from the structured
// error kinds, keeping this module locale-free.

// One reviewed row of a slice_doctor confirmation card.
struct DoctorChange
{
  int index = -1;        ///< row index on the card (echoed back)
  QString key;           ///< config key
  QString suggested;     ///< proposed value (string form, pipeline-validated)
  QString baseline;      ///< canonical live value at card-open time ("" = unverified)
};

// Per-row outcome of plan() (and the base of commit()'s results).
struct DoctorRowResult
{
  int index = -1;
  QString key;
  QString tier;         ///< owning preset tier ("printer"/"filament"/"print"); empty when unresolved
  bool ok = false;
  QString stage;        ///< "context" (plan refused) | "commit" (write/rollback refused)
  /// Stable kind for caller-side localization:
  /// unknown_key | readonly_key | unverified | stale_baseline |
  /// invalid_value | commit_failed
  QString errorKind;
  /// Pipeline-provided detail (may be English); the caller localizes the kind.
  QString message;
  QString liveValue;    ///< canonical live value at plan time ("" when unresolved)
  QString appliedValue; ///< canonical value read back after a successful commit
  /// Non-fatal note (e.g. an object/plate scope override shadows the global
  /// write); the row still applies.
  QString warning;
};

// Cross-tier batch plan. ok=false => nothing to commit, every row carries its
// refusal. ok=true => tierWrites/beforeValues drive commit() and undo.
struct DoctorBatchPlan
{
  bool ok = false;
  QVector<DoctorRowResult> rows; ///< one per input row, in input order
  /// [{tier, values(QVariantMap key->suggested)}] — committed per tier.
  QVariantList tierWrites;
  /// [{tier, key, value}] — effective pre-batch values of every planned key
  /// (the single-step undo payload).
  QVariantList beforeValues;
};

class DoctorConfigTransaction
{
public:
  explicit DoctorConfigTransaction(ConfigViewModel &config);

  // Phase 1: resolve tiers, re-validate every row against the live context.
  // NEVER writes. Refuses the whole batch when any row fails (atomicity).
  DoctorBatchPlan plan(const QVector<DoctorChange> &changes) const;

  // Phase 2: commit every tier group atomically. A failing tier rolls the
  // already-committed tiers back to beforeValues through the same write
  // path; the returned rows then all carry stage="commit" refusals.
  QVector<DoctorRowResult> commit(const DoctorBatchPlan &batch) const;

  // Static helpers shared with card construction (AiViewModel):
  // owning tier of `key` ("" when no option model owns it), and the stable
  // canonical text of a config value used for baseline comparisons.
  static QString tierForKey(ConfigViewModel &config, const QString &key);
  static QString canonicalValue(const QVariant &value);

private:
  static ConfigOptionModel *optionModelForTier(ConfigViewModel &config,
                                               const QString &tier);

  ConfigViewModel &m_config;
};

} // namespace OWzx::Doctor
