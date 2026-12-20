#pragma once

#include "core/services/ColorRecipe.h"

#include <QFuture>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>

class ConfigViewModel;
class EditorViewModel;

// Slot edits, calibration objects and surface paint go through undoable editor commands.
class MixedFilamentEditor final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QVariantMap pool READ pool NOTIFY poolChanged)
  Q_PROPERTY(QVariantMap draft READ draft NOTIFY draftChanged)
  Q_PROPERTY(QVariantMap preview READ preview NOTIFY previewChanged)
  Q_PROPERTY(QVariantMap palette READ palette NOTIFY paletteChanged)
  Q_PROPERTY(QVariantMap search READ search NOTIFY searchChanged)
  Q_PROPERTY(QVariantList candidates READ candidates NOTIFY candidatesChanged)
  Q_PROPERTY(bool stale READ stale NOTIFY staleChanged)

public:
  explicit MixedFilamentEditor(ConfigViewModel *config);
  ~MixedFilamentEditor() override;
  QVariantMap pool() const { return pool_; }
  QVariantMap draft() const;
  QVariantMap preview() const { return preview_; }
  QVariantMap palette() const { return palette_; }
  QVariantMap search() const;
  QVariantList candidates() const { return candidates_; }
  bool stale() const { return stale_; }

  Q_INVOKABLE void begin(QObject *editor, int slot, int source, const QString &target, int objRow);
  Q_INVOKABLE void end();
  Q_INVOKABLE void reloadCatalog();
  Q_INVOKABLE int accept();
  Q_INVOKABLE void setComponent(int row, int id);
  Q_INVOKABLE void setCount(int count);
  Q_INVOKABLE void setPercent(int row, int value);
  Q_INVOKABLE void pick(double x, double y);
  Q_INVOKABLE void chooseSuggestion(int index);
  Q_INVOKABLE void setGradient(bool enabled);
  Q_INVOKABLE void reverseGradient();
  Q_INVOKABLE void resetCurve();
  Q_INVOKABLE int moveAnchor(int index, double x, double y);
  Q_INVOKABLE void removeAnchor(int index);
  Q_INVOKABLE void setPerPart(bool enabled);
  Q_INVOKABLE void setEnableSublayers(bool enabled);
  Q_INVOKABLE void setSample(int percent);
  Q_INVOKABLE void setTarget(const QString &hex);
  Q_INVOKABLE void setMode(int mode);
  Q_INVOKABLE void setMaterial(int index);
  Q_INVOKABLE void setAvailableOnly(bool enabled);
  Q_INVOKABLE void setTolerance(int value);
  Q_INVOKABLE void chooseCandidate(int index);
  Q_INVOKABLE void confirmRolls();
  Q_INVOKABLE void startStudy(bool coupon, bool hybrid);
  Q_INVOKABLE QVariantMap studySample(const QString &batch, const QString &surface,
                                      const QString &sample, const QString &color,
                                      const QString &target, int action);
  Q_INVOKABLE void choosePriority(int priority);
  static double firstNumeric(const QVariant &value, bool requireUniform = false);

  // Used also on physical colour changes. No disk access on the GUI thread.
  QString predictSlot(const QList<int> &ids, const QList<int> &ratios,
                      const QString &mode, QString &source) const;
  void ensureCatalog();
  static QString sourceLabel(const QString &source);

signals:
  void studyFinished(bool applied, const QString &message);
  void poolChanged();
  void draftChanged();
  void previewChanged();
  void paletteChanged();
  void searchChanged();
  void candidatesChanged();
  void staleChanged();

private:
  using Filament = OWzx::ColorRecipe::Filament;
  using Candidate = OWzx::ColorRecipe::Candidate;
  using Catalog = OWzx::ColorRecipe::Catalog;
  using Mode = OWzx::ColorRecipe::Mode;
  using Result = OWzx::ColorRecipe::Result;
  using Prediction = OWzx::ColorRecipe::Prediction;
  using Error = OWzx::ColorRecipe::Error;
  struct Suggestion { QList<int> ids, ratios; };
  friend class ConfigViewModel;
  bool studyAvailable() const;
  quint64 studyGeneration_ = 0;
  bool studying_ = false;
  double nozzle_ = 0;
  QString lastSampleKey_, lastSampleToken_;
  void invalidate();
  void manualEdit();
  bool currentPool() const;
  static QString provenance(OWzx::ColorRecipe::Source source);
  void readPool();
  void changed(bool rebuild = false);
  void rebuildPalette();
  void updatePreview();
  void scheduleSearch();
  void runSearch();
  void present(const Result &result);
  void cancelSearch();
  QString errorText(Error error) const;
  QString validationError() const;
  QString modeKey() const;
  QList<int> pickerWeights(double x, double y) const;
  Prediction predict(const QList<int> &ids, const QList<int> &weights) const;
  int searchMinimum() const;
  bool objCurrent();
  void select(const Suggestion &choice);
  void fail(const QString &message);

  ConfigViewModel *config_;
  QPointer<EditorViewModel> editor_;
  std::optional<Catalog> catalog_;
  bool loading_ = false;
  quint64 load_ = 0, revision_ = 0;
  QTimer debounce_;
  QFuture<Result> pending_;
  bool active_ = false, writing_ = false, stale_ = false, busy_ = false;
  int slot_ = -1, excluded_ = -1, objRow_ = -1;
  QList<Filament> rolls_;
  QStringList materials_, presetNames_;
  QVariantMap pool_, preview_, palette_;
  QList<int> ids_, ratios_;
  bool gradient_ = false, perPart_ = false, reverse_ = false, compatible_ = false;
  bool sublayers_ = false, enable_ = false;
  double height_ = 0, minimum_ = 0;
  int sample_ = 50;
  QVariantList anchors_;
  QString savedSource_, savedRatios_, savedColor_;
  bool manual_ = false, original_ = false, curveEdited_ = false, ratiosEdited_ = false;
  QList<Suggestion> suggestions_;
  Mode mode_ = Mode::Project;
  QString target_, searchError_;
  int material_ = 0, tolerance_ = 2, selected_ = -1;
  bool availableOnly_ = false, limited_ = false;
  QList<Candidate> results_;
  QVariantList candidates_;
};
