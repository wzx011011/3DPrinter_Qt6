#pragma once

#include <QList>
#include <QPair>
#include <QString>

#include <atomic>
#include <memory>

class ProjectService;

namespace OWzx {

// Capture and publish on the project thread. compute() only touches owned
// data and immutable mesh handles. The same record drives undo and redo.
class MeshRepairTransaction final
{
public:
  using Targets = QList<QPair<int, int>>;

  MeshRepairTransaction(const ProjectService &project, const Targets &targets, bool keepPainting);
  ~MeshRepairTransaction();
  MeshRepairTransaction(const MeshRepairTransaction &) = delete;
  MeshRepairTransaction &operator=(const MeshRepairTransaction &) = delete;

  void compute();
  void cancel() { cancelled_.store(true); }
  bool cancelled() const { return cancelled_.load(); }
  int openEdgesBefore() const;
  bool modified() const;
  bool paintingRemoved() const;

private:
  friend class ::ProjectService;
  bool exchange(ProjectService &project, QList<int> &affectedPlates, QString &error);

  struct State;
  std::unique_ptr<State> state_;
  std::atomic_bool cancelled_{false};
};

} // namespace OWzx
