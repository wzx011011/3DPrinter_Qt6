#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

/// AmsMaterialsViewModel (Phase 201, v5.6 AMS Architecture Cleanup).
///
/// Zero-fake-data production contract (2026-12 purge): the view model holds
/// NO fabricated filament spools. Without a real AMS hardware channel
/// (connected == false, the only state today -- no device data plane feeds
/// AMS slots yet) every slot-facing collection reads back EMPTY and every
/// edit API is a no-op, so AMSSettingsDialog can show its honest
/// "未连接 AMS 硬件设备" disclosure instead of a fabricated 4-slot story.
/// The persisted-edit machinery under the "ams/materials/*" QSettings
/// namespace stays; it only becomes visible once a real AMS channel sets
/// connected.
///
/// Aligns with upstream AMSMaterialsSetting / AMSSetting / AmsMappingPopup
/// data shapes. No network / cloud access.
///
/// Notification model: a single stateChanged signal fans out to every
/// Q_PROPERTY (batch notification, mirrors EditorViewModel convention).
class AmsMaterialsViewModel final : public QObject
{
  Q_OBJECT

  // ── AMS hardware presence ──────────────────────────────────────────
  /// True only when a real AMS hardware channel feeds slot data. Always
  /// false until such a channel lands -- production never fabricates spools.
  Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)

  // ── Slot data (aligns with upstream AMS slot model) ─────────────────
  /// 0 while disconnected (no fabricated slot grid).
  Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
  /// Per-slot hex colors (mock defaults mirror Theme.statusInfo/Error/accent/Warning).
  Q_PROPERTY(QVariantList slotColors READ slotColors NOTIFY stateChanged)
  Q_PROPERTY(QStringList slotNames READ slotNames NOTIFY stateChanged)
  Q_PROPERTY(QStringList slotMaterials READ slotMaterials NOTIFY stateChanged)
  Q_PROPERTY(QVariantList slotAutoSwap READ slotAutoSwap NOTIFY stateChanged)
  Q_PROPERTY(QVariantList remainingPct READ remainingPct NOTIFY stateChanged)
  /// Known material type catalog (selectable in the material combo).
  Q_PROPERTY(QStringList materialTypes READ materialTypes NOTIFY stateChanged)

  // ── Mapping rules (aligns with upstream AmsMappingPopup) ────────────
  Q_PROPERTY(QVariantList mappingRules READ mappingRules NOTIFY stateChanged)
  Q_PROPERTY(int mappingRuleCount READ mappingRuleCount NOTIFY stateChanged)

public:
  explicit AmsMaterialsViewModel(QObject *parent = nullptr);
  ~AmsMaterialsViewModel() override;

  // ── Property getters ───────────────────────────────────────────────
  bool connected() const;
  int slotCount() const;
  QVariantList slotColors() const;
  QStringList slotNames() const;
  QStringList slotMaterials() const;
  QVariantList slotAutoSwap() const;
  QVariantList remainingPct() const;
  QStringList materialTypes() const;
  QVariantList mappingRules() const;
  int mappingRuleCount() const;

  /// Wiring/test seam for the hardware-presence bit: a future device data
  /// plane flips this when real AMS slot data arrives. Emits stateChanged.
  void setConnected(bool connected);

  // ── Edit API (persisted to QSettings on every successful call) ─────
  Q_INVOKABLE void setSlotName(int idx, const QString &name);
  Q_INVOKABLE void setSlotMaterial(int idx, const QString &material);
  Q_INVOKABLE void setSlotAutoSwap(int idx, bool on);
  Q_INVOKABLE void setRemainingPct(int idx, int pct);

  /// Append a mapping rule {slot, extruder, temp}. New rule is persisted.
  Q_INVOKABLE void addMappingRule(int slot, int extruder, int temp);
  /// Remove the mapping rule at idx. Persisted.
  Q_INVOKABLE void removeMappingRule(int idx);

  /// Clear persisted overrides and restore the seeded (connected-state)
  /// slot defaults. Invisible while disconnected.
  Q_INVOKABLE void resetToDefaults();

signals:
  /// Batch notification for every Q_PROPERTY (EditorViewModel convention).
  void stateChanged();

private:
  // Seeded defaults for the CONNECTED state (the persisted-edit baseline).
  void initDefaults();
  // Load persisted overrides from QSettings; fall back to defaults.
  void loadFromSettings();
  // Persist current editable state to QSettings under ams/materials/*.
  void saveToSettings() const;
  // Remove persisted overrides (used by resetToDefaults).
  void clearSettings() const;

  // Fixed catalog (not editable, not persisted).
  QStringList m_defaultSlotColors;
  QStringList m_materialTypes;

  // Editable, persisted slot state (always sized to the connected slot
  // count; reads back empty while disconnected).
  QStringList m_slotNames;
  QStringList m_slotMaterials;
  QList<bool> m_slotAutoSwap;
  QList<int> m_remainingPct;

  // Editable, persisted mapping rules.
  struct MappingRule
  {
    int slot = 0;
    int extruder = 0;
    int temp = 0;
  };
  QList<MappingRule> m_mappingRules;

  // Slot count of the CONNECTED AMS hardware (upstream AMS = 4 slots).
  // Constant after construct; meaningless while disconnected.
  int m_slotCount = 4;

  // AMS hardware presence. Always false until a real device data plane
  // feeds AMS slot data -- production never fabricates spools.
  bool m_connected = false;
};
