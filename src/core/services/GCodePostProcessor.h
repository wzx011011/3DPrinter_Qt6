#pragma once

#include <atomic>
#include <QHash>
#include <QString>
#include <QStringList>

namespace OWzx
{

/// Batch 4A: outcome of a `post_process` script run against an exported
/// G-code file. `ok` is false when any script failed (non-zero exit, missing
/// interpreter/script or the G-code vanished); `error` then carries the
/// upstream-shaped message (script + path + exit code + stderr).
struct GCodePostProcessOutcome
{
  bool ok = false;
  bool ranScripts = false;  // false = no scripts configured (caller no-op)
  QString error;
};

/// Batch 4A: executes configured `post_process` scripts on an exported
/// G-code file, mirroring upstream run_post_process_scripts_impl
/// (slic3r/GUI/PostProcessor.cpp:348-520) for the script (non-plugin) arm:
///  - scripts are the `post_process` config values, split on CRLF and
///    trimmed; empty lines are skipped (upstream :425-430);
///  - each script runs through the user's shell with the G-code path as the
///    single quoted argument (POSIX run_script, PostProcessor.cpp:194-225);
///  - SLIC3R_* environment variables carry the resolved print config
///    (DynamicPrintConfig::setenv_, Config.cpp:811) plus SLIC3R_PP_HOST /
///    SLIC3R_PP_OUTPUT_NAME (PostProcessor.cpp:416-421). Unlike upstream the
///    environment is applied per child process (QProcess::setEnvironment)
///    instead of mutating the process environment, so concurrent exports
///    cannot clobber each other's snapshot;
///  - a non-zero exit or a vanished G-code file fails the export cleanly
///    (upstream throws RuntimeError -> ExportError); the caller owns the
///    destination cleanup.
/// Pure value I/O (QProcess + file reads) — safe off the GUI thread, which is
/// how SliceService's QtConcurrent export worker calls it (upstream runs the
/// same work inside BackgroundSlicingProcess::finalize_gcode, on the slicing
/// worker).
class GCodePostProcessor
{
public:
  /// Runs `scripts` against `gcodePath` in place. `env` carries the
  /// SLIC3R_* snapshot captured at slice time; SLIC3R_PP_OUTPUT_NAME is
  /// filled here from the target path when the caller did not provide one.
  static GCodePostProcessOutcome runScripts(const QStringList &scripts,
                                            const QString &gcodePath,
                                            const QHash<QString, QString> &env,
                                            const QString &host = QStringLiteral("File"),
                                            const QString &outputName = QString(),
                                            const std::atomic_bool *cancel = nullptr);

  /// Upstream run_script POSIX arm (PostProcessor.cpp:194-225): executes
  /// `script` through the user's shell ($SHELL, fallback /bin/sh) with the
  /// single-quoted `gcodePath` argument. Returns the exit code; `stdErr`
  /// collects the child's stderr.
  static int runScript(const QString &script, const QString &gcodePath,
                       QString &stdErr, const QHash<QString, QString> &env,
                       const std::atomic_bool *cancel = nullptr);
};

} // namespace OWzx
