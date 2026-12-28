#include "VehicleFit.h"
#include "VehicleSolid.h"
#include "VehicleReview.h"
#include "core/rendering/VehiclePreview.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>

namespace OWzx::VehicleFit
{
QString interpreter()
{
#ifdef Q_OS_WIN
  const QString suffix = QStringLiteral("/Scripts/python.exe");
#else
  const QString suffix = QStringLiteral("/bin/python");
#endif
  return qEnvironmentVariable("OWZX_VEHICLE_PYTHON", QDir::homePath() + "/.cache/owzx-vehicle-fit" + suffix);
}

namespace
{
QString tr(const char *s) { return QCoreApplication::translate("OWzx::VehicleFit", s); }

QJsonObject readReport(const QDir &task, const QString &name)
{
  QFile input(task.filePath(name));
  if (!input.open(QIODevice::ReadOnly) || input.size() > 256 * 1024)
    return {};
  return QJsonDocument::fromJson(input.readAll()).object();
}

bool metrics(const QJsonObject &report, Source source, Result &out)
{
  if (source == Source::Elevations) {
    if (!report["template"].isNull() || report["method"] != "measured-sections" ||
        report["observations"].toObject()["axles_mm"].toArray().size() != 2)
      return false;
  } else if (report["template"] != "zeekr-001-plus-v8") {
    return false;
  }
  out.observations = report["observations"].toObject();
  out.iou = report["verified_iou"].toArray();
  const auto applied = report["review"].toObject()["applied"].toObject();
  for (const auto &delta : applied)
    out.adjustments += delta.toDouble() != 0;
  const auto program = report["review"].toObject()["geometry"].toObject();
  for (const auto &list : program)
    out.adjustments += int(list.toArray().size());
  const auto rounds = report["rounds"].toArray();
  const auto measured = report["verified_iou"].toArray();
  out.chosen = report["chosen"].toInt(-1);
  out.attempts = int(rounds.size()) - 1;
  if (out.attempts < 1 || out.attempts > 5 || out.chosen < 0 || out.chosen > out.attempts ||
      measured.size() != 4)
    return false;
  const auto first = rounds.first().toObject()["iou"].toArray();
  const auto selected = rounds[out.chosen].toObject()["iou"].toArray();
  if (first.size() != 4 || selected.size() != 4)
    return false;
  for (int i = 0; i < 4; ++i) {
    const double a = first[i].toDouble(-1), b = measured[i].toDouble(-1);
    if (a < 0 || a > 1 || b < 0 || b > 1 || b + .0011 < a ||
        qAbs(b - selected[i].toDouble(-1)) > .0001)
      return false;
    out.before += a / 4;
    out.after += b / 4;
  }
  return out.after + .00001 >= out.before;
}

// Stage everything under the same volume. Import checks the task hashes, GLB,
// STL and 120 mm bounds. Publish its verified pair and evidence in one rename.
bool publish(const QDir &task, const MultiView::Views &views, const QTemporaryDir &stage,
             const QDir &library, Source source, QPromise<Result> &job, Result &out)
{
  if (!metrics(readReport(task, "fit.json"), source, out))
    return false;
  const auto asset = MultiView::importResult(task.path(), views, stage.filePath("checked"));
  if (!asset.error.isEmpty() || job.isCanceled())
    return false;
  const QDir checked = QFileInfo(asset.path).absoluteDir();
  for (const auto name : {"fit.json", "before.png", "after.png"}) {
    if (!QFile::copy(task.filePath(name), checked.filePath(name)))
      return false;
  }
  const auto preview = [&](const char *name, float yaw, float pitch) {
    return !job.isCanceled() && renderVehicle(asset.master, yaw, pitch).save(checked.filePath(name));
  };
  if (!preview("front.png", 49, 12) || !preview("side.png", 90, 2) || !preview("rear.png", 136, 11))
    return false;
  const QDir dest(library.filePath("Auto-" + checked.dirName()));
  if (job.isCanceled() || !QDir().rename(checked.path(), dest.path()))
    return false;
  out.asset.path = dest.filePath(QFileInfo(asset.path).fileName());
  out.asset.master = dest.filePath(QFileInfo(asset.master).fileName());
  return true;
}
} // namespace

void generate(QPromise<Result> &job, MultiView::Views views, QString library, Source source, ReviewInput review)
{
  const auto fail = [&](const QString &message) {
    Result result;
    result.asset.error = message;
    job.addResult(result);
  };
  const auto runtimeError = tr("未找到可用的车模环境，请按安装说明配置 owzx-vehicle-fit。");
  const auto failure = tr("车模生成或校验失败，请检查建模环境和可用空间。");
  const QString python = interpreter();
  if (!QDir::isAbsolutePath(python) || !QFileInfo(python).isExecutable())
    return fail(runtimeError);
  if (library.isEmpty() || !QDir().mkpath(library))
    return fail(failure);
  QTemporaryDir stage(QDir(library).filePath(".vehicle-XXXXXX"));
  if (!stage.isValid())
    return fail(failure);
  // These are fixed Qt resources in the binary, not scripts from a package,
  // the project, or a user-provided working directory.
  // Do not stage the car-specific generator for reconstruction from images.
  const bool fromViews = source == Source::Elevations;
  QStringList files{"run.py", "contours.py"};
  if (fromViews)
    files << "measurements.py" << "surface.py" << "details.py" << "reconstruction.py"
          << "panel_parts.py" << "landmarks.py" << "sculpt.py" << "sculpt.json";
  else
    files << "fitting.py" << "zeekr_001.py";
  if (review.requested())
    files << "review.py" << "controls.json";
  for (const auto &file : files) {
    if (!QFile::copy(QStringLiteral(":/vehicle/") + file, stage.filePath(file)))
      return fail(failure);
  }
  const auto task = MultiView::exportTask(stage.path(), views);
  if (!task.error.isEmpty())
    return fail(task.error);
  if (job.isCanceled())
    return;
  job.setProgressRange(0, 10);
  const auto unchanged = tr("未找到通过校验的调整，已保留本地版。");
  if (review.requested()) {
    if (!fromViews)
      return fail(failure);
    job.setProgressValueAndText(1, tr("GPT-6.3 Astra Max 正在对比参考图和车模…"));
    const auto status = prepareReview(review, views, QDir(task.path));
    if (job.isCanceled())
      return;
    switch (status) {
    case ReviewStatus::Ready: break;
    case ReviewStatus::Timeout: return fail(tr("Max 复核超时，已保留本地版。"));
    case ReviewStatus::Unavailable: return fail(tr("Max 未返回结果，请检查 Codex 登录、网络和额度。"));
    case ReviewStatus::Invalid: return fail(tr("模型或精修参数校验失败，已保留本地版。"));
    case ReviewStatus::Unchanged: return fail(unchanged);
    }
  }
  QProcess worker;
  worker.setWorkingDirectory(stage.path());
  worker.start(python, {"-I", "-B", stage.filePath("run.py"), task.path,
                        review.requested() ? "--reviewed" : (fromViews ? "--from-views" : "--zeekr-template")});
  if (!worker.waitForStarted(5000))
    return fail(runtimeError);
  QElapsedTimer timer;
  timer.start();
  bool certified = false;
  QByteArray stderrBuf;
  constexpr qsizetype kMaxStderrBytes = 16 * 1024;
  auto drainStderr = [&] {
    const QByteArray chunk = worker.readAllStandardError();
    if (!chunk.isEmpty() && stderrBuf.size() < kMaxStderrBytes)
      stderrBuf.append(chunk.left(kMaxStderrBytes - stderrBuf.size()));
  };
  do {
    if (job.isCanceled() || timer.elapsed() > 120000) {
      worker.kill();
      worker.waitForFinished();
      if (job.isCanceled())
        return;
      return fail(tr("建模超时，已停止。"));
    }
    worker.waitForFinished(80);
    drainStderr();
    while (worker.canReadLine()) {
      const auto status = worker.readLine().trimmed();
      if (status == "build")
        job.setProgressValueAndText(2, tr("正在构建参数化车身…"));
      else if (review.requested() && status.startsWith("trial ") && status.size() == 7 &&
               status.back() >= '1' && status.back() <= '5') {
        const int trial = status.back() - '0';
        const auto text = QCoreApplication::translate("OWzx::VehicleFit", "方案 %1 · 重建并核对局部轮廓");
        job.setProgressValueAndText(2 + trial, text.arg(trial));
      } else if (!review.requested() && status.startsWith("fit ") && status.size() == 5 &&
                 status.back() >= '0' && status.back() <= '5') {
        const int step = status.back() - '0';
        job.setProgressValueAndText(3 + step, step ? tr("第 %1 轮 · 调整并对比四向轮廓").arg(step)
                                                  : tr("正在测量初始轮廓…"));
      } else if (status == "verify" && !certified) {
        job.setProgressValueAndText(9, tr("正在复核网格和尺寸…"));
        const int count = finishSolid(task.path);
        if (count < 0 || job.isCanceled()) {
          worker.kill();
          worker.waitForFinished();
          return fail(failure);
        }
        certified = true;
        worker.write(QByteArray::number(count) + '\n');
        worker.closeWriteChannel();
      }
    }
  } while (worker.state() != QProcess::NotRunning);
  drainStderr();
  if (job.isCanceled())
    return;
  if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0) {
    if (worker.exitStatus() == QProcess::NormalExit) {
      if (worker.exitCode() == 3 && review.requested())
        return fail(unchanged);
      if (worker.exitCode() == 2)
        return fail(tr("视图不符合车模要求。请检查方向、透明背景、完整车轮和取景比例。"));
    }
    if (stderrBuf.contains("ModuleNotFoundError"))
      return fail(runtimeError);
    return fail(failure);
  }
  Result result;
  if (!certified || job.isCanceled())
    return fail(failure);
  result.masterHash = readReport(QDir(task.path), "run.json")["sha256"].toString().toLatin1();
  // An identical proposal must not publish a second asset in the library.
  if (review.requested() && result.masterHash == review.baseline.masterHash)
    return fail(unchanged);
  if (!publish(QDir(task.path), views, stage, QDir(library), source, job, result))
    return fail(failure);
  job.addResult(result);
}
} // namespace OWzx::VehicleFit
