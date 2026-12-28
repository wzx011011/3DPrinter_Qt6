#include "core/ai/LocalAiStore.h"
#include "core/services/CadSandboxRunner.h"
#include "core/services/CadProjectPersistence.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace OWzx {
namespace CadSandbox {

namespace {

/// RAII guard removing the per-run scratch directory unless disarmed.
/// Guarantees deterministic cleanup on every failure path (environment
/// error, spawn failure, timeout, unparsable payload); success keeps the
/// directory because the reported .step/.stl artifacts live in it.
class RunDirGuard {
 public:
  explicit RunDirGuard(const QString &dir) : dir_(dir) {}
  RunDirGuard(const RunDirGuard &) = delete;
  RunDirGuard &operator=(const RunDirGuard &) = delete;
  ~RunDirGuard() {
    if (keep_ || dir_.isEmpty())
      return;
    QDir(dir_).removeRecursively();
  }
  void keep() { keep_ = true; }

 private:
  QString dir_;
  bool keep_ = false;
};

/// Ensures a timed-out child is fully reaped before the caller inspects
/// partial output: SIGKILL, then bounded waits; QProcess's destructor
/// performs the final blocking reap, so no zombie process can outlive a
/// failed run.
void reapKilledProcess(QProcess &proc) {
  if (proc.state() == QProcess::NotRunning)
    return;
  proc.kill();
  if (!proc.waitForFinished(3000)) {
    proc.kill();
    proc.waitForFinished(5000);
  }
}

// ── OS-enforced sandbox (macOS Seatbelt) ─────────────────────────────────────
//
// Untrusted CAD scripts (AI-generated, user-written, or restored from a 3MF
// project) run as subprocesses. The seatbelt profile is generated per run and
// enforced by the kernel, INDEPENDENT of the in-runner JS/Python guards:
//   - deny-by-default; network* and process-fork denied outright.
//   - process-exec allow-listed to the exact runtime binary (+ /bin/sh, which
//     execs the runtime through the rlimit wrapper; /bin/sh is what /bin/sh
//     itself execs on modern macOS as a bash variant).
//   - file writes confined to the run scratch dir (+ /dev/null); reads
//     allow-listed to the system trees, the runtime's Mach-O dependency
//     closure, the runner script dir, node_modules / venv, and the scratch.
//   - child environment is a fresh whitelist (credentials, proxy tokens,
//     DYLD_*/NODE_OPTIONS and every other inherited variable are stripped).
//   - kernel rlimits (fsize / cpu / nofile) are applied by a trusted /bin/sh
//     wrapper before the runtime starts (defense in depth; python re-applies
//     them in-process).
// sandbox-exec execs the wrapper in place (no intermediate parent), so the
// caller's kill/reap fuse reaches the sandboxed process directly.
//
// When the OS sandbox is unavailable, there is NO unsandboxed fallback:
// runSandboxProcess() refuses before starting any child, and the existing
// model geometry is preserved.

// SEATBELT-PROFILE-TEMPLATE-BEGIN — single source of truth. The dedicated
// policy test (scripts/cad/verify_sandbox_policy.sh) extracts this block with
// sed and exercises the same rules; keep any change in sync there.
// Placeholders: @EXEC_ALLOW@ / @READ_ALLOW@ (newline-joined rule bodies
// generated per run) and @OUT_DIR@.
constexpr char kSandboxProfileTemplate[] = R"OWZXSB(
(version 1)
(deny default)
(deny network*)
(allow process-exec
@EXEC_ALLOW@)
(deny process-fork)
(allow file-read-data
@READ_ALLOW@)
(allow file-read-data (literal "/"))
(allow file-read-metadata)
(allow sysctl-read)
(allow file-write*
  (subpath "@OUT_DIR@")
  (literal "/dev/null"))
)OWZXSB";
// SEATBELT-PROFILE-TEMPLATE-END

// SEATBELT-WRAPPER-TEMPLATE-BEGIN — trusted /bin/sh payload; applies kernel
// rlimits from the whitelist environment, then execs the runtime in place.
constexpr char kSandboxWrapperTemplate[] = R"OWZXWRAP(#!/bin/sh
# OWzx CAD sandbox: kernel rlimit caps before the runtime starts.
[ -n "$OWZX_RLIMIT_FSIZE_BYTES" ] && ulimit -f $(( OWZX_RLIMIT_FSIZE_BYTES / 512 )) 2>/dev/null || true
[ -n "$OWZX_RLIMIT_CPU_SECONDS" ] && ulimit -t "$OWZX_RLIMIT_CPU_SECONDS" 2>/dev/null || true
[ -n "$OWZX_RLIMIT_NOFILE" ] && ulimit -n "$OWZX_RLIMIT_NOFILE" 2>/dev/null || true
exec "$@"
)OWZXWRAP";
// SEATBELT-WRAPPER-TEMPLATE-END

constexpr qint64 kMaxMachOParseBytes = 128 * 1024 * 1024;

struct SandboxAvailability {
  bool enforced = false;
  QString execPath;
  QString reason;
};

SandboxAvailability probeSandboxAvailability() {
  SandboxAvailability out;
#ifdef Q_OS_MACOS
  QString exe = QStandardPaths::findExecutable(QStringLiteral("sandbox-exec"));
  if (exe.isEmpty())
    exe = QStringLiteral("/usr/bin/sandbox-exec");
  if (!QFileInfo::exists(exe)) {
    out.reason = QStringLiteral(
        "sandbox-exec not found; refusing to run untrusted CAD scripts "
        "without OS-enforced isolation");
    return out;
  }
  QProcess probe;
  probe.setProgram(exe);
  probe.setArguments({QStringLiteral("-p"),
                      QStringLiteral("(version 1)(allow default)"),
                      QStringLiteral("/usr/bin/true")});
  probe.start();
  if (!probe.waitForStarted(3000)) {
    out.reason = QStringLiteral("sandbox-exec probe failed to start: %1")
                     .arg(probe.errorString());
    return out;
  }
  if (!probe.waitForFinished(5000)) {
    probe.kill();
    probe.waitForFinished(2000);
    out.reason = QStringLiteral("sandbox-exec probe timed out");
    return out;
  }
  if (probe.exitCode() != 0) {
    out.reason = QStringLiteral("sandbox-exec probe failed (exit %1)")
                     .arg(probe.exitCode());
    return out;
  }
  out.enforced = true;
  out.execPath = exe;
#else
  out.reason = QStringLiteral(
      "OS-enforced CAD script isolation is only implemented on macOS; "
      "refusing to run untrusted CAD scripts on this platform");
#endif
  return out;
}

const SandboxAvailability &cachedSandboxAvailability() {
  static QMutex mutex;
  static SandboxAvailability cached;
  static bool probed = false;
  QMutexLocker lock(&mutex);
  if (!probed) {
    cached = probeSandboxAvailability();
    probed = true;
  }
  return cached;
}

QString canonicalOrClean(const QString &path) {
  const QString canon = QFileInfo(path).canonicalFilePath();
  return canon.isEmpty() ? QDir::cleanPath(path) : canon;
}

struct MachoInfo {
  QStringList dylibs;
  QStringList rpaths;
};

/// Minimal Mach-O load-command parser (thin 32/64 + fat archives): extracts
/// LC_{LOAD,WEAK,REEXPORT,LAZY_LOAD,UPWARD}_DYLIB names and LC_RPATH entries.
/// Self-contained on purpose — no otool/Xcode-CLT dependency on end-user
/// machines where CAD runs are sandboxed.
bool parseMachOBuffer(const uchar *p, qint64 size, MachoInfo *out,
                      QString *error) {
  if (size < 32) {
    *error = QStringLiteral("file too small to be Mach-O");
    return false;
  }
  auto rd32le = [p](qint64 off) -> quint32 {
    return quint32(p[off]) | quint32(p[off + 1]) << 8 | quint32(p[off + 2]) << 16 |
           quint32(p[off + 3]) << 24;
  };
  const quint32 magic = rd32le(0);
  if (magic == 0xbebafecau) {  // fat header (big-endian on disk)
    const quint32 nfat =
        quint32(p[4]) << 24 | quint32(p[5]) << 16 | quint32(p[6]) << 8 | quint32(p[7]);
    const quint32 count = qMin<quint32>(nfat, 8);
    for (quint32 k = 0; k < count; ++k) {
      const qint64 archBase = 8 + qint64(k) * 20;
      if (archBase + 20 > size)
        break;
      const quint32 archOff = quint32(p[archBase + 8]) << 24 |
                              quint32(p[archBase + 9]) << 16 |
                              quint32(p[archBase + 10]) << 8 | quint32(p[archBase + 11]);
      if (archOff >= quint64(size))
        continue;
      parseMachOBuffer(p + archOff, size - qint64(archOff), out, error);
    }
    return true;
  }
  bool is64 = false;
  qint64 cmdsOff = 0;
  quint32 ncmds = 0;
  quint32 cmdsSize = 0;
  if (magic == 0xfeedfacfu) {  // MH_MAGIC_64
    is64 = true;
    cmdsOff = 32;
    ncmds = rd32le(16);
    cmdsSize = rd32le(20);
  } else if (magic == 0xfeedfaceu) {  // MH_MAGIC_32
    cmdsOff = 28;
    ncmds = rd32le(12);
    cmdsSize = rd32le(16);
  } else {
    *error = QStringLiteral("unsupported Mach-O magic 0x%1").arg(magic, 8, 16, QChar('0'));
    return false;
  }
  if (cmdsOff + qint64(cmdsSize) > size) {
    *error = QStringLiteral("load commands exceed file size");
    return false;
  }
  constexpr quint32 kLoadDylib = 0xc, kWeakDylib = 0x18, kReexportDylib = 0x1f,
                    kLazyLoadDylib = 0x20, kUpwardDylib = 0x23, kRpath = 0x1c;
  qint64 pos = cmdsOff;
  for (quint32 k = 0; k < ncmds && pos + 8 <= size; ++k) {
    const quint32 cmd = rd32le(pos);
    const quint32 cmdSize = rd32le(pos + 4);
    if (cmdSize < 8 || pos + qint64(cmdSize) > size)
      break;
    if (cmd == kLoadDylib || cmd == kWeakDylib || cmd == kReexportDylib ||
        cmd == kLazyLoadDylib || cmd == kUpwardDylib || cmd == kRpath) {
      if (cmdSize >= 12) {
        const quint32 nameOff = rd32le(pos + 8);
        if (nameOff < cmdSize && pos + qint64(nameOff) < size) {
          const char *str = reinterpret_cast<const char *>(p + pos + nameOff);
          const qint64 maxLen = qMin<qint64>(cmdSize - nameOff, 1024);
          QString name = QString::fromUtf8(str, int(qstrnlen(str, maxLen)));
          if (!name.isEmpty()) {
            if (cmd == kRpath)
              out->rpaths << name;
            else
              out->dylibs << name;
          }
        }
      }
    }
    pos += qint64(cmdSize);
  }
  return true;
}

/// BFS over the binary's Mach-O dependency graph; returns canonical DIRS of
/// every non-system dependency binary (the read-allow set for the runtime).
/// System libraries are not enumerated — they ride the fixed system rules.
QStringList machODependencyDirs(const QString &canonicalBinary, QString *error) {
  QStringList dirs;
  QSet<QString> visited;
  QStringList queue {canonicalBinary};
  const QString exeDir = QFileInfo(canonicalBinary).absolutePath();
  while (!queue.isEmpty() && visited.size() < 512) {
    const QString cur = canonicalOrClean(queue.takeFirst());
    if (visited.contains(cur))
      continue;
    visited.insert(cur);
    QFile f(cur);
    if (!f.open(QIODevice::ReadOnly)) {
      if (error && error->isEmpty())
        *error = QStringLiteral("cannot open %1").arg(cur);
      continue;
    }
    const QByteArray data = f.read(kMaxMachOParseBytes);
    MachoInfo info;
    QString parseError;
    if (!parseMachOBuffer(reinterpret_cast<const uchar *>(data.constData()),
                          data.size(), &info, &parseError)) {
      if (error && error->isEmpty())
        *error = QStringLiteral("%1: %2").arg(cur, parseError);
      continue;  // tolerate a leaf the parser cannot read
    }
    const QString dir = QFileInfo(cur).absolutePath();
    if (!dirs.contains(dir))
      dirs << dir;
    QStringList rpaths;
    for (const QString &rp : std::as_const(info.rpaths)) {
      QString resolved = rp;
      resolved.replace(QStringLiteral("@loader_path"), dir);
      resolved.replace(QStringLiteral("@executable_path"), exeDir);
      rpaths << QDir::cleanPath(resolved);
    }
    for (const QString &lib : std::as_const(info.dylibs)) {
      if (lib.startsWith(QLatin1String("/System/")) ||
          lib.startsWith(QLatin1String("/usr/lib/")))
        continue;  // system trees ride the fixed rules
      QString cand;
      if (lib.startsWith(QLatin1String("@rpath/"))) {
        for (const QString &rp : rpaths) {
          const QString tryPath = QDir(rp).filePath(lib.mid(7));
          if (QFileInfo::exists(tryPath)) {
            cand = tryPath;
            break;
          }
        }
      } else if (lib.startsWith(QLatin1String("@executable_path/"))) {
        cand = QDir(exeDir).filePath(lib.mid(17));
      } else if (lib.startsWith(QLatin1String("@loader_path/"))) {
        cand = QDir(dir).filePath(lib.mid(14));
      } else if (lib.startsWith(QLatin1String("/"))) {
        cand = lib;
      } else {
        continue;
      }
      if (!cand.isEmpty() && QFileInfo::exists(cand) && queue.size() < 2048)
        queue << cand;
    }
  }
  return dirs;
}

/// Generates the seatbelt profile + rlimit wrapper for one run into `outDir`.
/// Every allow path is canonicalized (Seatbelt evaluates real paths; symlink
/// forms and un-normalized "bin/../lib" request forms must be covered by the
/// resolved tree). Fails CLOSED with `reason` when assets cannot be produced.
bool buildOsSandboxAssets(const QString &outDirIn, const QString &runtimeExe,
                          const QString &runnerScript,
                          const QString &nodeModulesDir, bool isThreejs,
                          QString *profilePathOut, QString *wrapperPathOut,
                          QString *reason) {
  auto fail = [&](const QString &msg) {
    if (reason)
      *reason = msg;
    return false;
  };
  const QString outDir = canonicalOrClean(outDirIn);
  const QString runtimeCanon = canonicalOrClean(runtimeExe);
  const QString runnerCanon = canonicalOrClean(runnerScript);
  if (outDir.isEmpty() || runtimeCanon.isEmpty() || runnerCanon.isEmpty())
    return fail(QStringLiteral("cannot canonicalize sandbox input paths"));

  // process-exec allow list: the runtime in both its passed and resolved
  // forms (venv python is a symlink chain), plus the sh wrapper binaries.
  QStringList execAllows;
  for (const QString &p : {runtimeExe, runtimeCanon}) {
    const QString lit = canonicalOrClean(p);
    if (!lit.isEmpty() && !execAllows.contains(lit))
      execAllows << lit;
  }
  execAllows << QStringLiteral("/bin/sh") << QStringLiteral("/bin/bash");

  // Fixed system read trees (+ fonts: build123d Text() enumerates them).
  QStringList readDirs = {
      QStringLiteral("/System/Library"),
      QStringLiteral("/System/Volumes/Preboot/Cryptexes"),
      QStringLiteral("/usr/lib"),
      QStringLiteral("/usr/share"),
      QStringLiteral("/usr/bin"),
      QStringLiteral("/bin"),
      QStringLiteral("/sbin"),
      QStringLiteral("/private/var/db/dyld"),
      QStringLiteral("/private/var/db/timezone"),
      QStringLiteral("/private/etc"),
      QStringLiteral("/System/Library/Fonts"),
      QStringLiteral("/Library/Fonts"),
  };
  const QString exeDir = QFileInfo(runtimeCanon).absolutePath();
  readDirs << exeDir << QFileInfo(exeDir).absolutePath();
  // Bundled OpenSSL reads its build-time prefix config (node: openssl.cnf).
  if (runtimeCanon.startsWith(QLatin1String("/opt/homebrew/")))
    readDirs << QStringLiteral("/opt/homebrew/etc");
  // Mach-O dependency closure of the runtime binary.
  QString machError;
  const QStringList depDirs = machODependencyDirs(runtimeCanon, &machError);
  for (const QString &d : depDirs)
    readDirs << d;
  if (isThreejs) {
    if (!nodeModulesDir.isEmpty())
      readDirs << canonicalOrClean(nodeModulesDir);
  } else {
    // Python: the passed runtime may live in a venv whose site-packages and
    // pyvenv.cfg sit outside the resolved base interpreter tree.
    const QString passedDir = QFileInfo(QDir::cleanPath(runtimeExe)).absolutePath();
    const QString passedRoot = QFileInfo(passedDir).absolutePath();
    if (passedDir != exeDir && passedRoot != exeDir) {
      readDirs << passedDir << passedRoot;
    }
  }
  readDirs << QFileInfo(runnerCanon).absolutePath();
  readDirs << outDir;

  QStringList readRules;
  const auto escapeSbpl = [](QString s) -> std::optional<QString> {
    for (QChar ch : s) {
      if (ch.unicode() < 0x20 || ch.unicode() == 0x7f)
        return std::nullopt;
    }
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    s.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return s;
  };
  for (const QString &d : readDirs) {
    if (d.isEmpty())
      continue;
    const auto escaped = escapeSbpl(d);
    if (!escaped)
      return fail(QStringLiteral("invalid control character in sandbox read path"));
    const QString rule = QStringLiteral("  (subpath \"%1\")").arg(*escaped);
    if (!readRules.contains(rule))
      readRules << rule;
  }
  QStringList execRules;
  for (const QString &lit : std::as_const(execAllows)) {
    const auto escaped = escapeSbpl(lit);
    if (!escaped)
      return fail(QStringLiteral("invalid control character in sandbox exec path"));
    execRules << QStringLiteral("  (literal \"%1\")").arg(*escaped);
  }
  const auto escapedOutDir = escapeSbpl(outDir);
  if (!escapedOutDir)
    return fail(QStringLiteral("invalid control character in sandbox output path"));

  QString profile = QString::fromUtf8(kSandboxProfileTemplate);
  profile.replace(QStringLiteral("@EXEC_ALLOW@"), execRules.join(QLatin1Char('\n')));
  profile.replace(QStringLiteral("@READ_ALLOW@"), readRules.join(QLatin1Char('\n')));
  profile.replace(QStringLiteral("@OUT_DIR@"), *escapedOutDir);
  // Placeholder check must match the exact tokens — legal paths may contain
  // '@' (e.g. /opt/homebrew/Cellar/icu4c@79/...).
  if (profile.contains(QLatin1String("@EXEC_ALLOW@")) ||
      profile.contains(QLatin1String("@READ_ALLOW@")) ||
      profile.contains(QLatin1String("@OUT_DIR@")))
    return fail(QStringLiteral("unresolved sandbox profile placeholder"));

  const QString profilePath = QDir(outDir).filePath(QStringLiteral("cad_sandbox.sb"));
  {
    QFile pf(profilePath);
    if (!pf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
      return fail(QStringLiteral("cannot write sandbox profile: %1").arg(profilePath));
    pf.write(profile.toUtf8());
  }
  const QString wrapperPath = QDir(outDir).filePath(QStringLiteral("cad_sandbox_wrap.sh"));
  {
    QFile wf(wrapperPath);
    if (!wf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
      return fail(QStringLiteral("cannot write sandbox wrapper: %1").arg(wrapperPath));
    wf.write(kSandboxWrapperTemplate, qstrlen(kSandboxWrapperTemplate));
  }
  if (profilePathOut)
    *profilePathOut = profilePath;
  if (wrapperPathOut)
    *wrapperPathOut = wrapperPath;
  return true;
}

/// Fresh whitelisted environment for the sandboxed child. NOTHING is copied
/// from the parent environment except locale settings — credentials, tokens,
/// proxy settings, DYLD_*/NODE_OPTIONS-style injection vectors and the rest
/// of the desktop session are stripped by construction.
QProcessEnvironment sandboxChildEnvironment(const QString &outDir, bool isThreejs,
                                            const QString &nodeModulesDir,
                                            int timeoutMs) {
  QProcessEnvironment env;
  for (const char *name : {"LANG", "LC_ALL", "LC_CTYPE"}) {
    const QString value = qEnvironmentVariable(name);
    if (!value.isEmpty())
      env.insert(QLatin1String(name), value);
  }
  env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin:/usr/sbin:/sbin"));
  const QString homeDir = QDir(outDir).filePath(QStringLiteral("home"));
  const QString tmpDir = QDir(outDir).filePath(QStringLiteral("tmp"));
  QDir().mkpath(homeDir);
  QDir().mkpath(tmpDir);
  env.insert(QStringLiteral("HOME"), homeDir);
  env.insert(QStringLiteral("TMPDIR"), tmpDir);
  // Kernel rlimits (applied by the wrapper; python re-applies in-process).
  env.insert(QStringLiteral("OWZX_RLIMIT_FSIZE_BYTES"), QStringLiteral("1073741824"));
  env.insert(QStringLiteral("OWZX_RLIMIT_CPU_SECONDS"),
             QString::number(timeoutMs / 1000 + 10));
  env.insert(QStringLiteral("OWZX_RLIMIT_NOFILE"), QStringLiteral("256"));
  env.insert(QStringLiteral("OWZX_SANDBOX"), QStringLiteral("seatbelt"));
  if (isThreejs) {
    if (!nodeModulesDir.isEmpty())
      env.insert(QStringLiteral("OWZX_THREEJS_NODE_MODULES"), nodeModulesDir);
  } else {
    env.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
  }
  return env;
}

}  // namespace

QString normalizeCadEngine(const QString &engine) {
  return engine.trimmed().compare(QStringLiteral("threejs"), Qt::CaseInsensitive) == 0
             ? QStringLiteral("threejs")
             : QStringLiteral("build123d");
}

bool isOsSandboxEnforced(QString *reason) {
  const SandboxAvailability &availability = cachedSandboxAvailability();
  if (reason)
    *reason = availability.reason;
  return availability.enforced;
}

QString resolveRelativeCadAsset(const QString &explicitPath,
                                const char *envVar,
                                const QString &relPath,
                                const QString &applicationDir) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  if (envVar && *envVar) {
    const QString envVal = qEnvironmentVariable(envVar).trimmed();
    if (!envVal.isEmpty() && QFileInfo::exists(envVal))
      return envVal;
  }

  // The process may be started inside a source tree. Resolve the runner
  // and adjacent node_modules from the installed app before dev paths.
  const QString appDir = applicationDir.isEmpty() ? QCoreApplication::applicationDirPath()
                                                 : applicationDir;
  const QString bundlePath = QDir::cleanPath(appDir + QStringLiteral("/../Resources/") + relPath);
  if (appDir.endsWith(QStringLiteral(".app/Contents/MacOS")) && QFileInfo(bundlePath).isFile())
    return bundlePath;

  const QStringList roots = {appDir, QDir::currentPath()};
  for (const QString &start : roots) {
    if (start.isEmpty())
      continue;
    QDir dir(start);
    for (int depth = 0; depth < 7; ++depth) {
      const QString candidate = dir.filePath(relPath);
      if (QFileInfo::exists(candidate))
        return QDir::cleanPath(candidate);
      if (!dir.cdUp())
        break;
    }
  }

#ifdef OWZX_CAD_SOURCE_DIR
  const QString srcPath = QDir(QStringLiteral(OWZX_CAD_SOURCE_DIR)).filePath(relPath);
  if (QFileInfo::exists(srcPath))
    return QDir::cleanPath(srcPath);
#endif

  return {};
}

bool hasThreejsPackages(const QString &nodeModulesDir) {
  if (nodeModulesDir.isEmpty())
    return false;
  const QDir dir(nodeModulesDir);
  return QFileInfo::exists(dir.filePath(QStringLiteral("three/build/three.module.js"))) &&
         QFileInfo::exists(dir.filePath(QStringLiteral("manifold-3d/manifold.js")));
}

QString resolvePythonExecutable(const QString &explicitPath) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  const QString envPy = qEnvironmentVariable("OWZX_CAD_PYTHON").trimmed();
  if (!envPy.isEmpty() && QFileInfo::exists(envPy))
    return envPy;

  const QString appDir = QCoreApplication::applicationDirPath();
  QStringList candidates = {
#ifdef Q_OS_WIN
      appDir + QStringLiteral("/cad-venv/Scripts/python.exe"),
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/Scripts/python.exe"),
      qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/owzx-cad-venv/Scripts/python.exe"),
#else
      appDir + QStringLiteral("/../Resources/cad-venv/bin/python"),
      appDir + QStringLiteral("/cad-venv/bin/python"),
      OWzx::LocalAi::managedPython(OWzx::LocalAi::defaultRoot()),
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/bin/python"),
      QDir::homePath() + QStringLiteral("/.cache/owzx-cad-venv/bin/python3"),
#endif
  };

  for (const QString &c : candidates) {
    if (!c.isEmpty() && QFileInfo::exists(c))
      return QDir::cleanPath(c);
  }

  const QString py3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
  if (!py3.isEmpty())
    return py3;
  return QStandardPaths::findExecutable(QStringLiteral("python"));
}

QString resolveNodeExecutable(const QString &explicitPath) {
  if (!explicitPath.isEmpty() && QFileInfo::exists(explicitPath))
    return explicitPath;

  const QString envNode = qEnvironmentVariable("OWZX_CAD_NODE").trimmed();
  if (!envNode.isEmpty() && QFileInfo::exists(envNode))
    return envNode;

  const QString appDir = QCoreApplication::applicationDirPath();
  const QStringList candidates = {
#ifdef Q_OS_WIN
      appDir + QStringLiteral("/node.exe"),
      qEnvironmentVariable("ProgramFiles") + QStringLiteral("/nodejs/node.exe"),
      qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/nodejs/node.exe"),
#else
      OWzx::LocalAi::managedNode(OWzx::LocalAi::defaultRoot()),
      appDir + QStringLiteral("/../Resources/node"),
      appDir + QStringLiteral("/node"),
      QStringLiteral("/opt/homebrew/bin/node"),
      QStringLiteral("/usr/local/bin/node"),
#endif
  };
  for (const QString &c : candidates) {
    if (!c.isEmpty() && QFileInfo::exists(c))
      return QDir::cleanPath(c);
  }
  return QStandardPaths::findExecutable(QStringLiteral("node"));
}

QString resolveThreejsNodeModulesDir() {
  QStringList candidates;
  const QString envModules = qEnvironmentVariable("OWZX_THREEJS_NODE_MODULES").trimmed();
  if (!envModules.isEmpty()) {
    candidates << envModules << QDir(envModules).filePath(QStringLiteral("node_modules"));
  }
  const QString envSandboxDir = qEnvironmentVariable("OWZX_THREEJS_SANDBOX_DIR").trimmed();
  if (!envSandboxDir.isEmpty()) {
    candidates << QDir(envSandboxDir).filePath(QStringLiteral("node_modules"));
  }
  candidates << OWzx::LocalAi::defaultRoot() + QStringLiteral("/three/node_modules");
  // Packaged app: the lean three + manifold-3d runtime ships next to the
  // runner script (EmberSlice.app/Contents/Resources/scripts/cad/node_modules)
  // and must win over the shared user cache so the bundle is self-contained.
  const QString runnerScript = resolveRelativeCadAsset(
      QString(), nullptr, QStringLiteral("scripts/cad/run_threejs_sandbox.mjs"));
  if (!runnerScript.isEmpty()) {
    candidates << QDir(QFileInfo(runnerScript).absolutePath())
                      .filePath(QStringLiteral("node_modules"));
  }
  const QString appDir = QCoreApplication::applicationDirPath();
  candidates << QDir::homePath() + QStringLiteral("/.cache/owzx-threejs-sandbox/node_modules")
#ifdef Q_OS_WIN
             << qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/owzx-threejs-sandbox/node_modules")
#endif
             << appDir + QStringLiteral("/threejs-sandbox/node_modules")
             << appDir + QStringLiteral("/../Resources/threejs-sandbox/node_modules");

  for (const QString &c : candidates) {
    const QString cleaned = QDir::cleanPath(c);
    if (hasThreejsPackages(cleaned))
      return cleaned;
  }
  return {};
}

bool checkBuild123dEnvironment(const QString &runnerScript,
                               const QString &pythonExe,
                               bool probeImport, QString *reason) {
  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    if (reason)
      *reason = QStringLiteral("Sandbox runner script not found (scripts/cad/run_build123d_sandbox.py)");
    return false;
  }
  if (pythonExe.isEmpty() || !QFileInfo::exists(pythonExe)) {
    if (reason)
      *reason = QStringLiteral("Python interpreter not found");
    return false;
  }
  if (probeImport) {
    QProcess probe;
    probe.setProgram(pythonExe);
    probe.setArguments({QStringLiteral("-c"), QStringLiteral("import build123d")});
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("build123d package is not installed in %1").arg(pythonExe)
                      : QStringLiteral("build123d import failed in %1: %2").arg(pythonExe, err);
      }
      return false;
    }
  }
  return true;
}

bool checkThreejsEnvironment(const QString &runnerScript,
                             const QString &nodeExe,
                             const QString &nodeModulesDir,
                             bool probeModules, QString *reason) {
  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    if (reason)
      *reason = QStringLiteral("Three.js sandbox runner script not found (scripts/cad/run_threejs_sandbox.mjs)");
    return false;
  }
  if (nodeExe.isEmpty() || !QFileInfo::exists(nodeExe)) {
    if (reason)
      *reason = QStringLiteral("Node.js executable not found");
    return false;
  }
  if (nodeModulesDir.isEmpty()) {
    if (reason)
      *reason = QStringLiteral("three / manifold-3d packages not found in ~/.cache/owzx-threejs-sandbox");
    return false;
  }
  if (probeModules) {
    QProcess probe;
    probe.setProgram(nodeExe);
    probe.setArguments({
        QStringLiteral("--input-type=module"),
        QStringLiteral("-e"),
        QStringLiteral(
            "import path from 'node:path'; import { pathToFileURL } from 'node:url';"
            "const d = process.env.OWZX_THREEJS_NODE_MODULES;"
            "await import(pathToFileURL(path.join(d,'three/build/three.module.js')).href);"
            "const M = (await import(pathToFileURL(path.join(d,'manifold-3d/manifold.js')).href)).default;"
            "const w = await M(); w.setup();"),
    });
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("OWZX_THREEJS_NODE_MODULES"), nodeModulesDir);
    probe.setProcessEnvironment(env);
    probe.start();
    if (!probe.waitForStarted(3000) || !probe.waitForFinished(10000) ||
        probe.exitCode() != 0) {
      if (reason) {
        const QString err = QString::fromUtf8(probe.readAllStandardError()).trimmed();
        *reason = err.isEmpty()
                      ? QStringLiteral("three/manifold-3d probe failed in %1").arg(nodeExe)
                      : QStringLiteral("three/manifold-3d import failed in %1: %2").arg(nodeExe, err);
      }
      return false;
    }
  }
  return true;
}

QString probeBuild123dVersion(const QString &pythonExe) {
  if (pythonExe.isEmpty())
    return {};
  QProcess p;
  p.setProgram(pythonExe);
  p.setArguments({QStringLiteral("-c"),
                  QStringLiteral("import build123d; print(getattr(build123d, '__version__', 'installed'))")});
  p.start();
  if (p.waitForStarted(2000) && p.waitForFinished(5000) && p.exitCode() == 0)
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  return {};
}

void evaluateBedFit(CadGeometryCheck &geo, double bedWidthMm,
                    double bedDepthMm, double bedHeightMm) {
  geo.bedWidthMm = bedWidthMm;
  geo.bedDepthMm = bedDepthMm;
  geo.bedHeightMm = bedHeightMm;
  geo.exceedsBedAxes.clear();
  if (!geo.valid) {
    geo.fitsBed = false;
    return;
  }
  constexpr double kEps = 0.01;
  if (bedWidthMm > 0.0 && double(geo.sizeMm.x()) > bedWidthMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("x"));
  if (bedDepthMm > 0.0 && double(geo.sizeMm.y()) > bedDepthMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("y"));
  if (bedHeightMm > 0.0 && double(geo.sizeMm.z()) > bedHeightMm + kEps)
    geo.exceedsBedAxes.append(QStringLiteral("z"));
  geo.fitsBed = geo.exceedsBedAxes.isEmpty();
}

CadBuildResult runSandboxProcess(const QString &engineRaw,
                                 const QString &runtimeExe,
                                 const QString &runnerScript,
                                 const QString &threejsNodeModules,
                                 const QString &outDir,
                                 const QString &script,
                                 const QString &modelName,
                                 const QVariantMap &paramOverrides,
                                 double stlTolerance,
                                 double stlAngularTolerance,
                                 bool checkOnly,
                                 int timeoutMs,
                                 double bedWidthMm,
                                 double bedDepthMm,
                                 double bedHeightMm,
                                 CadStlFrame stlFrame) {
  const QString engine = normalizeCadEngine(engineRaw);
  const bool isThreejs = (engine == QLatin1String("threejs"));

  CadBuildResult res;
  res.engine = engine;
  res.name = modelName.trimmed().isEmpty() ? QStringLiteral("parametric_part")
                                           : modelName.trimmed();

  QElapsedTimer timer;
  timer.start();

  // Hard contract: no untrusted CAD script runs without OS-enforced
  // isolation. Refuse BEFORE any scratch setup or child process starts;
  // the caller keeps the existing model geometry untouched.
  QString sandboxReason;
  if (!isOsSandboxEnforced(&sandboxReason)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral(
                    "OS-enforced CAD sandbox unavailable (%1); refusing to run "
                    "untrusted script — model geometry is unchanged")
                    .arg(sandboxReason);
    res.stderrOutput = res.error;
    return res;
  }

  if (runnerScript.isEmpty() || !QFileInfo::exists(runnerScript)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("CAD sandbox runner script not found: %1").arg(runnerScript);
    res.stderrOutput = res.error;
    return res;
  }
  if (runtimeExe.isEmpty()) {
    res.errorType = QStringLiteral("environment_error");
    res.error = isThreejs
                    ? QStringLiteral(
                          "Node.js executable not found. Set OWZX_CAD_NODE or install "
                          "Node.js and run scripts/cad/setup_threejs_sandbox.sh.")
                    : QStringLiteral(
                          "Python interpreter with build123d not found. Set OWZX_CAD_PYTHON or "
                          "install build123d into ~/.cache/owzx-cad-venv.");
    res.stderrOutput = res.error;
    return res;
  }
  if (isThreejs && threejsNodeModules.isEmpty()) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral(
        "Three.js / manifold-3d packages not found. Run scripts/cad/setup_threejs_sandbox.sh "
        "or set OWZX_THREEJS_NODE_MODULES.");
    res.stderrOutput = res.error;
    return res;
  }
  if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to create CAD sandbox output directory");
    res.stderrOutput = res.error;
    return res;
  }

  // From here on every failure path deterministically removes the scratch
  // directory; only a successful build keeps it (.step/.stl live inside).
  RunDirGuard outDirGuard(outDir);

  const QString scriptFileName = isThreejs ? QStringLiteral("script.mjs")
                                           : QStringLiteral("script.py");
  const QString scriptPath = QDir(outDir).filePath(scriptFileName);
  {
    QFile sf(scriptPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      res.errorType = QStringLiteral("environment_error");
      res.error = QStringLiteral("Failed to write CAD script file: %1").arg(scriptPath);
      res.stderrOutput = res.error;
      return res;
    }
    sf.write(script.toUtf8());
    sf.close();
  }

  // Per-run OS sandbox assets: Seatbelt profile + rlimit wrapper, written
  // into the (write-allow-listed) scratch dir. Fail closed before spawning.
  QString profilePath;
  QString wrapperPath;
  QString assetReason;
  if (!buildOsSandboxAssets(outDir, runtimeExe, runnerScript,
                            isThreejs ? threejsNodeModules : QString(), isThreejs,
                            &profilePath, &wrapperPath, &assetReason)) {
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to prepare OS sandbox: %1").arg(assetReason);
    res.stderrOutput = res.error;
    return res;
  }

  const QString resultJsonPath = QDir(outDir).filePath(QStringLiteral("cad_result.json"));

  // Use pure ASCII stem on disk so libslic3r/Windows std::string file open
  // paths never stumble over Unicode characters; display name stays UTF-8.
  QStringList childArgs = {
      QStringLiteral("--script"),
      scriptPath,
      QStringLiteral("--out-dir"),
      outDir,
      QStringLiteral("--name"),
      QStringLiteral("part"),
      QStringLiteral("--stl-tolerance"),
      QString::number(stlTolerance, 'f', 6),
      QStringLiteral("--stl-angular-tolerance"),
      QString::number(stlAngularTolerance, 'f', 6),
      QStringLiteral("--result-json"),
      resultJsonPath,
  };
  if (isThreejs)
    childArgs << QStringLiteral("--timeout-ms") << QString::number(timeoutMs);
  if (stlFrame == CadStlFrame::PartLocal)
    childArgs << QStringLiteral("--part-local");
  if (checkOnly)
    childArgs << QStringLiteral("--check-only");

  if (!paramOverrides.isEmpty()) {
    const QString paramsPath = QDir(outDir).filePath(QStringLiteral("params.json"));
    QFile pf(paramsPath);
    if (!pf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      res.errorType = QStringLiteral("environment_error");
      res.error = QStringLiteral("Failed to write CAD parameter file");
      res.stderrOutput = res.error;
      return res;
    }
    pf.write(QJsonDocument(QJsonObject::fromVariantMap(paramOverrides))
                 .toJson(QJsonDocument::Compact));
    pf.close();
    childArgs << QStringLiteral("--params-file") << paramsPath;
  }

  QProcess proc;
  // sandbox-exec applies the seatbelt profile, then EXECS /bin/sh with the
  // rlimit wrapper (no intermediate parent survives); sh execs the runtime in
  // place — the caller's kill/reap fuse therefore reaches the sandboxed
  // process. Going through /bin/sh keeps the wrapper script non-executable.
  proc.setProgram(cachedSandboxAvailability().execPath);
  QStringList args = {QStringLiteral("-f"), profilePath, QStringLiteral("/bin/sh"),
                      wrapperPath, runtimeExe, runnerScript};
  args += childArgs;
  proc.setArguments(args);
  proc.setWorkingDirectory(outDir);
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.setProcessEnvironment(
      sandboxChildEnvironment(outDir, isThreejs, threejsNodeModules, timeoutMs));

  proc.start();
  if (!proc.waitForStarted(5000)) {
    res.elapsedMs = int(timer.elapsed());
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("Failed to start CAD %1 sandbox (%2): %3")
                    .arg(isThreejs ? QStringLiteral("Node.js") : QStringLiteral("Python"),
                         runtimeExe, proc.errorString());
    res.stderrOutput = res.error;
    return res;
  }

  if (!proc.waitForFinished(timeoutMs)) {
    reapKilledProcess(proc);
    res.elapsedMs = int(timer.elapsed());
    res.errorType = QStringLiteral("timeout");
    res.error = QStringLiteral("CAD script execution timed out after %1 ms")
                    .arg(timeoutMs);
    res.stderrOutput = QString::fromUtf8(proc.readAllStandardError());
    if (res.stderrOutput.isEmpty())
      res.stderrOutput = res.error;
    return res;
  }

  res.elapsedMs = int(timer.elapsed());
  const QByteArray rawStdout = proc.readAllStandardOutput();
  const QByteArray rawStderr = proc.readAllStandardError();

  QJsonObject payload;
  QFile rf(resultJsonPath);
  if (rf.open(QIODevice::ReadOnly)) {
    const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll());
    if (doc.isObject())
      payload = doc.object();
    rf.close();
  }
  if (payload.isEmpty() && !rawStdout.trimmed().isEmpty()) {
    const QList<QByteArray> lines = rawStdout.trimmed().split('\n');
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
      const QJsonDocument doc = QJsonDocument::fromJson(it->trimmed());
      if (doc.isObject()) {
        payload = doc.object();
        break;
      }
    }
  }

  if (payload.isEmpty()) {
    res.ok = false;
    res.errorType = QStringLiteral("runtime_error");
    const QString errStr = QString::fromUtf8(rawStderr).trimmed();
    res.stderrOutput = errStr;
    res.stdoutOutput = QString::fromUtf8(rawStdout);
    res.error = errStr.isEmpty()
                    ? QStringLiteral("CAD sandbox exited with code %1 without output")
                          .arg(proc.exitCode())
                    : errStr.left(500);
    return res;
  }

  res.ok = payload.value(QStringLiteral("ok")).toBool(false);
  // An older runner silently ignores unknown switches. Reject its bed-aligned output.
  if (res.ok && stlFrame == CadStlFrame::PartLocal &&
      !payload.value(QStringLiteral("partLocal")).toBool()) {
    res.ok = false;
    res.errorType = QStringLiteral("environment_error");
    res.error = QStringLiteral("CAD runner did not preserve part-local coordinates");
    return res;
  }
  if (payload.contains(QStringLiteral("engine")))
    res.engine = normalizeCadEngine(payload.value(QStringLiteral("engine")).toString(engine));
  res.errorType = payload.value(QStringLiteral("errorType")).toString();
  res.error = payload.value(QStringLiteral("error")).toString();
  res.stderrOutput = payload.value(QStringLiteral("stderr")).toString();
  if (res.stderrOutput.isEmpty() && !rawStderr.isEmpty())
    res.stderrOutput = QString::fromUtf8(rawStderr).trimmed();
  res.stdoutOutput = payload.value(QStringLiteral("stdout")).toString();
  res.errorLine = payload.value(QStringLiteral("errorLine")).toInt(0);
  res.stepPath = payload.value(QStringLiteral("stepPath")).toString();
  res.stlPath = payload.value(QStringLiteral("stlPath")).toString();

  // Enforce strict output-directory containment on every path returned by the
  // sandboxed child process. Reject missing files, symlinks, and any canonical
  // path escaping outDir so the unsandboxed parent cannot be tricked into
  // reading or copying host files.
  const QString canonOutDir = canonicalOrClean(outDir);
  const QString canonPrefix = canonOutDir.endsWith(QLatin1Char('/'))
      ? canonOutDir
      : canonOutDir + QLatin1Char('/');
  auto isContainedOutputPath = [&](const QString &path) -> bool {
    if (path.isEmpty())
      return true;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.isSymLink())
      return false;
    const QString canonPath = info.canonicalFilePath();
    if (canonPath.isEmpty())
      return false;
#ifdef Q_OS_WIN
    return canonPath.startsWith(canonPrefix, Qt::CaseInsensitive);
#else
    return canonPath.startsWith(canonPrefix);
#endif
  };
  auto rejectContainmentViolation = [&](const QString &field, const QString &badPath) -> CadBuildResult {
    res.ok = false;
    res.errorType = QStringLiteral("security_violation");
    res.error = QStringLiteral("CAD sandbox returned %1 outside output directory").arg(field);
    res.securityViolations.append(QStringLiteral("%1=%2").arg(field, badPath));
    res.stepPath.clear();
    res.stlPath.clear();
    res.buildSteps.clear();
    res.colorParts.clear();
    return res;
  };
  if (!isContainedOutputPath(res.stepPath))
    return rejectContainmentViolation(QStringLiteral("stepPath"), res.stepPath);
  if (!isContainedOutputPath(res.stlPath))
    return rejectContainmentViolation(QStringLiteral("stlPath"), res.stlPath);
  res.build123dVersion = payload.value(QStringLiteral("build123dVersion")).toString();
  res.engineVersion = payload.value(QStringLiteral("engineVersion")).toString();
  res.params = payload.value(QStringLiteral("params")).toObject().toVariantMap();

  const QJsonArray violations = payload.value(QStringLiteral("securityViolations")).toArray();
  for (const QJsonValue &v : violations)
    res.securityViolations.append(v.toString());

  const QJsonArray schemaArr = payload.value(QStringLiteral("paramSchema")).toArray();
  for (const QJsonValue &v : schemaArr) {
    if (v.isObject())
      res.paramSchema.append(CadProjectPersistence::parseParamDescriptor(v.toObject()));
  }

  const QJsonArray stepsArr = payload.value(QStringLiteral("buildSteps")).toArray();
  for (const QJsonValue &v : stepsArr) {
    if (!v.isObject())
      continue;
    const QJsonObject so = v.toObject();
    CadBuildStep step;
    step.index = so.value(QStringLiteral("index")).toInt(res.buildSteps.size());
    step.title = so.value(QStringLiteral("title")).toString();
    step.stlPath = so.value(QStringLiteral("stlPath")).toString();
    step.triangleCount = so.value(QStringLiteral("triangleCount")).toInt(0);
    step.volumeCm3 = so.value(QStringLiteral("volumeCm3")).toDouble(0.0);
    step.elapsedMs = so.value(QStringLiteral("elapsedMs")).toInt(0);
    if (!step.stlPath.isEmpty()) {
      if (!isContainedOutputPath(step.stlPath))
        return rejectContainmentViolation(QStringLiteral("buildSteps.stlPath"), step.stlPath);
      res.buildSteps.append(step);
    }
  }

  auto normalizeHexColor = [](const QString &raw) -> QString {
    QString c = raw.trimmed();
    if (c.isEmpty())
      return {};
    if (c.startsWith(QLatin1Char('#')))
      c = c.mid(1);
    if (c.size() == 3) {
      QString expanded;
      expanded.reserve(6);
      for (int i = 0; i < 3; ++i) {
        expanded.append(c[i]);
        expanded.append(c[i]);
      }
      c = expanded;
    } else if (c.size() == 8) {
      c = c.left(6);
    }
    if (c.size() != 6)
      return {};
    for (QChar ch : c) {
      const ushort u = ch.unicode();
      const bool isHex = (u >= '0' && u <= '9') ||
                         (u >= 'a' && u <= 'f') ||
                         (u >= 'A' && u <= 'F');
      if (!isHex)
        return {};
    }
    return QLatin1Char('#') + c.toUpper();
  };

  const QJsonArray colorPartsArr = payload.value(QStringLiteral("colorParts")).toArray();
  for (const QJsonValue &v : colorPartsArr) {
    if (!v.isObject())
      continue;
    const QJsonObject co = v.toObject();
    CadColorPart part;
    part.index = co.value(QStringLiteral("index")).toInt(res.colorParts.size());
    part.name = co.value(QStringLiteral("name")).toString().trimmed();
    if (part.name.isEmpty())
      part.name = QStringLiteral("part_%1").arg(part.index + 1);
    part.color = normalizeHexColor(co.value(QStringLiteral("color")).toString());
    if (part.color.isEmpty())
      part.color = QStringLiteral("#CCCCCC");
    part.stlPath = co.value(QStringLiteral("stlPath")).toString();
    part.triangleCount = co.value(QStringLiteral("triangleCount")).toInt(0);
    part.volumeCm3 = co.value(QStringLiteral("volumeCm3")).toDouble(0.0);
    if (!part.stlPath.isEmpty()) {
      if (!isContainedOutputPath(part.stlPath))
        return rejectContainmentViolation(QStringLiteral("colorParts.stlPath"), part.stlPath);
      res.colorParts.append(std::move(part));
    }
  }

  if (payload.contains(QStringLiteral("geometry"))) {
    res.geometry = CadProjectPersistence::parseGeometryCheck(payload.value(QStringLiteral("geometry")).toObject());
    evaluateBedFit(res.geometry, bedWidthMm, bedDepthMm, bedHeightMm);
  }

  if (!res.ok && res.error.isEmpty())
    res.error = res.stderrOutput.isEmpty() ? QStringLiteral("CAD execution failed") : res.stderrOutput.left(400);

  // Success: the scratch dir holds the .step/.stl artifacts referenced by
  // the result — keep it and hand cleanup responsibility to the caller's
  // work-root lifecycle.
  if (res.ok)
    outDirGuard.keep();
  return res;
}

}  // namespace CadSandbox

}  // namespace OWzx
