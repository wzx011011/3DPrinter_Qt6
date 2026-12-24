#pragma once
#include <QObject>
#include <QVariantList>
#include <QTimer>

// Aligns with upstream MultiMachinePage (3 tabs), MultiMachineManagerPage (device list),
// MultiTaskManagerPage (task sending/sent), and SendMultiMachinePage.
//
// 零假数据生产契约（2026-12 清除）：设备 / 本地任务 / 云端任务表默认全部
// 为空，不再种子演示数据；任务发送不再模拟状态翻转。真实多机数据通道
// 接入后按上游字段填充。

class MultiMachineViewModel : public QObject
{
  Q_OBJECT

  // -- Device Manager tab --
  Q_PROPERTY(int machineCount READ machineCount NOTIFY machinesChanged)
  Q_PROPERTY(int currentPage READ currentPage WRITE setCurrentPage NOTIFY paginationChanged)
  Q_PROPERTY(int totalPages READ totalPages NOTIFY paginationChanged)
  Q_PROPERTY(int pageSize READ pageSize CONSTANT)
  Q_PROPERTY(QString selectedCountText READ selectedCountText NOTIFY machinesChanged)
  Q_PROPERTY(bool hasDevices READ hasDevices NOTIFY machinesChanged)
  Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY machinesChanged)
  Q_PROPERTY(int filteredMachineCount READ filteredMachineCount NOTIFY machinesChanged)

  // -- Sort direction indicators (aligns with upstream toolbar_double_directional_arrow) --
  Q_PROPERTY(int sortField READ sortField NOTIFY sortChanged)
  Q_PROPERTY(bool sortAsc READ sortAsc NOTIFY sortChanged)

  // -- Task Sending tab --
  Q_PROPERTY(int localTaskCount READ localTaskCount NOTIFY localTasksChanged)
  Q_PROPERTY(bool hasLocalTasks READ hasLocalTasks NOTIFY localTasksChanged)
  Q_PROPERTY(int localSelectedCount READ localSelectedCount NOTIFY localTasksChanged)

  // -- Task Sent tab --
  Q_PROPERTY(int cloudTaskCount READ cloudTaskCount NOTIFY cloudTasksChanged)
  Q_PROPERTY(bool hasCloudTasks READ hasCloudTasks NOTIFY cloudTasksChanged)
  Q_PROPERTY(int cloudSelectedCount READ cloudSelectedCount NOTIFY cloudTasksChanged)
  Q_PROPERTY(int cloudCurrentPage READ cloudCurrentPage WRITE setCloudCurrentPage NOTIFY cloudPaginationChanged)
  Q_PROPERTY(int cloudTotalPages READ cloudTotalPages NOTIFY cloudPaginationChanged)
  // M2.5/G3 fix (2026-10-14, Qt 6.12): property twin REQUIRED for
  // pagedCloudTaskCount. MultiMachinePage.qml:1018 binds `model:
  // _vm.pagedCloudTaskCount` bare (same idiom as `model: _vm.machineCount`
  // at :312); with only a Q_INVOKABLE that is a method reference, and Qt 6.12
  // rejects assigning a function to a non-var property ("Unable to assign a
  // function..."), which failed QmlSmokeTests::pagesInstantiate.
  // NOTIFY cloudTasksChanged covers both task-list mutations and page
  // switches (setCloudCurrentPage emits cloudPaginationChanged AND
  // cloudTasksChanged, MultiMachineViewModel.cpp:343-344).
  Q_PROPERTY(int pagedCloudTaskCount READ pagedCloudTaskCount NOTIFY cloudTasksChanged)

public:
  explicit MultiMachineViewModel(QObject *parent = nullptr);

  // ── Device Manager accessors (Q_INVOKABLE for QML safety) ──
  Q_INVOKABLE int machineCount() const;
  Q_INVOKABLE QString machineName(int i) const;
  Q_INVOKABLE QString machineModel(int i) const;
  Q_INVOKABLE QString machineStatus(int i) const;     // upstream state_device mapped to string
  Q_INVOKABLE int machineStatusInt(int i) const;       // 0-idle 1-finish 2-failed 3-printing 4-pause 5-prepare 6-slicing 7-unknown
  Q_INVOKABLE bool machineOnline(int i) const;
  Q_INVOKABLE bool machineSelected(int i) const;
  Q_INVOKABLE int machineProgress(int i) const;
  Q_INVOKABLE QString machineRemaining(int i) const;
  Q_INVOKABLE QString machineIp(int i) const;
  Q_INVOKABLE QString machineTaskName(int i) const;    // upstream subtask_name / "No task"
  Q_INVOKABLE int machinePageCount() const;            // total device count across pages
  Q_INVOKABLE bool hasDevices() const;
  Q_INVOKABLE int filteredMachineCount() const;
  QString searchText() const;
  void setSearchText(const QString &text);

  // Pagination (aligns with upstream m_current_page / m_total_page)
  int currentPage() const;
  void setCurrentPage(int page);
  int totalPages() const;
  int pageSize() const;
  QString selectedCountText() const;

  // Sort direction (aligns with upstream SortItem big/sortcb toggle)
  int sortField() const;
  bool sortAsc() const;

  // ── Local Task (Task Sending) accessors ──
  Q_INVOKABLE int localTaskCount() const;
  Q_INVOKABLE QString localTaskProjectName(int i) const;
  Q_INVOKABLE QString localTaskDevName(int i) const;
  Q_INVOKABLE int localTaskStatus(int i) const;        // 0-pending 1-sending 2-finish 3-cancel 4-failed 5-printing 6-success 7-removed 8-idle
  Q_INVOKABLE QString localTaskStatusText(int i) const;
  Q_INVOKABLE int localTaskProgress(int i) const;
  Q_INVOKABLE QString localTaskSendTime(int i) const;
  Q_INVOKABLE QString localTaskRemaining(int i) const;
  Q_INVOKABLE bool localTaskSelected(int i) const;
  Q_INVOKABLE bool hasLocalTasks() const;
  Q_INVOKABLE int localSelectedCount() const;

  // ── Cloud Task (Task Sent) accessors ──
  Q_INVOKABLE int cloudTaskCount() const;
  Q_INVOKABLE QString cloudTaskProjectName(int i) const;
  Q_INVOKABLE QString cloudTaskDevName(int i) const;
  Q_INVOKABLE int cloudTaskStatus(int i) const;        // 0-printing 1-finish 2-failed
  Q_INVOKABLE QString cloudTaskStatusText(int i) const;
  Q_INVOKABLE int cloudTaskProgress(int i) const;
  Q_INVOKABLE QString cloudTaskSendTime(int i) const;
  Q_INVOKABLE QString cloudTaskRemaining(int i) const;
  Q_INVOKABLE bool hasCloudTasks() const;
  Q_INVOKABLE bool cloudTaskSelected(int i) const;
  Q_INVOKABLE int cloudSelectedCount() const;

  // Cloud task pagination (aligns with upstream CloudTaskManagerPage m_count_page_item=10)
  int cloudCurrentPage() const;
  void setCloudCurrentPage(int page);
  int cloudTotalPages() const;

  // Cloud task filtered accessors (page-aware)
  Q_INVOKABLE int pagedCloudTaskCount() const;
  Q_INVOKABLE QString pagedCloudTaskProjectName(int i) const;
  Q_INVOKABLE QString pagedCloudTaskDevName(int i) const;
  Q_INVOKABLE int pagedCloudTaskStatus(int i) const;
  Q_INVOKABLE QString pagedCloudTaskStatusText(int i) const;
  Q_INVOKABLE int pagedCloudTaskProgress(int i) const;
  Q_INVOKABLE QString pagedCloudTaskSendTime(int i) const;
  Q_INVOKABLE QString pagedCloudTaskRemaining(int i) const;
  Q_INVOKABLE bool pagedCloudTaskSelected(int i) const;

  // ── Device actions (aligns with upstream MultiMachineItem EVT_MULTI_DEVICE_VIEW) ──
  Q_INVOKABLE void viewMachine(int index);

  // ── Local Task actions (aligns with upstream LocalTaskManagerPage) ──
  Q_INVOKABLE void selectLocalTask(int index);
  Q_INVOKABLE void cancelLocalTask(int index);           // per-task Cancel (aligns with MultiTaskItem::onCancel)
  Q_INVOKABLE void stopAllLocalTasks();                  // aligns with btn_stop_all

  // ── Cloud Task actions (aligns with upstream CloudTaskManagerPage) ──
  Q_INVOKABLE void selectCloudTask(int index);           // checkbox selection (aligns with EVT_MULTI_DEVICE_SELECTED)
  Q_INVOKABLE void pauseCloudTask(int index);            // aligns with MultiTaskItem::onPause
  Q_INVOKABLE void resumeCloudTask(int index);           // aligns with MultiTaskItem::onResume
  Q_INVOKABLE void stopCloudTask(int index);             // per-task Stop (aligns with MultiTaskItem::onStop)
  Q_INVOKABLE void pauseAllCloudTasks();                 // aligns with btn_pause_all
  Q_INVOKABLE void resumeAllCloudTasks();                // aligns with btn_continue_all
  Q_INVOKABLE void stopAllCloudTasks();                  // aligns with btn_stop_all

  // ── Device management (aligns with upstream MultiMachinePickPage "Edit Printers") ──
  Q_INVOKABLE void editPrinters();
  Q_INVOKABLE void addDevice();
  Q_INVOKABLE void removeDevice(int index);
  Q_INVOKABLE void refreshMachines();

  // ── Batch operations (对齐上游 SendMultiMachinePage / LocalTaskManagerPage / MultiMachineManagerPage) ──
  /// 批量发送任务到所有在线设备（对齐上游 SendMultiMachinePage send all）
  Q_INVOKABLE void sendAllTasksToDevice();
  /// 重试失败任务（对齐上游 LocalTaskManagerPage retry）
  Q_INVOKABLE void retryFailedTask(int index);
  /// 编辑设备名称（对齐上游 MultiMachineManagerPage rename）
  Q_INVOKABLE void setMachineName(int index, const QString &name);
  /// 刷新连接状态
  Q_INVOKABLE void refreshConnectionStatus();

  // ── Sort (aligns with upstream SortItem) ──
  Q_INVOKABLE void sortDevicesByName();    // toggles ascending/descending
  Q_INVOKABLE void sortDevicesByStatus();  // toggles ascending/descending
  Q_INVOKABLE void sortDevicesByProgress(); // toggles ascending/descending
  Q_INVOKABLE void sortDevicesByTaskName(); // toggles ascending/descending
  /// Current sort field: 0=none 1=name 2=status 3=progress 4=taskName
  Q_PROPERTY(int currentSortField READ currentSortField NOTIFY machinesChanged)
  Q_PROPERTY(bool currentSortAsc READ currentSortAsc NOTIFY machinesChanged)
  int currentSortField() const { return m_sortField; }
  bool currentSortAsc() const;

  // ── Send task to device (对齐上游 SendMultiMachinePage / MultiMachinePickPage) ──
  // M2.5/G3 fix (2026-10-14, Qt 6.12): property twin REQUIRED — the QML binds
  // `onlineMachineCount` bare (MultiMachinePage.qml:1476 model, :675/:692
  // visible comparisons); with only a Q_INVOKABLE that is a method reference,
  // and Qt 6.12 rejects assigning a function to a non-var property. NOTIFY
  // machinesChanged = the 2s refresh timer's signal, so the bindings stay
  // live (upstream m_refresh_timer semantics).
  Q_PROPERTY(int onlineMachineCount READ onlineMachineCount NOTIFY machinesChanged)
  Q_INVOKABLE int onlineMachineCount() const;
  Q_INVOKABLE QString onlineMachineName(int i) const;
  Q_INVOKABLE bool sendTaskToDevice(int localTaskIndex, int onlineMachineIndex);

  // ── Timer-based refresh (aligns with upstream m_refresh_timer 2s) ──
  Q_INVOKABLE void startRefreshTimer();
  Q_INVOKABLE void stopRefreshTimer();

signals:
  void machinesChanged();
  void paginationChanged();
  void localTasksChanged();
  void cloudTasksChanged();
  void cloudPaginationChanged();
  void sortChanged();
  /// Requests the application shell to show this device in Monitor.
  void deviceViewRequested(const QString &ip, const QString &name, const QString &model);
  void messageRequested(QString text);

private:
  // Machine data stored as structs (avoids QVariantList V4 GC crash)
  struct MachineEntry {
    QString name, model, status, remaining, ip, taskName, sendTime;
    bool online;
    int statusInt;   // 0-idle 1-finish 2-failed 3-printing 4-pause 5-prepare 6-slicing 7-unknown
    int progress;
    bool filteredIn = true;  // search filter state
  };
  QList<MachineEntry> m_machineEntries;

  // Local task data (aligns with upstream MultiTaskItem m_task_type=0)
  struct LocalTaskEntry {
    QString projectName, devName, sendTime, remaining;
    int status;     // 0-pending 1-sending 2-finish 3-cancel 4-failed 5-printing 6-success 7-removed 8-idle
    int progress;
    bool selected;
  };
  QList<LocalTaskEntry> m_localTasks;

  // Cloud task data (aligns with upstream MultiTaskItem m_task_type=1)
  struct CloudTaskEntry {
    QString projectName, devName, sendTime, remaining;
    int status;     // 0-printing 1-finish 2-failed
    int progress;
    bool selected;
  };
  QList<CloudTaskEntry> m_cloudTasks;

  // Device pagination
  int m_currentPage = 0;
  static const int m_pageSize = 10;

  // Cloud task pagination (aligns with upstream CloudTaskManagerPage m_count_page_item=10)
  int m_cloudCurrentPage = 0;
  static const int m_cloudPageSize = 10;

  // Sort state
  bool m_sortNameAsc = true;
  bool m_sortStatusAsc = true;
  int m_sortField = 0;  // 0=none 1=name 2=status 3=progress 4=taskName
  bool m_sortProgressAsc = true;
  bool m_sortTaskNameAsc = true;

  // Search/filter (aligns with upstream selected_machines / search)
  QString m_searchText;

  // Refresh timer (aligns with upstream m_refresh_timer 2s in
  // MultiMachinePage::Show). Inert until a real fleet data source lands.
  QTimer m_refreshTimer;

  void recomputePagination();
  void recomputeCloudPagination();
  int machineIndex(int row) const;
  const MachineEntry *filteredMachineAt(int row) const;
  void applySearchFilter();
  friend class ViewModelSmokeTests;
  friend class QmlInteractiveUiTests;
};
