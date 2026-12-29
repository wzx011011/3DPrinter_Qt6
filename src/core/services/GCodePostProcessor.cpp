#include "GCodePostProcessor.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#ifndef Q_OS_WIN
#include <signal.h>
#include <unistd.h>
#endif

namespace OWzx
{

namespace
{

#ifndef Q_OS_WIN
QString quotedGcodePath(const QString &path)
{
  // Upstream POSIX quoting (PostProcessor.cpp:205-212): single-quote the
  // argument and escape embedded single quotes the POSIX way.
  QString out = QStringLiteral("'");
  for (const QChar ch : path)
  {
    if (ch == QLatin1Char('\''))
      out += QStringLiteral("'\\''");
    else
      out += ch;
  }
  out += QLatin1Char('\'');
  return out;
}

QString userShell()
{
  // Upstream run_script: $SHELL with the /bin/sh fallback
  // (PostProcessor.cpp:196-202).
  const QString shell = qEnvironmentVariable("SHELL");
  return shell.isEmpty() ? QStringLiteral("/bin/sh") : shell;
}
#endif

} // namespace

int GCodePostProcessor::runScript(const QString &script, const QString &gcodePath,
                                  QString &stdErr, const QHash<QString, QString> &env,
                                  const std::atomic_bool *cancel)
{
  QProcess process;
  // The upstream implementation mutates the process environment once per
  // export; scoping the same variables to the child keeps concurrent export
  // workers isolated while matching the values the script observes.
  QProcessEnvironment processEnv = QProcessEnvironment::systemEnvironment();
  for (auto it = env.constBegin(); it != env.constEnd(); ++it)
    processEnv.insert(it.key(), it.value());
  process.setProcessEnvironment(processEnv);
#ifdef Q_OS_WIN
  // Windows cmd.exe /d /c strips one outer pair of quotes when the command
  // string begins and ends with '"', allowing both quoted script paths and
  // quoted G-code paths with spaces.
  const QString nativeGcode = QDir::toNativeSeparators(gcodePath);
  const QString cmdSpec = qEnvironmentVariable("COMSPEC");
  process.setProgram(cmdSpec.isEmpty() ? QStringLiteral("cmd.exe") : cmdSpec);
  process.setNativeArguments(
      QStringLiteral("/d /c \"%1 \"%2\"\"").arg(script, nativeGcode));
#else
  // The shell can fork a script and wait for it. Keep the entire script
  // pipeline in its own group so cancelling the shell also stops the writer.
  if (cancel)
    process.setChildProcessModifier([] {
      if (::setpgid(0, 0) != 0)
        ::_exit(127);
    });
  process.setProgram(userShell());
  process.setArguments({QStringLiteral("-c"),
                        script + QLatin1Char(' ') + quotedGcodePath(gcodePath)});
#endif
  process.setProcessChannelMode(QProcess::SeparateChannels);
  if (cancel && cancel->load())
    return -1;
  process.start();
  if (!process.waitForStarted(10000))
  {
    stdErr = QStringLiteral("Failed to start the shell for the post-processing script");
    return -1;
  }
  constexpr qsizetype kMaxStderrBytes = 1024 * 1024;
  QByteArray stderrBytes;
  auto drainPipes = [&]() {
    (void)process.readAllStandardOutput();
    const QByteArray errChunk = process.readAllStandardError();
    if (!errChunk.isEmpty() && stderrBytes.size() < kMaxStderrBytes) {
      const qsizetype remaining = kMaxStderrBytes - stderrBytes.size();
      stderrBytes.append(errChunk.constData(), qMin(errChunk.size(), remaining));
    }
  };
  // Poll with a short timeout even when cancel is null so stdout/stderr pipes
  // are continuously drained and cannot fill up and deadlock the child.
  while (!process.waitForFinished(50))
  {
    drainPipes();
    if (cancel && cancel->load()) {
#ifndef Q_OS_WIN
      const auto pid = static_cast<pid_t>(process.processId());
      if (pid > 1)
        ::kill(-pid, SIGKILL);
#endif
      process.kill();
      process.waitForFinished(5000);
      drainPipes();
      return -1;
    }
    if (process.error() == QProcess::Timedout && process.state() == QProcess::Running)
      continue;
    stdErr = QStringLiteral("Post-processing script timed out or the shell crashed");
    process.kill();
    process.waitForFinished(5000);
    drainPipes();
    return -1;
  }
  drainPipes();
  stdErr = QString::fromLocal8Bit(stderrBytes);
  if (process.exitStatus() != QProcess::NormalExit)
  {
    if (stdErr.isEmpty())
      stdErr = QStringLiteral("Post-processing script crashed");
    return -1;
  }
  return process.exitCode();
}

GCodePostProcessOutcome GCodePostProcessor::runScripts(const QStringList &scripts,
                                                       const QString &gcodePath,
                                                       const QHash<QString, QString> &env,
                                                       const QString &host,
                                                       const QString &outputName,
                                                       const std::atomic_bool *cancel)
{
  GCodePostProcessOutcome outcome;
  if (gcodePath.isEmpty() || !QFileInfo::exists(gcodePath))
  {
    // Upstream: "Post-processor can't find exported G-code file"
    // (PostProcessor.cpp:398-401).
    outcome.error = QStringLiteral("Post-processor can't find exported G-code file");
    return outcome;
  }

  // Split each configured value on CRLF and trim (upstream :425-430); empty
  // entries are skipped so a config with blank lines stays a no-op.
  QStringList flattened;
  for (const QString &value : scripts)
  {
    const QStringList lines = value.split(QRegularExpression(QStringLiteral("\r\n|\n|\r")));
    for (QString line : lines)
    {
      line = line.trimmed();
      if (!line.isEmpty())
        flattened.append(line);
    }
  }
  if (flattened.isEmpty())
  {
    outcome.ok = true;  // nothing to run — caller keeps the plain export
    return outcome;
  }

  QHash<QString, QString> scriptEnv = env;
  scriptEnv.insert(QStringLiteral("SLIC3R_PP_HOST"), host);
  scriptEnv.insert(QStringLiteral("SLIC3R_PP_OUTPUT_NAME"),
                   outputName.isEmpty() ? gcodePath : outputName);

  outcome.ranScripts = true;
  for (const QString &script : flattened)
  {
    QString stdErr;
    const int result = runScript(script, gcodePath, stdErr, scriptEnv, cancel);
    if (cancel && cancel->load()) {
      outcome.error = QObject::tr("Export cancelled");
      return outcome;
    }
    if (result != 0)
    {
      // Upstream failure message shape (PostProcessor.cpp:437-447).
      outcome.error = stdErr.isEmpty()
          ? QStringLiteral("Post-processing script %1 on file %2 failed.\nError code: %3")
                .arg(script, gcodePath, QString::number(result))
          : QStringLiteral("Post-processing script %1 on file %2 failed.\nError code: %3\nOutput:\n%4")
                .arg(script, gcodePath, QString::number(result), stdErr);
      return outcome;
    }
    if (!QFileInfo::exists(gcodePath))
    {
      // The script renamed/deleted the file instead of editing it in place
      // (upstream :449-465).
      outcome.error =
          QStringLiteral("Post-processing script %1 failed.\n\n"
                         "The post-processing script is expected to change the G-code file %2 in place, but "
                         "the G-code file was deleted and likely saved under a new name.\n"
                         "Please adjust the post-processing script to change the G-code in place and consult "
                         "the manual on how to optionally rename the post-processed G-code file.")
              .arg(script, gcodePath);
      return outcome;
    }
  }
  outcome.ok = true;
  return outcome;
}

} // namespace OWzx
