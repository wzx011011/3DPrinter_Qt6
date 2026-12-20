#pragma once

// CadSandboxRunner — isolated CAD sandbox subprocess layer for OWzx Slicer.
//
// Owns everything needed to locate and execute the out-of-process CAD
// runtimes (build123d on Python, three.js + manifold-3d on Node.js):
//   - Engine name normalization ("build123d" | "threejs").
//   - Executable / runner-script / node_modules asset resolution
//     (explicit override -> environment variable -> well-known locations).
//   - Environment availability checks and build123d version probes.
//   - runSandboxProcess(): a single isolated QProcess execution with a hard
//     timeout fuse, guaranteed child reaping (no zombie processes survive a
//     failed run), and deterministic temporary-directory cleanup on every
//     failure path (environment error, spawn failure, timeout, unparsable
//     payload). On success the scratch directory is kept because the
//     reported .step/.stl artifacts live in it.
//
// Design constraints (see .codex/rules/core-architecture.md):
//   - Lives in src/core/services; zero dependencies on src/qml_gui.
//   - AI/user scripts never run in-process; all execution is subprocessed.

#include <QString>
#include <QVariantMap>

#include "core/services/CadParametricService.h"

namespace OWzx {

namespace CadSandbox {

/// Maps any engine spelling to "build123d" (default) or "threejs".
QString normalizeCadEngine(const QString &engine);

/// Locates a sandbox asset (runner script etc.): explicit path -> envVar ->
/// macOS bundle Resources -> upward search from the app dir / cwd ->
/// OWZX_CAD_SOURCE_DIR (set by CMake for dev builds).
QString resolveRelativeCadAsset(const QString &explicitPath,
                                const char *envVar,
                                const QString &relPath,
                                const QString &applicationDir = {});

/// True when `nodeModulesDir` contains usable three + manifold-3d packages.
bool hasThreejsPackages(const QString &nodeModulesDir);

/// Python interpreter with build123d: explicit path -> OWZX_CAD_PYTHON ->
/// well-known venv locations -> PATH python3 / python.
QString resolvePythonExecutable(const QString &explicitPath);

/// Node.js runtime: explicit path -> OWZX_CAD_NODE -> well-known locations
/// -> PATH node.
QString resolveNodeExecutable(const QString &explicitPath);

/// Directory holding the three + manifold-3d node packages (empty if absent).
QString resolveThreejsNodeModulesDir();

/// Checks runner script + interpreter existence, optionally probing
/// `import build123d` in a subprocess. Returns false with `reason` filled.
bool checkBuild123dEnvironment(const QString &runnerScript,
                               const QString &pythonExe,
                               bool probeImport, QString *reason);

/// Checks the Node runner script + executable + three/manifold-3d packages,
/// optionally probing an actual module load. Returns false with `reason`.
bool checkThreejsEnvironment(const QString &runnerScript,
                             const QString &nodeExe,
                             const QString &nodeModulesDir,
                             bool probeModules, QString *reason);

/// `import build123d; print(__version__)` probe; empty string on failure.
QString probeBuild123dVersion(const QString &pythonExe);

/// Evaluates bed-fit flags on `geo` against the given bed extents (mm).
void evaluateBedFit(CadGeometryCheck &geo, double bedWidthMm,
                    double bedDepthMm, double bedHeightMm);

/// True when an OS-enforced sandbox can wrap CAD script subprocesses on this
/// platform (macOS: Seatbelt via /usr/bin/sandbox-exec). Cached per process;
/// thread-safe. When false, runSandboxProcess() REFUSES to execute untrusted
/// CAD scripts before any process is started (existing model geometry is
/// untouched) — there is no unsandboxed fallback by design.
bool isOsSandboxEnforced(QString *reason = nullptr);

/// Executes `script` synchronously inside an isolated subprocess with a hard
/// timeout fuse. Writes `script` + params into `outDir`, captures
/// stdout/stderr, parses the runner's cad_result.json into CadBuildResult,
/// and removes `outDir` again on every failure path.
///
/// Isolation layers (in order):
///   1. OS-enforced sandbox: Seatbelt profile generated per run — deny-by-
///      default, network off, fork/exec allow-listed to the runtime binary
///      plus /bin/sh, file writes confined to the scratch out-dir, reads
///      allow-listed to system + runtime dependency trees, credentials
///      stripped from the child environment, and kernel rlimits (fsize/cpu/
///      nofile) applied before the runtime starts.
///   2. In-runner static security scan + restricted execution surface
///      (build123d AST allowlist / three.js vm codegen ban) — first fence
///      for obvious mistakes, never treated as a security boundary.
///   3. Hard wall-clock fuse: kill + guaranteed reap on timeout.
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
                                 CadStlFrame stlFrame = CadStlFrame::PrintBed);

}  // namespace CadSandbox

}  // namespace OWzx
