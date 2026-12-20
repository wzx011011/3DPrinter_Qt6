#pragma once

// SliceDoctorViewModel — 切片医生离线报告的独立存储（职责拆分契约，
// docs/ai-control.md）：
//   * 切前/切后报告是切片域的离线产物，不是对话行：AI 助手的开启/关闭、
//     对话清除、迟到回调都不会写入或清空这里；
//   * SliceDoctorController 在每轮切前体检 + 切后审计齐备时把一张不可变
//     快照卡发布到这里；超过容量上限时最旧的报告滚出；
//   * 读方通过 reportModel（QAbstractListModel，role "entry"）或 reports
//     列表读取，AI 不可用时依旧成立（离线报告独立可读）。
//
// 线程约定：appendReport 仅在 GUI 线程调用（控制器的工作线程完成回调已
// 通过 QFutureWatcher 派发回 GUI 线程）。

#include <QAbstractListModel>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

namespace OWzx
{

// 报告列表模型：一行一份报告快照卡，role "entry" 供 QML 委托直接绑定。
class SliceDoctorReportModel final : public QAbstractListModel
{
  Q_OBJECT

public:
  enum Role {
    EntryRole = Qt::UserRole + 1,
    KindRole,
  };
  Q_ENUM(Role)

  explicit SliceDoctorReportModel(QObject *parent = nullptr);

  /// 旧报告滚出的上限：报告是不可变快照，保留最近若干轮足够回看。
  static constexpr int kMaxReports = 20;

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  int count() const { return entries_.size(); }
  QVariantMap entryAt(int row) const;
  void appendEntry(const QVariantMap &entry);
  bool removePlate(int printIndex);
  void resetEntries(const QList<QVariantMap> &entries);

private:
  QList<QVariantMap> entries_;
};

class SliceDoctorViewModel final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QAbstractListModel *reportModel READ reportModel CONSTANT)
  Q_PROPERTY(QVariantList reports READ reports NOTIFY reportsChanged)
  Q_PROPERTY(int reportCount READ reportCount NOTIFY reportsChanged)

public:
  explicit SliceDoctorViewModel(QObject *parent = nullptr);

  QAbstractListModel *reportModel() const { return model_; }
  QVariantList reports() const;
  int reportCount() const { return model_->count(); }

  /// SliceDoctorController 的一条完成周期（不可变快照卡，kind
  /// "slice_report"）。仅 GUI 线程。
  QString appendReport(const QVariantMap &card);
  void removePlateReports(int printIndex);
  /// 清空离线报告（测试与未来宿主面用；AI 生命周期不调用它）。
  Q_INVOKABLE void clearReports();
  Q_INVOKABLE QVariantMap reportAt(int row) const;

signals:
  /// Also invalidates workers when the visible list is already empty.
  void reportsCleared();
  void reportsChanged();

private:
  // 稳定报告 id（"slice-report-N"）：调用方未携带时在此分配。
  int m_nextReportId = 0;
  SliceDoctorReportModel *model_;
};

} // namespace OWzx
