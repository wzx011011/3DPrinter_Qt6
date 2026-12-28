#include "core/services/VibeReconstruction.h"
#include "core/ai/LocalAiStore.h"
#include "core/util/RuntimeResources.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <cmath>

namespace OWzx {
namespace {
struct Installation {
#ifdef Q_OS_WIN
  static constexpr auto kVenvPythonSuffix = "/Scripts/python.exe";
#else
  static constexpr auto kVenvPythonSuffix = "/bin/python";
#endif
  QString home = qEnvironmentVariable("OWZX_TRIPOSR_HOME",
                                      QDir::homePath() + QStringLiteral("/.cache/owzx-triposr"));
  QString python = QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv")
      + QLatin1String(kVenvPythonSuffix);
  QString runner;

  Installation()
  {
    const auto managed = LocalAi::defaultRoot() + "/triposr";
    if (!qEnvironmentVariableIsSet("OWZX_TRIPOSR_HOME") && QDir(managed+"/runtime").exists()) {
      home = managed + "/runtime";
      python = managed + QStringLiteral("/venv") + QLatin1String(kVenvPythonSuffix);
    }
    const auto overridePython = qEnvironmentVariable("OWZX_TRIPOSR_PYTHON");
    if (!overridePython.isEmpty()) python = overridePython;
#ifdef Q_OS_WIN
    // Windows builds and installations stage the same resource. A broken
    // installation must never execute a script from the build machine.
    runner = runtimeResources().filePath(QStringLiteral("scripts/cad/vibe_reconstruct.py"));
#else
#ifdef Q_OS_MACOS
    const auto appDir = QCoreApplication::applicationDirPath();
    if (appDir.endsWith(QStringLiteral(".app/Contents/MacOS"))) {
      runner = appDir + QStringLiteral("/../Resources/scripts/cad/vibe_reconstruct.py");
      return;
    }
#endif
#ifdef OWZX_VIBE_RUNNER
    runner = QString::fromUtf8(OWZX_VIBE_RUNNER);
#endif
#endif
  }

  bool ready() const
  {
    if (!QDir::isAbsolutePath(home) || !QDir::isAbsolutePath(runner)
        || !QDir::isAbsolutePath(python) || !QFileInfo(python).isFile()
        || !QFileInfo(python).isExecutable() || !QFileInfo(runner).isFile())
      return false;
    const QDir root(home);
    for (const auto *file : {"ai/torch/__init__.py", "ai/trimesh/__init__.py",
                             "ai/skimage/__init__.py", "ai/transformers/__init__.py",
                             "TripoSR-main/tsr/system.py", "tripo/config.yaml", "tripo/dino.json"})
      if (!QFileInfo(root.filePath(QString::fromLatin1(file))).isFile()) return false;
    return QFileInfo(root.filePath(QStringLiteral("tripo/model.ckpt"))).size() == 1677246742;
  }
};
}

QString reconstructionScripts()
{
  return QFileInfo(Installation().runner).absolutePath();
}

bool reconstructionAvailable()
{
  return Installation().ready();
}

QString reconstructPart(const QString &input, const QString &outputStl, double fitMm,
                        const std::shared_ptr<std::atomic_bool> &cancelled)
{
  const auto stopped = [&] { return cancelled && cancelled->load(); };
  if (stopped()) return QCoreApplication::translate("VibeReconstruction", "重建已取消。");
  const Installation install;
  if (!install.ready()) return QCoreApplication::translate("VibeReconstruction", "请先安装本地 TripoSR 重建环境。");
  const QFileInfo source(input), target(outputStl);
  if (!source.isFile() || !source.isReadable() || source.size() > 64 * 1024 * 1024
      || !std::isfinite(fitMm) || fitMm <= 0 || fitMm > 100000)
    return QCoreApplication::translate("VibeReconstruction", "请检查图片和重建尺寸。");
  QTemporaryDir staging(target.absolutePath() + QStringLiteral("/.vibe-XXXXXX"));
  if (!staging.isValid() || target.exists()) return QCoreApplication::translate("VibeReconstruction", "无法创建重建文件。");
  const QString result = staging.filePath(QStringLiteral("candidate.stl"));

  QProcess process;
  QProcessEnvironment env;
  for (const auto *key : {"HOME", "TMPDIR", "LANG", "SystemRoot", "TEMP", "TMP"})
    if (qEnvironmentVariableIsSet(key))
      env.insert(QString::fromLatin1(key), qEnvironmentVariable(key));
#ifdef Q_OS_WIN
  const QDir system(qEnvironmentVariable("SystemRoot"));
  env.insert(QStringLiteral("PATH"), QDir::toNativeSeparators(system.filePath(QStringLiteral("System32"))
                                                             + QLatin1Char(';') + system.path()));
#else
  env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
#endif
  process.setProcessEnvironment(env);
  process.setWorkingDirectory(install.home);
  process.setStandardInputFile(QProcess::nullDevice());
  process.setStandardOutputFile(QProcess::nullDevice());
  process.setStandardErrorFile(QProcess::nullDevice());
  process.start(install.python, {QStringLiteral("-ISB"), install.runner, install.home,
                                source.absoluteFilePath(), result, QString::number(fitMm, 'g', 15)});
  if (!process.waitForStarted(5000)) return QCoreApplication::translate("VibeReconstruction", "无法启动本地重建进程。");
  QElapsedTimer timer;
  timer.start();
  while (process.state() != QProcess::NotRunning) {
    if (stopped() || timer.hasExpired(300000)) {
      process.kill();
      process.waitForFinished();
      return stopped() ? QCoreApplication::translate("VibeReconstruction", "重建已取消。") : QCoreApplication::translate("VibeReconstruction", "本地重建超时。");
    }
    process.waitForFinished(100);
  }
  if (stopped()) return QCoreApplication::translate("VibeReconstruction", "重建已取消。");
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0
      || QFileInfo(result).size() <= 84)
    return QCoreApplication::translate("VibeReconstruction", "本地重建失败，请检查模型安装，使用透明或白底的单主体 PNG 或 JPEG。");
  if (!QFile::rename(result, target.absoluteFilePath()))
    return QCoreApplication::translate("VibeReconstruction", "无法保存重建文件。");
  return {};
}
}
