#pragma once
#include "core/services/MultiViewPackage.h"
#include "core/services/VehicleFit.h"
#include <QFutureWatcher>
#include <QObject>
#include <QUrl>
#include <functional>

class EditorViewModel;
class ProjectService;
namespace OWzx
{
class MultiViewViewModel final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QStringList thumbnails READ thumbnails NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QString message READ message NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString master READ master NOTIFY changed)
  Q_PROPERTY(bool complete READ complete NOTIFY changed)
  Q_PROPERTY(bool vehicleMode READ vehicleMode WRITE setVehicleMode NOTIFY changed)
  Q_PROPERTY(bool useTemplate READ useTemplate WRITE setUseTemplate NOTIFY changed)
  Q_PROPERTY(bool maxAvailable READ maxAvailable NOTIFY changed)
  Q_PROPERTY(bool hasReview READ hasReview NOTIFY changed)
  Q_PROPERTY(bool showReview READ showReview WRITE setShowReview NOTIFY changed)
  Q_PROPERTY(bool fitting READ fitting NOTIFY changed)
  Q_PROPERTY(QList<QUrl> comparisons READ comparisons NOTIFY changed)
  Q_PROPERTY(QString fitProgress READ fitProgress NOTIFY fitProgressChanged)
public:
  MultiViewViewModel(ProjectService *project, EditorViewModel *editor, QObject *parent);
  ~MultiViewViewModel() override;
  bool vehicleMode() const { return vehicleMode_; }
  void setVehicleMode(bool enabled);
  bool useTemplate() const { return source_ == VehicleFit::Source::ZeekrTemplate; }
  void setUseTemplate(bool enabled);
  bool fitting() const { return fit_ != nullptr; }
  QList<QUrl> comparisons() const;
  QString fitProgress() const { return fitProgress_; }
  void configureReview(bool available, const QString &cliPath);
  bool maxAvailable() const { return maxAvailable_; }
  bool hasReview() const { return !reviewed_.asset.master.isEmpty(); }
  bool showReview() const { return showReview_; }
  void setShowReview(bool show);
  Q_INVOKABLE void refineWithMax();
  Q_INVOKABLE void fitVehicle();
  Q_INVOKABLE void cancelFit();
  Q_INVOKABLE void revealResult();
  QStringList thumbnails() const { return thumbs_; }
  bool busy() const { return busy_; }
  QString message() const;
  QString error() const { return error_; }
  QString master() const { return activeAsset().master; }
  bool complete() const { return !thumbs_.contains(QString()); }
  Q_INVOKABLE void open() { emit requested(); }
  Q_INVOKABLE void reset();
  Q_INVOKABLE void selectView(int slot, const QUrl &url);
  Q_INVOKABLE void exportTask(const QUrl &parent);
  Q_INVOKABLE void readResult(const QUrl &folder);
  Q_INVOKABLE void place();
signals:
  void requested();
  void changed();
  void fitProgressChanged();
  void placed();

private:
  enum Operation { Select, Export, Read };
  void run(Operation op, int slot, std::function<MultiView::Result()> job);
  ProjectService *project_;
  EditorViewModel *editor_;
  MultiView::Views views_;
  QStringList thumbs_ = QStringList(4, QString());
  const MultiView::Result &activeAsset() const;
  void clearResults();
  void startFit(VehicleFit::ReviewInput input);
  MultiView::Result external_;
  VehicleFit::Result local_, reviewed_;
  bool maxAvailable_ = false;
  bool showReview_ = false;
  QString cliPath_;
  std::shared_ptr<std::atomic_bool> reviewStop_;
  QString message_, error_;
  bool busy_ = false;
  bool vehicleMode_ = false;
  VehicleFit::Source source_ = VehicleFit::Source::Elevations;
  QString fitProgress_;
  QFutureWatcher<VehicleFit::Result> *fit_ = nullptr;
  QFutureWatcher<MultiView::Result> *opWatcher_ = nullptr;
};
} // namespace OWzx
