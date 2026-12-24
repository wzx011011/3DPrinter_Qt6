#pragma once

#include <QObject>
#include <QTimer>

class EditorViewModel;
class ProjectService;
class SliceService;

// Lives on the GUI thread. Owns only the debounce, never a model or a second
// copy of a slice result. Eligibility comes from the host's active workspace.
class AutoSliceController final : public QObject
{
public:
  AutoSliceController(EditorViewModel *editor, ProjectService *project,
                      SliceService *slice, QObject *parent);
  void configure(bool enabled, int delayMs);

private:
  void edited(int plateIndex);
  void arm();
  void dispatch();
  void clearPending();
  void cancelBackground();
  int currentKey() const;

  EditorViewModel *const editor_;
  ProjectService *const project_;
  SliceService *const slice_;
  QTimer timer_;
  int pendingKey_ = -1;
  int delayMs_ = 0;
  bool enabled_ = false;
};
