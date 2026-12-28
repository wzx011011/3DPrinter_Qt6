#pragma once

#include "MultiViewPackage.h"
#include <QJsonArray>
#include <QPromise>
#include <atomic>
#include <memory>

namespace OWzx::VehicleFit
{
enum class Source { Elevations, ZeekrTemplate };
// Worker only. Input is an immutable snapshot, never a live project or a file picker path.
struct Result {
  MultiView::Result asset;
  double before = 0;
  double after = 0;
  int chosen = 0;
  int attempts = 0;
  QByteArray masterHash;
  QJsonObject observations;
  QJsonArray iou;
  int adjustments = 0;
};

struct ReviewInput {
  Result baseline;
  QString cliPath;
  std::shared_ptr<std::atomic_bool> stop;
  bool requested() const { return bool(stop); }
};

QString interpreter();
void generate(QPromise<Result> &job, MultiView::Views views, QString library, Source source, ReviewInput review);
} // namespace OWzx::VehicleFit
