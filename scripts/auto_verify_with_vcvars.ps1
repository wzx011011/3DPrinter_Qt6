function Resolve-VcVars64 {
  $candidates = New-Object System.Collections.Generic.List[string]
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path $vswhere) {
    $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null |
      Select-Object -First 1
    if ($LASTEXITCODE -eq 0 -and $installPath) {
      [void]$candidates.Add((Join-Path $installPath 'VC\Auxiliary\Build\vcvars64.bat'))
    }
  }

  foreach ($edition in @('Enterprise', 'Professional', 'Community', 'BuildTools')) {
    [void]$candidates.Add("C:\Program Files\Microsoft Visual Studio\2022\$edition\VC\Auxiliary\Build\vcvars64.bat")
  }
  [void]$candidates.Add('C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat')

  foreach ($candidate in ($candidates | Select-Object -Unique)) {
    if ($candidate -and (Test-Path $candidate)) {
      return $candidate
    }
  }

  return $null
}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path (Join-Path $scriptDir '..')
$buildDir = Join-Path $repoRoot 'build'

$vcvars = Resolve-VcVars64
if (-not $vcvars) {
  Write-Error "vcvars64.bat not found. Install Visual Studio 2022 C++ tools or ensure vswhere can find Microsoft.VisualStudio.Component.VC.Tools.x86.x64."
  exit 1
}

# Sanitize PATH before invoking vcvars64.bat. vcvars is a batch script and
# parses the inherited PATH with weak quoting; entries that contain BOTH spaces
# and parentheses (e.g. "F:\Program Files (x86)\VMware\VMware Workstation\bin")
# break its parser and abort before INCLUDE/LIB are exported, which surfaces as
# C1083 "cannot open <vector>" on the first real C++ compile (libslic3r_cgal).
# Drop only those offending entries; the system PATH itself is left untouched.
$rawPath = $env:PATH
$kept = New-Object System.Collections.Generic.List[string]
$dropped = New-Object System.Collections.Generic.List[string]
foreach ($entry in ($rawPath -split ';')) {
  if ($entry -and ($entry.Contains(' ') -and $entry.Contains('('))) {
    [void]$dropped.Add($entry)
  } else {
    [void]$kept.Add($entry)
  }
}
if ($dropped.Count -gt 0) {
  $env:PATH = ($kept -join ';')
  Write-Host ('[vcvars] Dropped ' + $dropped.Count + ' PATH entr' + $(if ($dropped.Count -eq 1) { 'y' } else { 'ies' }) + ' with spaces+parens that break vcvars64.bat batch parsing:') -ForegroundColor Yellow
  foreach ($d in $dropped) { Write-Host ('[vcvars]   - ' + $d) -ForegroundColor DarkGray }
}

$envDump = cmd /c ('"' + $vcvars + '" >nul & set')
$vcvarsPath = $null
foreach ($line in $envDump) {
  $idx = $line.IndexOf('=')
  if ($idx -gt 0) {
    $name = $line.Substring(0, $idx)
    $value = $line.Substring($idx + 1)
    if ($name -ieq 'PATH') {
      # The Codex shell can expose both PATH and Path; prefer vcvars' uppercase PATH.
      if (($name -ceq 'PATH') -or (-not $vcvarsPath)) {
        $vcvarsPath = $value
      }
      continue
    }
    Set-Item -Path ("env:" + $name) -Value $value
  }
}
if ($vcvarsPath) {
  Set-Item -Path 'env:PATH' -Value $vcvarsPath
  Set-Item -Path 'env:Path' -Value $vcvarsPath
}

$vsInstallRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $vcvars)))
$vsNinjaDir = Join-Path $vsInstallRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
if (Test-Path (Join-Path $vsNinjaDir 'ninja.exe')) {
  $pathWithoutVsNinja = $env:PATH -split ';' | Where-Object { $_ -and ($_ -ine $vsNinjaDir) }
  $env:PATH = "$vsNinjaDir;" + ($pathWithoutVsNinja -join ';')
}

# Windows Kits fallback. When vcvars64.bat trips on a polluted PATH (see the
# sanitize block above), its findstr-based Windows SDK detection silently
# fails and the UCRT/UM headers (<stdio.h>, <Windows.h>) are NOT added to
# INCLUDE/LIB even though the MSVC STL (<vector>) is. That surfaces as C1083
# "cannot open <stdio.h>" on the first C source (mcut/shewchuk.c). Detect the
# gap and append the installed Windows Kits paths explicitly so the build does
# not depend on vcvars's fragile SDK auto-detection.
$winKitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
if (-not (Test-Path $winKitsRoot)) { $winKitsRoot = 'C:\Program Files (x86)\Windows Kits\10' }
if ((-not $env:INCLUDE) -or (-not ($env:INCLUDE -match 'ucrt')) -and (Test-Path $winKitsRoot)) {
  $wkVer = (Get-ChildItem -Path (Join-Path $winKitsRoot 'Include') -Directory -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending | Select-Object -First 1).Name
  if ($wkVer) {
    $wkIncBase = Join-Path $winKitsRoot "Include\$wkVer"
    $wkLibBase = Join-Path $winKitsRoot "Lib\$wkVer"
    $missingInc = @('shared', 'ucrt', 'um') | Where-Object {
      $p = Join-Path $wkIncBase $_
      (Test-Path $p) -and ($env:INCLUDE -notlike "*$p*")
    }
    $missingLib = @('ucrt', 'um') | Where-Object {
      $p = Join-Path $wkLibBase "$_\x64"
      (Test-Path $p) -and ($env:LIB -notlike "*$p*")
    }
    if ($missingInc) {
      $env:INCLUDE = (($missingInc | ForEach-Object { Join-Path $wkIncBase $_ }) -join ';') + ';' + $env:INCLUDE
    }
    if ($missingLib) {
      $env:LIB = (($missingLib | ForEach-Object { Join-Path $wkLibBase "$_\x64" }) -join ';') + ';' + $env:LIB
    }
    $wkBin = Join-Path $winKitsRoot "Bin\$wkVer\x64"
    if ((Test-Path $wkBin) -and ($env:PATH -notlike "*$wkBin*")) {
      $env:PATH = "$wkBin;$env:PATH"
    }
    Write-Host ('[vcvars] Patched Windows Kits ' + $wkVer + ' paths into INCLUDE/LIB (vcvars SDK detection failed)') -ForegroundColor Yellow
  }
}

# MSVC compiler fallback. vsdevcmd.bat (invoked by vcvars64.bat) aborts and
# rolls back the WHOLE environment when any optional ext extension fails
# (clang_cl.bat / cmake.bat / ConnectionManagerExe.bat routinely fail when
# those components are absent or conflict with a standalone CMake on PATH).
# The rollback leaves cl.exe out of PATH, so `where cl` returns empty and a
# from-scratch CMake configure (no cached CMAKE_C_COMPILER) fails with
# "No CMAKE_C_COMPILER could be found". When a valid cache exists this is
# masked, but a clean configure exposes it. Detect the gap and inject the
# installed MSVC Hostx64/x64 bin + INCLUDE/LIB so the build does not depend
# on vcvars's all-or-nothing extension chain.
$clCheck = cmd /c 'where cl 2>nul & echo CL_EXIT=%ERRORLEVEL%'
if (($clCheck -join "`n") -notmatch '[\\/]cl\.exe') {
  $msvcToolsRoot = Join-Path $vsInstallRoot 'VC\Tools\MSVC'
  $msvcVer = (Get-ChildItem -Path $msvcToolsRoot -Directory -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending | Select-Object -First 1).Name
  if ($msvcVer) {
    $msvcBin = Join-Path $msvcToolsRoot "$msvcVer\bin\Hostx64\x64"
    $msvcInc = Join-Path $msvcToolsRoot "$msvcVer\include"
    $msvcLib = Join-Path $msvcToolsRoot "$msvcVer\lib\x64"
    if ((Test-Path (Join-Path $msvcBin 'cl.exe')) -and ($env:PATH -notlike "*$msvcBin*")) {
      $env:PATH = "$msvcBin;$env:PATH"
    }
    if ((Test-Path $msvcInc) -and ($env:INCLUDE -notlike "*$msvcInc*")) {
      $env:INCLUDE = "$msvcInc;$env:INCLUDE"
    }
    if ((Test-Path $msvcLib) -and ($env:LIB -notlike "*$msvcLib*")) {
      $env:LIB = "$msvcLib;$env:LIB"
    }
    # Drop Strawberry Perl's bin from PATH. Its GNU ld.exe shadows the MSVC
    # link.exe discovery during CMakeTestCCompiler (CMake invokes `vs_link_exe`
    # which finds ld.exe first and fails with "/nologo: No such file"). Perl is
    # not needed for the C++ build, so it is safe to remove here.
    $strawberryBins = @('C:\Strawberry\c\bin', 'C:\Strawberry\perl\site\bin', 'C:\Strawberry\perl\bin')
    $pathParts = $env:PATH -split ';' | Where-Object {
      $_ -and ($strawberryBins -notcontains $_) -and
      ($_ -notlike 'C:\Strawberry\c\bin*') -and ($_ -notlike 'C:\Strawberry\perl*')
    }
    $env:PATH = $pathParts -join ';'
    Write-Host ('[vcvars] Patched MSVC ' + $msvcVer + ' bin/include/lib into PATH/INCLUDE/LIB and dropped Strawberry Perl bins (vsdevcmd ext rollback dropped cl.exe; Strawberry ld.exe shadowed MSVC link.exe)') -ForegroundColor Yellow
  }
}

if (-not (Test-Path $buildDir)) {
  New-Item -ItemType Directory -Path $buildDir | Out-Null
}
Set-Location $buildDir

function Write-Stage([string]$Stage, [string]$Message) {
  Write-Host ("[" + $Stage + "] " + $Message) -ForegroundColor Cyan
}

function Fail-Stage([string]$Stage, [string]$Message, [int]$ExitCode = 1) {
  Write-Host ("[" + $Stage + "] " + $Message) -ForegroundColor Red
  exit $ExitCode
}

# A developer can have unsaved changes in an existing instance. Never
# terminate processes by name or infer ownership from a path. A running
# primary also intercepts a second launch and invalidates the startup test.
function Assert-ApplicationClosed {
  $running = @(Get-Process -Name 'OWzxSlicer' -ErrorAction SilentlyContinue |
      Where-Object { $_.SessionId -eq [Diagnostics.Process]::GetCurrentProcess().SessionId })
  if ($running.Count -gt 0) {
    Fail-Stage 'Preflight' ("Save your work and close OWzxSlicer before verification (PID " + ($running.Id -join ', ') + ").")
  }
}
Assert-ApplicationClosed

$defaultUpstreamRoot = Join-Path $repoRoot 'third_party\OrcaSlicer'
$localUpstreamRoot = 'D:\work\OrcaSlicer'
$upstreamRoot = $defaultUpstreamRoot
if ((-not (Test-Path (Join-Path $upstreamRoot 'src\libslic3r\libslic3r_version.h.in'))) -and
    (Test-Path (Join-Path $localUpstreamRoot 'src\libslic3r\libslic3r_version.h.in'))) {
  $upstreamRoot = $localUpstreamRoot
}

if ($env:DEPS_PREFIX) {
  if (-not (Test-Path -LiteralPath $env:DEPS_PREFIX -PathType Container)) {
    Fail-Stage 'Build' "DEPS_PREFIX does not name an installed dependency directory: $env:DEPS_PREFIX"
  }
  $depsPrefix = (Resolve-Path -LiteralPath $env:DEPS_PREFIX).Path
} else {
  $depsPrefix = 'E:\ai\3D-Printer\deps\build\OrcaSlicer_dep\usr\local'
  $upstreamDepsPrefix = Join-Path $upstreamRoot 'deps\build\OrcaSlicer_dep\usr\local'
  if ((-not (Test-Path -LiteralPath $depsPrefix -PathType Container)) -and
      (Test-Path -LiteralPath $upstreamDepsPrefix -PathType Container)) {
    $depsPrefix = $upstreamDepsPrefix
  }
}

$upstreamRootCmake = $upstreamRoot -replace '\\', '/'
$depsPrefixCmake = $depsPrefix -replace '\\', '/'
Write-Host ("[Build] Upstream root: " + $upstreamRoot)
Write-Host ("[Build] Deps prefix: " + $depsPrefix)

$qtRootCandidates = New-Object System.Collections.Generic.List[string]
if ($env:OWZX_QT_ROOT) {
  [void]$qtRootCandidates.Add($env:OWZX_QT_ROOT)
}
# Qt 6.12 LTS anchor (M2.5 G1, 2026-10-13; 6.10 candidates retired in G5,
# 2026-10-14). Single-version discipline: only 6.12 candidates here — if the
# 6.12 root is missing the build must fail loudly instead of silently
# downgrading (mixed-version hazard). Never re-add fallback candidates from a
# retired base; rollback history lives in docs/qt612-upgrade-notes.md.
[void]$qtRootCandidates.Add((Join-Path $repoRoot '.deps\Qt6.12\6.12.0\msvc2022_64'))
[void]$qtRootCandidates.Add((Join-Path $repoRoot '.deps\Qt6.12'))

$qtRoot = $null
foreach ($candidate in ($qtRootCandidates | Select-Object -Unique)) {
  if ($candidate -and (Test-Path (Join-Path $candidate 'lib\cmake\Qt6\Qt6Config.cmake'))) {
    $qtRoot = $candidate
    break
  }
}
if (-not $qtRoot) {
  $qtRoot = Join-Path $repoRoot '.deps\Qt6.12'
}
$qt6ConfigDir = Join-Path $qtRoot 'lib\cmake\Qt6'
$qt6ConfigDirCmake = $qt6ConfigDir -replace '\\', '/'
Write-Host ("[Build] Qt root: " + $qtRoot)

$env:CMAKE_PREFIX_PATH = "$qtRoot;$depsPrefix"
$env:Qt6_DIR = $qt6ConfigDir
$env:PATH = (Join-Path $qtRoot 'bin') + ";$env:PATH"
$clPath = (where.exe cl | Select-Object -First 1)
$ninjaPath = (where.exe ninja | Select-Object -First 1)
$clPathCmake = $clPath -replace '\\', '/'
$ninjaPathCmake = $ninjaPath -replace '\\', '/'
Write-Host ("[Build] Repo root: " + $repoRoot)
Write-Host ("[Build] Build dir: " + $buildDir)
Write-Host ("[Build] MSVC compiler: " + $clPath)
Write-Host ("[Build] Ninja: " + $ninjaPath)

$renderBenchEnabled = $env:OWZX_RENDER_BENCH -match '^(1|ON|TRUE|YES)$'
$renderBenchSegments = if ($env:OWZX_RENDER_BENCH_SEGMENTS) { $env:OWZX_RENDER_BENCH_SEGMENTS } else { '1000000' }
$renderBenchFrames = if ($env:OWZX_RENDER_BENCH_FRAMES) { $env:OWZX_RENDER_BENCH_FRAMES } else { '240' }
$renderBenchBackend = if ($env:OWZX_RENDER_BENCH_BACKEND) { $env:OWZX_RENDER_BENCH_BACKEND } else { 'auto' }

$cmakeArgs = @(
  '-S', '..',
  '-B', '.',
  '-G', 'Ninja',
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_LIBSLIC3R=ON',
  '-DLIBSLIC3R_FROM_SOURCE=ON',
  '-DOWZX_QML_GUI=ON',
  '-DBUILD_CLI=ON',
  "-DDEPS_PREFIX=$depsPrefixCmake",
  "-DOWZX_UPSTREAM_ROOT=$upstreamRootCmake",
  "-DCMAKE_C_COMPILER=$clPathCmake",
  "-DCMAKE_CXX_COMPILER=$clPathCmake",
  "-DCMAKE_MAKE_PROGRAM=$ninjaPathCmake",
  "-DOWZX_RENDER_BENCH=$(if ($renderBenchEnabled) { 'ON' } else { 'OFF' })",
  # X4: pin the visual regression option ON explicitly — the suite is part of
  # the canonical gate (suite count 13 -> 14); a local flip of the CMake
  # option default must not silently drop it.
  '-DENABLE_VISUAL_REGRESSION=ON',
  '-DQT_FORCE_MIN_CMAKE_VERSION_FOR_USING_QT=3.21',
  "-DQt6_DIR=$qt6ConfigDirCmake"
)

# Use the dependency prefixes provisioned by the release workflow.
foreach ($prefix in @('PAHO_MQTT_PREFIX', 'VCPKG_INSTALLED_DIR', 'CGAL_DIR')) {
  $path = [Environment]::GetEnvironmentVariable($prefix)
  if ($path) { $cmakeArgs += "-D$prefix=$($path.Replace('\', '/'))" }
}
# An explicit local package version must use the same embedded QML and
# version as a tagged build, even when reusing a development build directory.
$packageBuild = $env:GITHUB_ACTIONS -eq 'true' -or ![string]::IsNullOrWhiteSpace($env:OWZX_RELEASE_VERSION)
if ($packageBuild) {
  $cmakeArgs += '-DOWZX_QML_HOT_RELOAD=OFF'
  # A verification branch uses the in-tree version even on a reused runner.
  $cmakeArgs += if ($env:OWZX_RELEASE_VERSION) { "-DOWZX_VERSION=$env:OWZX_RELEASE_VERSION" } else { '-UOWZX_VERSION' }
}
if ($env:OWZX_ENGINE_COMPILE_JOBS) {
  if ($env:OWZX_ENGINE_COMPILE_JOBS -notmatch '^[1-9][0-9]*$') {
    Fail-Stage 'Build' 'OWZX_ENGINE_COMPILE_JOBS must be positive'
  }
  $cmakeArgs += "-DOWZX_ENGINE_COMPILE_JOBS=$env:OWZX_ENGINE_COMPILE_JOBS"
}

$configureSucceeded = $false

# Build-speed fast path (2026-09-05): CMake configure costs minutes on this
# project (FindBoost, Qt shader/tooling discovery). Skip it entirely when the
# existing build.ninja is NEWER than every CMake input that could change it
# (root/cmake CMakeLists + the script's own -D switches are fixed values).
# Q4 (2026-10-11): patches/orcaslicer/*.patch are applied onto the OrcaSlicer
# submodule working tree AT CONFIGURE TIME (ApplyOrcaSlicerPatches.cmake) and
# the submodule gitlink decides which upstream tree gets built. Neither was
# in this input set, so a patch-only or pin-only commit skipped configure and
# ran the suites on stale, unpatched binaries (false green). The patches join
# the mtime inputs; the pin has no file mtime at all (the gitlink moves
# without touching any tracked file's mtime), so it is recorded after each
# successful configure into build\ and compared by CONTENT on the fast path.
# Q4a hardening (2026-10-11, round 2): the mtime listing only sees files that
# EXIST. A deleted or renamed patch simply vanishes from the input list while
# every remaining input stays older than build.ninja — configure would be
# skipped on a tree still carrying the deleted patch's edits. The whole patch
# series is therefore ALSO fingerprinted by content (name + SHA256 per patch,
# sorted) and compared exactly like the pin, so add/modify/delete/rename of
# any patch all force a real configure.
$patchSeriesFiles = @(
  Get-ChildItem '..\patches\orcaslicer' -Filter '*.patch' -File -ErrorAction SilentlyContinue | Sort-Object Name
)
$cmakeInputs = @(
  '..\CMakeLists.txt',
  # The -D switches above live in this script; changing them must reconfigure.
  $PSCommandPath
) + (
  (Get-ChildItem '..\cmake' -Filter '*.cmake' -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }) +
  @($patchSeriesFiles | ForEach-Object { $_.FullName })
)
$patchSeriesFingerprint = ($patchSeriesFiles | ForEach-Object {
  "{0}:{1}" -f $_.Name, (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
}) -join "`n"
$patchSeriesFile = Join-Path (Get-Location) 'owzx_patch_series.txt'
# Normalize CRLF->LF on read: Set-Content writes platform EOLs, the in-memory
# fingerprint joins with LF only.
$patchSeriesMatches = $false
if (Test-Path $patchSeriesFile) {
  $recordedSeries = [string](Get-Content $patchSeriesFile -Raw)
  if (($recordedSeries -replace "`r`n", "`n").Trim() -eq $patchSeriesFingerprint) { $patchSeriesMatches = $true }
}
$submodulePinFile = Join-Path (Get-Location) 'owzx_orcaslicer_pin.txt'
$submoduleHead = $null
try {
  $submoduleHead = (& git -C (Join-Path $repoRoot 'third_party\OrcaSlicer') rev-parse HEAD 2>$null | Select-Object -First 1)
  if (-not $submoduleHead) { $submoduleHead = $null }
} catch {
  $submoduleHead = $null
}
# An unreadable pin (git missing, submodule not initialized) must NOT allow
# the fast path — force a real configure so the failure surfaces there.
$submodulePinMatches = $false
if ($null -ne $submoduleHead -and (Test-Path $submodulePinFile)) {
  $pinnedHead = (Get-Content $submodulePinFile -Raw).Trim()
  if ($pinnedHead -eq $submoduleHead.Trim()) { $submodulePinMatches = $true }
}
# C2 (2026-11-03): the pin and the series files say nothing about the
# submodule WORKING TREE. A `git checkout .` inside third_party/OrcaSlicer
# reverts the configure-time patches without touching any input above, so the
# fast path would build libslic3r unpatched. Fingerprint the tracked diff of
# the submodule as well; any change forces a real configure, where
# ApplyOrcaSlicerPatches.cmake restores and re-applies the series.
$submoduleDiffFile = Join-Path (Get-Location) 'owzx_orcaslicer_diff.txt'
$submoduleDiffFingerprint = $null
try {
  $diffText = (& git -C (Join-Path $repoRoot 'third_party\OrcaSlicer') diff --binary HEAD 2>$null) -join "`n"
  if ($LASTEXITCODE -eq 0) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $submoduleDiffFingerprint = [System.BitConverter]::ToString($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($diffText))).Replace('-', '')
  }
} catch {
  $submoduleDiffFingerprint = $null
}
$submoduleDiffMatches = $false
if ($null -ne $submoduleDiffFingerprint -and (Test-Path $submoduleDiffFile)) {
  if ((Get-Content $submoduleDiffFile -Raw).Trim() -eq $submoduleDiffFingerprint) { $submoduleDiffMatches = $true }
}
$buildNinja = Join-Path (Get-Location) 'build.ninja'
# Ninja strips cl's /showIncludes lines by matching bytes. The same Chinese
# kit can emit either CP936 or UTF-8, depending on the launching terminal.
# Probe a real /c compilation (/EP sends a differently encoded stderr stream).
function Get-ShowIncludesEncoding([byte[]]$OutputBytes) {
  $hex = [BitConverter]::ToString($OutputBytes)
  $prefix = '注意: 包含文件:'
  foreach ($cp in 65001,936) {
    $pattern = [BitConverter]::ToString([Text.Encoding]::GetEncoding($cp).GetBytes($prefix))
    if ($hex.Contains($pattern)) { return $cp }
  }
  return 0 # No Chinese encoding adjustment on other toolchains.
}
function Get-CompilerIncludeEncoding {
  $probe = 'owzx_includes_' + [guid]::NewGuid().ToString('N')
  try {
    Set-Content "$probe.h" '#pragma once' -Encoding Ascii
    Set-Content "$probe.cpp" ('#include "' + $probe + '.h"') -Encoding Ascii
    & cmd.exe /d /c "cl.exe /nologo /c /showIncludes $probe.cpp > $probe.txt 2>&1"
    $result = $LASTEXITCODE
    $raw = [IO.File]::ReadAllBytes((Join-Path (Get-Location) "$probe.txt"))
    if ($result -ne 0 -or ![Text.Encoding]::ASCII.GetString($raw).Contains("$probe.h")) {
      throw "cl /showIncludes probe failed ($result): $([Text.Encoding]::Default.GetString($raw))"
    }
    return Get-ShowIncludesEncoding $raw
  } finally {
    Remove-Item "$probe.h","$probe.cpp","$probe.obj","$probe.txt" -ErrorAction SilentlyContinue
  }
}
$includeCodePage = Get-CompilerIncludeEncoding
function Repair-ShowIncludesPrefix {
  if (!$includeCodePage) { return $false }
  $prefix = '注意: 包含文件:'
  $other = if ($includeCodePage -eq 936) { 65001 } else { 936 }
  $from = [Text.Encoding]::GetEncoding($other).GetBytes($prefix)
  $to = [Text.Encoding]::GetEncoding($includeCodePage).GetBytes($prefix)
  $changed = $false
  Get-ChildItem -Path 'CMakeFiles' -Directory -ErrorAction SilentlyContinue | ForEach-Object {
    foreach ($leaf in @('CMakeCCompiler.cmake', 'CMakeCXXCompiler.cmake')) {
      $file = Join-Path $_.FullName $leaf
      if (-not (Test-Path $file)) { continue }
      $bytes = [System.IO.File]::ReadAllBytes($file)
      $hex = [System.BitConverter]::ToString($bytes)
      $fromHex = [System.BitConverter]::ToString($from)
      if ($hex.Contains($fromHex)) {
        $patched = $hex.Replace($fromHex, [System.BitConverter]::ToString($to))
        $out = [byte[]]($patched.Split('-') | ForEach-Object { [Convert]::ToByte($_, 16) })
        [System.IO.File]::WriteAllBytes($file, $out)
        $changed = $true
      }
    }
  }
  return $changed
}
$depsPrefixStamp = Join-Path (Get-Location) 'owzx_showincludes_prefix.txt'
if (Repair-ShowIncludesPrefix) {
  # Objects built under the broken prefix recorded zero deps; drop the deps
  # log once so ninja rebuilds them and records real header deps.
  Write-Stage 'Configure' "Header-deps prefix repaired (CP$includeCodePage); regenerating Ninja dependencies"
  foreach ($old in '.ninja_deps',$buildNinja,$depsPrefixStamp) {
    if (Test-Path $old) { Move-Item -LiteralPath $old -Destination "$old.previous-$([guid]::NewGuid().ToString('N'))" -ErrorAction Stop }
  }
}
# Reuse is valid only for the dependency paths selected by this invocation.
function Test-CachedDependencyPaths([string]$CachePath, [string[]]$CMakeArguments) {
  if (-not (Test-Path -LiteralPath $CachePath -PathType Leaf)) { return $false }
  $cached = @{}
  foreach ($line in Get-Content -LiteralPath $CachePath -Encoding UTF8) {
    if ($line -match '^(DEPS_PREFIX|OWZX_UPSTREAM_ROOT|Qt6_DIR|PAHO_MQTT_PREFIX|VCPKG_INSTALLED_DIR|CGAL_DIR):[^=]+=(.*)$') {
      $cached[$Matches[1]] = $Matches[2].Replace('\', '/').TrimEnd('/')
    }
  }
  foreach ($argument in $CMakeArguments) {
    if ($argument -match '^-D(DEPS_PREFIX|OWZX_UPSTREAM_ROOT|Qt6_DIR|PAHO_MQTT_PREFIX|VCPKG_INSTALLED_DIR|CGAL_DIR)=(.*)$') {
      $key = $Matches[1]
      $requested = $Matches[2].Replace('\', '/').TrimEnd('/')
      if (-not $cached.ContainsKey($key) -or $cached[$key] -ne $requested) {
        Write-Stage 'Configure' ("Cached dependency path changed: " + $key)
        return $false
      }
    }
  }
  return $true
}

# CMake conditionally registers both vehicle suites when the interpreter
# exists at configure time. Installing or moving it does not touch a CMake
# input. Check CTest's actual commands before reusing an existing build.
function Test-VehicleInventory([string]$Inventory, [string]$Interpreter) {
  $tests = @((ConvertFrom-Json -InputObject $Inventory -ErrorAction Stop).tests |
    Where-Object { $_.name -cin @('VehicleFitTests', 'VehiclePanelTests') })
  if (!$Interpreter) { return ($tests.Count -eq 0) }
  if ($tests.Count -ne 2 -or $tests.name -cnotcontains 'VehicleFitTests' -or
      $tests.name -cnotcontains 'VehiclePanelTests') { return $false }
  foreach ($test in $tests) {
    $command = @($test.command | ForEach-Object { ([string]$_).Replace('\', '/') })
    $index = 0
    if ($test.name -ceq 'VehicleFitTests') {
      if ($command.Count -lt 5 -or $command[1] -cne '-E' -or $command[2] -cne 'env' -or
          $command[3] -notmatch '^OWZX_FIT_QT_TEST=.+/QmlInteractiveUiTests\.exe$') { return $false }
      $index = 4
    }
    if ($command[$index] -ne $Interpreter.Replace('\', '/')) { return $false }
  }
  return $true
}

$vehicleInterpreter = $env:OWZX_VEHICLE_PYTHON
if (!$vehicleInterpreter) {
  $vehicleInterpreter = Join-Path $env:USERPROFILE '.cache\owzx-vehicle-fit\Scripts\python.exe'
}
if (!(Test-Path -LiteralPath $vehicleInterpreter -PathType Leaf)) {
  if ($env:OWZX_VEHICLE_PYTHON) { Fail-Stage 'Configure' 'OWZX_VEHICLE_PYTHON does not exist' 3 }
  $vehicleInterpreter = ''
}
$dependencyPathsMatch = Test-CachedDependencyPaths 'CMakeCache.txt' $cmakeArgs
$skipConfigure = $false
if (!$packageBuild -and !$env:OWZX_ENGINE_COMPILE_JOBS -and (Test-Path $buildNinja) -and ($cmakeInputs.Count -gt 0) -and $dependencyPathsMatch -and
    $submodulePinMatches -and $patchSeriesMatches -and $submoduleDiffMatches) {
  $ninjaTime = (Get-Item $buildNinja).LastWriteTimeUtc
  $newestInput = ($cmakeInputs | Get-Item | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1)
  if ($null -ne $newestInput -and $newestInput.LastWriteTimeUtc -le $ninjaTime) {
    $cachedTests = & ctest --show-only=json-v1 -R '^(VehicleFitTests|VehiclePanelTests)$'
    if ($LASTEXITCODE -eq 0 -and (Test-VehicleInventory ($cachedTests -join [Environment]::NewLine) $vehicleInterpreter)) {
      $skipConfigure = $true
      $configureSucceeded = $true
      Write-Stage 'Configure' ("Skipped (build.ninja up to date vs " + (Split-Path $newestInput.FullName -Leaf) + "; OrcaSlicer pin " + $submoduleHead + " + patch series unchanged)")
    } else {
      Write-Stage 'Configure' 'Refreshing vehicle runtime and test registration'
    }
  }
}

if (-not $skipConfigure) {
for ($attempt = 1; $attempt -le 3; ++$attempt) {
  Write-Stage 'Configure' ("CMake configure attempt " + $attempt)
  $configureOutput = & cmake @cmakeArgs 2>&1
  $configureText = ($configureOutput | Out-String)
  $lastConfigureExitCode = $LASTEXITCODE
  $configureOutput | Write-Host

  if ($lastConfigureExitCode -eq 0) {
    $configureSucceeded = $true
    break
  }

  if ($configureText -notmatch 'failed recompaction: Permission denied' -or $attempt -eq 3) {
    Fail-Stage 'Configure' ("CMake configure failed with exit code " + $lastConfigureExitCode) $lastConfigureExitCode
  }

  Write-Stage 'Configure' ("Retrying after permission-denied configure failure on attempt " + $attempt)
  Assert-ApplicationClosed
  Start-Sleep -Seconds 2
}

if (-not $configureSucceeded) {
  Fail-Stage 'Configure' ("CMake configure failed after retries with exit code " + $lastConfigureExitCode) $lastConfigureExitCode
}

# Record the submodule pin and patch-series fingerprint this build.ninja was
# configured against (Q4): the fast path above compares them by content so a
# pin-only or patch-only change (add, modify, delete, rename) cannot skip
# configure on the next run. Only written after a successful configure.
if ($null -ne $submoduleHead) {
  Set-Content -Path $submodulePinFile -Value $submoduleHead
}
Set-Content -Path $patchSeriesFile -Value $patchSeriesFingerprint
# Fresh compiler detection can replace the prefix. Verify the generated rule.
if (Repair-ShowIncludesPrefix) {
  Write-Stage 'Configure' 'Header-deps prefix repaired after detection; regenerating'
  $repairOutput = & cmake @cmakeArgs 2>&1
  $repairExitCode = $LASTEXITCODE
  if ($repairExitCode -ne 0) {
    $repairOutput | Write-Host
    Fail-Stage 'Configure' ("CMake regenerate after showIncludes repair failed with exit code " + $repairExitCode) $repairExitCode
  }
}
if ($includeCodePage) {
  $rules = [IO.File]::ReadAllBytes((Join-Path (Get-Location) 'CMakeFiles\rules.ninja'))
  if ((Get-ShowIncludesEncoding $rules) -ne $includeCodePage) {
    Fail-Stage 'Configure' "Ninja header prefix does not match cl (CP$includeCodePage)"
  }
}
Set-Content -Path $depsPrefixStamp -Value "showincludes-cp$includeCodePage"
# Fingerprint the submodule tree AFTER configure applied the series.
try {
  $diffText = (& git -C (Join-Path $repoRoot 'third_party\OrcaSlicer') diff --binary HEAD 2>$null) -join "`n"
  if ($LASTEXITCODE -eq 0) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $appliedDiff = [System.BitConverter]::ToString($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($diffText))).Replace('-', '')
    Set-Content -Path $submoduleDiffFile -Value $appliedDiff
  } elseif (Test-Path $submoduleDiffFile) {
    Remove-Item $submoduleDiffFile -Force
  }
} catch {
  if (Test-Path $submoduleDiffFile) { Remove-Item $submoduleDiffFile -Force }
}
}  # end of skip-configure fast path

# Q13 (2026-10-12): kill the stale-moc/mixed-object failure class at its
# mechanism. AUTOMOC's per-build moc regeneration is mtime-tracked per target
# ("weak moc tracking", documented on the single-file QtTest targets in
# CMakeLists.txt), and since the 2026-09-05 configure fast path a
# source-only change no longer forces a configure-time automoc rescan. A
# binary can then mix objects compiled against different Q_OBJECT layouts
# (stale mocs_compilation.obj vs fresh consumers) -- the deterministic
# import-time heap-corruption family that made AppToolTests /
# ViewportContextMenuTests flake-crash between build layouts (Q13 audit:
# 0xC0000005/0xC0000409 during the first initTestCase slot). Deleting the
# autogen timestamp probes forces CMake's RERUN_AUTOGEN step on the next
# ninja invocation of THIS run: moc outputs are regenerated and any
# mismatching object rebuilds, so a canonical run can no longer emit a
# mixed-layout binary. Cost: an automoc rescan (seconds) per verify run.
Get-ChildItem -Path . -Filter '*_autogen' -Directory -ErrorAction SilentlyContinue | ForEach-Object {
  $ts = Join-Path $_.FullName 'timestamp'
  if (Test-Path $ts) { Remove-Item $ts -Force }
}

# Reduce MSVC memory pressure in large TUs/autogen files
$env:CL = "/Zm300 /bigobj $env:CL"

# Compile and run every independent suite, including the slicing pipeline.
$acceptanceSuites = @(
  'ServiceSeamTests', 'PreviewToolpathGeometryTests', 'CliTests',
  'PrepareSceneDataTests', 'PartPlateTests', 'AppToolTests', 'ObjectPickingTests',
  'ViewModelSmokeTests', 'QmlUiAuditTests', 'QmlSmokeTests', 'QmlInteractiveUiTests',
  'VisualRegressionTests', 'GizmoGeometryTests', 'NavigatorCubeTests',
  'CameraParityTests', 'ViewportContextMenuTests', 'PreviewParserTests', 'E2EWorkflowTests'
)

# Discover compiled QtTest suites from CTest JSON inventory before Ninja builds
# the executables. Non-compiled script CTests (whose command[0] is python.exe,
# cmake.exe, etc.) are excluded so they are never passed to Ninja or invoked as
# ./<suite>.exe.
function Get-VerificationSuites([string[]]$Required, [string]$Inventory) {
  $tests = @((ConvertFrom-Json -InputObject $Inventory -ErrorAction Stop).tests)
  $names = @($tests | ForEach-Object { $_.name })
  foreach ($suite in $Required) {
    if ($names -cnotcontains $suite) { throw "Missing required CTest registration: $suite" }
  }
  $Required
  $knownScriptFallback = @(
    'CadSandboxTests',
    'ParamRegressionComparatorTests',
    'ThreejsSandboxTests',
    'VehicleFitTests',
    'VehiclePanelTests'
  )
  foreach ($entry in $tests) {
    $name = [string]$entry.name
    if ($name -cnotmatch '^[A-Za-z0-9_]+Tests$' -or $Required -ccontains $name) {
      continue
    }
    $cmdProp = $entry.PSObject.Properties['command']
    # PowerShell unwraps a single string emitted by an if expression. Keep
    # command[0] as the executable path even when there are no arguments.
    $cmd = @($cmdProp.Value)
    if ($cmd.Count -gt 0 -and -not [string]::IsNullOrWhiteSpace([string]$cmd[0])) {
      $exeName = [IO.Path]::GetFileName([string]$cmd[0])
      if ($exeName -ine "$name.exe" -and $exeName -ine $name) {
        continue
      }
    } elseif ($knownScriptFallback -ccontains $name) {
      continue
    }
    $name
  }
}

function Get-RegisteredVehicleSuites([string]$Inventory) {
  $tests = @((ConvertFrom-Json -InputObject $Inventory -ErrorAction Stop).tests)
  foreach ($entry in $tests) {
    $name = [string]$entry.name
    if ($name -cin @('VehicleFitTests', 'VehiclePanelTests')) {
      $name
    }
  }
}

$inventory = & ctest --show-only=json-v1
if ($LASTEXITCODE -ne 0) { Fail-Stage 'Configure' 'Cannot discover registered tests' $LASTEXITCODE }
$inventoryText = ($inventory -join "`n")
$acceptanceSuites = @(Get-VerificationSuites $acceptanceSuites $inventoryText)
$vehicleSuites = @(Get-RegisteredVehicleSuites $inventoryText)
if (!(Test-VehicleInventory $inventoryText $vehicleInterpreter)) {
  Fail-Stage 'Configure' 'Vehicle CTests and Qt integration must match the selected vehicle interpreter' 3
}

function Invoke-VerificationBuild([string[]]$Suites, [bool]$WithRenderer) {
  $targets = @('OWzxSlicer.exe', 'PerfBench', 'owzx-cli') + $Suites
  if ($WithRenderer) { $targets += 'owzx-render-bench' }
  $knownTargets = ninja -t targets all 2>$null
  if ($LASTEXITCODE -ne 0) { Fail-Stage 'Build' 'Cannot list Ninja targets' $LASTEXITCODE }
  if ($knownTargets -cmatch '^test-slice-direct:') { $targets += 'test-slice-direct' }

  # Ninja rejects unknown mandatory targets. Hosted jobs discard object files,
  # so collect all independent compiler errors in one invocation.
  $workers = if ($env:CMAKE_BUILD_PARALLEL_LEVEL) { [int]$env:CMAKE_BUILD_PARALLEL_LEVEL } else { 10 }
  if ($workers -lt 1) { Fail-Stage 'Build' 'CMAKE_BUILD_PARALLEL_LEVEL must be positive' }
  $maxFailures = if ($env:GITHUB_ACTIONS -eq 'true') { 0 } else { 1 }
  Write-Stage 'Build' ("Building " + ($targets -join ', '))
  ninja "-j$workers" -k $maxFailures @targets
  if ($LASTEXITCODE -ne 0) { Fail-Stage 'Build' 'Verification build failed' $LASTEXITCODE }
}

# G-12 followup (2026-09-05): redirect test temp files to an ISOLATED E:
# directory. QTemporaryDir (Qt tests, E2E fixtures) resolves from TMP/TEMP;
# the shared C: Temp is contended by parallel automation sessions whose
# multi-GB writes made QSaveFile targets transiently unwritable
# (store_bbs_3mf dirWritable=0 flake). E: has its own headroom.
$testTemp = Join-Path $BuildDir 'test_temp'
New-Item -ItemType Directory -Force -Path $testTemp | Out-Null
$env:TMP = $testTemp
$env:TEMP = $testTemp
Write-Host "[TestEnv] TMP/TEMP -> $testTemp"

Invoke-VerificationBuild $acceptanceSuites $renderBenchEnabled

# S8 (2026-10-14): QML lint gate — qmllint over the OWzx qt_add_qml_module
# module tree, 0-error 口径. Levels are pinned in src/qml_gui/.qmllint.ini
# (all reviewed categories stay at warning; only error-level findings —
# today the QML compile/syntax-failure class that historically zeroed engine
# root objects — fail the build). Type-resolution breakage that qmllint keeps
# at warning is caught by the QmlSmokeTests component-creation asserts.
Write-Host "`n[QmlLint] Running qmllint over the OWzx QML module (0-error gate)..." -ForegroundColor Cyan
& cmake --build . --target all_qmllint 2>&1 | ForEach-Object { Write-Host "  $_" }
if ($LASTEXITCODE -ne 0) {
  Fail-Stage 'QmlLint' ("qmllint gate failed with exit code " + $LASTEXITCODE + " -- see src/qml_gui/.qmllint.ini for the level contract") $LASTEXITCODE
}
Write-Host "[QmlLint] qmllint gate passed" -ForegroundColor Green

# Deploy Qt runtime DLLs on every run: windeployqt skips up-to-date files,
# and gating on Qt6Core.dll left Qt modules linked later (Qt6WebSockets)
# undeployed, so the exe failed to start outside the Qt PATH.
if ($true) {
  Write-Stage 'Deploy' ("Deploying Qt runtime DLLs from " + $qtRoot)
  $windeployqt = Join-Path $qtRoot 'bin\windeployqt.exe'
  if (-not (Test-Path $windeployqt)) {
    Fail-Stage 'Deploy' ("windeployqt.exe not found: " + $windeployqt)
  }
  # S8: the QML module tree lives at build/OWzx (generated qmldir + copied
  # QML sources) — windeployqt scans it to map imports to plugins; the OWzx
  # module itself is embedded in the exe (NO_PLUGIN) and needs no deployment.
  # Tests and PerfBench also create offscreen QGuiApplications. This plugin
  # is absent from the default Windows runtime selected for the GUI alone.
  & $windeployqt --release --qmldir '../build/OWzx' --include-plugins qoffscreen --no-translations --no-system-d3d-compiler --no-opengl-sw './OWzxSlicer.exe' 2>$null
  if ($LASTEXITCODE -ne 0) {
    Fail-Stage 'Deploy' ("Qt runtime deployment failed with exit code " + $LASTEXITCODE) $LASTEXITCODE
  }
  if (!(Test-Path -LiteralPath './platforms/qoffscreen.dll' -PathType Leaf)) {
    Fail-Stage 'Deploy' 'Missing Qt offscreen platform plugin for tests and PerfBench' 3
  }
}

# Deploy MSVC runtime DLLs (vcruntime140, msvcp140, etc.) for standalone execution.
# windeployqt does NOT copy these — they are only available via vcvars PATH.
function Resolve-MsvcRedistDir {
  $candidates = New-Object System.Collections.Generic.List[string]
  if ($env:VCToolsRedistDir) {
    [void]$candidates.Add((Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC145.CRT'))
    [void]$candidates.Add((Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC143.CRT'))
  }

  $vcRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $vcvars))
  $redistRoot = Join-Path $vcRoot 'Redist\MSVC'
  if (Test-Path $redistRoot) {
    Get-ChildItem -Path $redistRoot -Directory -ErrorAction SilentlyContinue |
      Sort-Object Name -Descending |
      ForEach-Object {
        [void]$candidates.Add((Join-Path $_.FullName 'x64\Microsoft.VC145.CRT'))
        [void]$candidates.Add((Join-Path $_.FullName 'x64\Microsoft.VC143.CRT'))
      }
  }

  foreach ($candidate in ($candidates | Select-Object -Unique)) {
    if ($candidate -and (Test-Path $candidate)) {
      return $candidate
    }
  }

  return $null
}

$msvcRedist = Resolve-MsvcRedistDir
if ($msvcRedist) {
  Write-Stage 'Deploy' ("Copying MSVC runtime DLLs from " + $msvcRedist)
  Get-ChildItem -Path $msvcRedist -Filter '*.dll' | ForEach-Object {
    if (-not (Test-Path (Join-Path '.' $_.Name))) {
      Copy-Item $_.FullName -Destination '.' -Force
    }
  }
} else {
  Write-Host "[Deploy] MSVC redist directory not found; relying on PATH/runtime installation" -ForegroundColor Yellow
}

# Deploy OCCT (OpenCASCADE) DLLs – the exe imports TK*.dll at load time.
# Source: OrcaSlicer dependency bundle at DEPS_PREFIX/bin/occt/
$occtBinDir = Join-Path $depsPrefix 'bin\occt'
if (Test-Path $occtBinDir) {
  Write-Stage 'Deploy' ("Copying OCCT DLLs from " + $occtBinDir)
  Get-ChildItem -Path $occtBinDir -Filter 'TK*.dll' | ForEach-Object {
    if (-not (Test-Path (Join-Path '.' $_.Name))) {
      Copy-Item $_.FullName -Destination '.' -Force
    }
  }
}

# cr_tpms_library.dll is delay-loaded and unused; remove to avoid missing DLL warnings.
Remove-Item 'cr_tpms_library.dll' -ErrorAction SilentlyContinue

# Deploy vcpkg runtime DLLs for libs linked via vcpkg (windeployqt doesn't see these).
# noise.dll (libnoise) and draco.dll are imported by libslic3r_from_source.
$vcpkgRuntimeBin = if ($env:VCPKG_INSTALLED_DIR) {
  Join-Path $env:VCPKG_INSTALLED_DIR 'bin'
} else {
  'E:\vcpkg\installed\x64-windows\bin'
}
$runtimeBinDirs = @(
  (Join-Path $depsPrefix 'bin'),
  $vcpkgRuntimeBin
) | Select-Object -Unique
foreach ($dll in @('noise.dll', 'draco.dll')) {
  foreach ($runtimeBinDir in $runtimeBinDirs) {
    $src = Join-Path $runtimeBinDir $dll
    if (Test-Path -LiteralPath $src -PathType Leaf) {
      Write-Stage 'Deploy' ("Copying runtime DLL from " + $src)
      Copy-Item -LiteralPath $src -Destination '.' -Force -ErrorAction Stop
      break
    }
  }
}

if ($renderBenchEnabled) {
  Write-Host "`n[RenderBench] Running Qt RHI render benchmark..." -ForegroundColor Cyan
  $benchExe = './owzx-render-bench.exe'
  if (Test-Path $benchExe) {
    & $benchExe --segments $renderBenchSegments --frames $renderBenchFrames --backend $renderBenchBackend 2>&1 | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) {
      Write-Host "[RenderBench] Benchmark failed" -ForegroundColor Red
      exit $LASTEXITCODE
    }
    Write-Host "[RenderBench] Benchmark completed" -ForegroundColor Green
  } else {
    Write-Host "[RenderBench] owzx-render-bench.exe not found" -ForegroundColor Red
    exit 1
  }
}

function Invoke-QtTestReport([string]$Exe, [string]$ReportName) {
  $reportPath = Join-Path (Get-Location) $ReportName
  $nativeLogPath = $reportPath + '.native.log'
  foreach ($old in @($reportPath, $nativeLogPath)) {
    if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Force -ErrorAction Stop }
  }
  & $Exe -o ($reportPath + ',txt') *> $nativeLogPath
  $exitCode = $LASTEXITCODE
  if (Test-Path -LiteralPath $nativeLogPath) {
    Get-Content -LiteralPath $nativeLogPath | ForEach-Object { Write-Host "  $_" }
  }
  $lines = @()
  if (Test-Path -LiteralPath $reportPath -PathType Leaf) {
    $lines = @(Get-Content -LiteralPath $reportPath -Encoding UTF8 -ErrorAction Stop)
    $lines | ForEach-Object { Write-Host "  $_" }
  }
  if ($exitCode -ne 0) { return $exitCode }

  # QtTest can return zero with skipped or blacklisted cases. Require the
  # actual suite, at least one test beyond init/cleanup, and a complete log.
  $suite = [regex]::Escape([IO.Path]::GetFileNameWithoutExtension($Exe))
  $totals = @($lines -match '^Totals:')
  $passes = @($lines -match "^PASS\s+: ${suite}::")
  if ($totals.Count -ne 1 -or
      $totals[0] -notmatch '^Totals:\s+(\d+) passed, 0 failed, 0 skipped, 0 blacklisted,' -or
      [int]$Matches[1] -ne $passes.Count -or $passes.Count -lt 3 -or
      $lines[-1] -notmatch "^\*+ Finished testing of $suite \*+\s*$") {
    Write-Host "[QtTest] Missing, incomplete or non-green suite report: $reportPath" -ForegroundColor Red
    return 1
  }
  return 0
}

# The 5M sphere is a real ViewModelSmokeTests input, before the slice gate.
$modelsDir = Join-Path $buildDir 'perf_models'
$sphere5m = Join-Path $modelsDir 'bench_sphere_5m.stl'
if (-not (Test-Path -LiteralPath $sphere5m -PathType Leaf)) {
  Write-Stage 'Fixtures' 'Generating missing benchmark models'
  & python (Join-Path $repoRoot 'scripts\perf\gen_benchmark_models.py') $modelsDir --only-missing
  if ($LASTEXITCODE -ne 0) { Fail-Stage 'Fixtures' 'Benchmark model generation failed' 3 }
}
if (-not (Test-Path -LiteralPath $sphere5m -PathType Leaf) -or (Get-Item -LiteralPath $sphere5m).Length -le 0) {
  Fail-Stage 'Fixtures' ("Missing or empty test fixture: " + $sphere5m) 3
}

function Invoke-VerificationSuites([string[]]$Suites, [scriptblock]$LaunchProbe) {
  if ($env:OWZX_VISREG_UPDATE_BASELINE -eq '1' -or $env:OWZX_VISREG_PAGE) {
    Fail-Stage 'VisualRegression' 'Unset OWZX_VISREG_UPDATE_BASELINE and OWZX_VISREG_PAGE for full verification' 3
  }
  $failures = @()
  $firstExit = 0
  foreach ($suite in $Suites) {
    $exe = "./$suite.exe"
    Write-Stage $suite 'Running Qt tests'
    if (Test-Path -LiteralPath $exe -PathType Leaf) {
      $code = Invoke-QtTestReport $exe "$suite.verify.txt"
    } else {
      Write-Host "Missing executable: $exe" -ForegroundColor Red
      $code = 1
    }
    if ($code -ne 0) {
      if ($firstExit -eq 0) { $firstExit = $code }
      $failures += "$suite ($code)"
    }
  }
  if ($LaunchProbe) {
    try {
      & $LaunchProbe
    } catch {
      if ($firstExit -eq 0) { $firstExit = 1 }
      $failures += "Launch ($($_.Exception.Message))"
    }
  }
  if ($failures.Count) {
    Fail-Stage 'Verification' ("Failed suites: " + ($failures -join ', ')) $firstExit
  }
}

# A failed screenshot must not hide a separate startup failure. Both block.
Invoke-VerificationSuites $acceptanceSuites {
  Assert-ApplicationClosed
  Write-Stage 'Launch' 'Starting OWzxSlicer.exe'
  if ($env:OWZX_VERIFY_RHI_BACKEND) {
    Write-Host ("[Launch] Forcing backend " + $env:OWZX_VERIFY_RHI_BACKEND) -ForegroundColor Yellow
    $env:OWZX_RHI_RENDERER = $env:OWZX_VERIFY_RHI_BACKEND
  }
  & (Join-Path $repoRoot 'scripts/verify_windows_gui.ps1') -AppDir $buildDir
}

if ($vehicleSuites.Count -gt 0) {
  Write-Stage 'VehicleTests' ("Running registered Python CTests: " + ($vehicleSuites -join ', '))
  & ctest --no-tests=error --output-on-failure -R '^(VehicleFitTests|VehiclePanelTests)$'
  if ($LASTEXITCODE -ne 0) {
    Fail-Stage 'VehicleTests' ("Vehicle Python CTests failed with exit code " + $LASTEXITCODE) $LASTEXITCODE
  }
}

# ── Slice regression gate (conditional: fires only when slicing code changed) ──
# Runs scripts/perf/run_slice_gate.ps1 when uncommitted changes or the commits
# since the last green gate run touch the slicing surface (list below).
# Correctness = normalized golden-gcode compare (hard fail, exit 1); efficiency
# = PerfBench slice min-of-N vs baseline thresholds (hard fail, exit 2).
# OWZX_SLICE_GATE=0 skips; OWZX_SLICE_GATE=force runs regardless of the diff.
$sliceGateSurface = @(
  'src/core/model/ConfigOptionModel.*',
  'src/core/services/SliceService.*',
  'src/core/services/SliceConfigBuilder.*',
  'src/core/services/SliceArtifactExtractor.*',
  'src/core/services/GCodeExportService.*',
  'src/core/services/GCodePostProcessor.*',
  'src/core/services/ProjectService.*',
  'src/core/services/project/Project3mfSidecars.cpp',
  'src/core/services/project/Project3mfPersistence.cpp',
  'src/core/services/project/ProjectConfigStore.cpp',
  'src/core/services/project/ProjectIOService.cpp',
  'src/core/services/project/ObjectPlacement.*',
  'src/core/services/project/ProjectPlateSlicing.cpp',
  'src/core/services/project/ProjectServiceInternal.*',
  'src/core/services/project/PlateLayoutService.cpp',
  'src/core/services/PresetService.*',
  'src/core/util/PrintableArea.h',
  'src/core/util/ProjectConfigOverlay.h',
  'src/core/viewmodels/ConfigViewModel.*',
  'src/core/viewmodels/PreviewViewModel.*',
  'src/core/viewmodels/EditorViewModel.cpp',
  'src/cli/*',
  'patches/orcaslicer/*',
  'third_party/OrcaSlicer',
  'tests/PerfBench.cpp',
  'tests/CliTests.cpp',
  'tools/gcode_compare.py',
  'scripts/perf/*',
  'scripts/auto_verify_with_vcvars.ps1',
  'tests/data/slice_gate_baseline.json'
)
$sliceGateStatePath = Join-Path $buildDir 'perf_out\slice_gate_state.json'
$sliceGateScript = Join-Path $repoRoot 'scripts\perf\run_slice_gate.ps1'

function Assert-SliceReport($Report, $Baseline) {
  if ($Report.mode -isnot [string] -or $Report.mode -cne 'enforce' -or
      $Report.phase -isnot [string] -or $Report.phase -cne 'complete' -or
      $Report.exit_code -isnot [ValueType] -or $Report.exit_code -is [bool] -or $Report.exit_code -ne 0 -or
      $Report.failed_phases -isnot [array] -or $Report.failed_phases.Count -ne 0) {
    throw 'Expected a completed enforcement run without failed phases'
  }
  foreach ($phase in 'timing', 'step_profiles') {
    $section = $Report.$phase
    if ($section.failed -isnot [bool] -or $section.failed -or $section.rows -isnot [array]) {
      throw "Incomplete or failed $phase section"
    }
    $fields = if ($phase -eq 'timing') { 'base', 'cur', 'limit' } else { 'base_ms', 'cur_ms', 'delta_pct' }
    foreach ($row in $section.rows) {
      foreach ($field in $fields) {
        $value = $row.$field
        if ($value -isnot [ValueType] -or $value -is [bool] -or
            [double]::IsNaN($value) -or [double]::IsInfinity($value) -or
            ($field -ne 'delta_pct' -and $value -lt 0) -or
            ($field -in 'base', 'cur' -and $value -eq 0)) {
          throw "Invalid $phase value for $field"
        }
      }
    }
  }

  # Consume each expected key exactly once. Step names are engine-dependent,
  # so compare model/step pairs to the reviewed baseline, not a total count.
  $models = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
  foreach ($name in $Baseline.models.PSObject.Properties.Name) { [void]$models.Add($name) }
  if ($models.Count -ne 2 -or $Report.correctness -isnot [array]) { throw 'Missing correctness inventory' }
  foreach ($row in $Report.correctness) {
    if ($row.key -isnot [string] -or !$models.Remove($row.key) -or
        $row.verdict -isnot [string] -or $row.verdict -cne 'PASS' -or
        $row.diffs -isnot [array] -or $row.diffs.Count) {
      throw "Invalid correctness result for $($row.key)"
    }
  }
  if ($models.Count) { throw "Missing correctness results: $($models -join ', ')" }

  $metrics = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
  foreach ($metric in 'slice_ms', 'preview_parse_ms') { [void]$metrics.Add($metric) }
  foreach ($row in $Report.timing.rows) {
    if ($row.metric -isnot [string] -or !$metrics.Remove($row.metric) -or
        $row.verdict -isnot [string] -or $row.verdict -cnotmatch '^(ok|IMPROVED -[0-9]+([.,][0-9]+)?%)$') {
      throw "Invalid timing result for $($row.metric)"
    }
  }
  if ($metrics.Count) { throw "Missing timings: $($metrics -join ', ')" }

  $steps = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
  $profiles = @($Baseline.step_profiles.PSObject.Properties)
  if ($profiles.Count -ne 4) { throw 'Missing step profile inventory' }
  foreach ($model in $profiles) {
    if (!$model.Value.steps_ms.PSObject.Properties.Name) { throw "Empty profile for $($model.Name)" }
    foreach ($name in $model.Value.steps_ms.PSObject.Properties.Name) {
      [void]$steps.Add("$($model.Name)/$name")
    }
  }
  foreach ($row in $Report.step_profiles.rows) {
    $key = "$($row.model)/$($row.step)"
    if ($row.model -isnot [string] -or $row.step -isnot [string] -or !$steps.Remove($key) -or
        $row.verdict -isnot [string] -or $row.verdict -cnotmatch '^(ok|improved|ok \(below 20ms floor\))$') {
      throw "Invalid step result for $key"
    }
  }
  if ($steps.Count) { throw "Missing profile steps: $($steps -join ', ')" }
}

function Invoke-SliceVerification([string]$Shell, [string]$ScriptPath, [string]$ReportPath, [string]$BaselinePath) {
  try {
    if (-not (Test-Path -LiteralPath $ScriptPath -PathType Leaf)) { return 3 }
    # Each gate run retains its own report under slice_gate/<run-id>/.
    if (Test-Path -LiteralPath $ReportPath) {
      Remove-Item -LiteralPath $ReportPath -Force -ErrorAction Stop
    }
    & $Shell -NoProfile -ExecutionPolicy Bypass -File $ScriptPath | Out-Host
    if ($LASTEXITCODE -in 1, 2, 3) { return $LASTEXITCODE }
    if ($LASTEXITCODE -ne 0) { throw "Unexpected gate exit $LASTEXITCODE" }
    $report = Get-Content -LiteralPath $ReportPath -Raw -Encoding UTF8 -ErrorAction Stop |
        ConvertFrom-Json -ErrorAction Stop
    $baseline = Get-Content -LiteralPath $BaselinePath -Raw -Encoding UTF8 -ErrorAction Stop |
        ConvertFrom-Json -ErrorAction Stop
    Assert-SliceReport $report $baseline
  } catch {
    Write-Host "[SliceGate] Verification error: $_" -ForegroundColor Red
    return 3
  }
  return 0
}

if ($env:OWZX_SLICE_GATE -eq '0') {
  Write-Stage 'SliceGate' 'OWZX_SLICE_GATE=0 -- slice regression gate skipped by explicit override'
} elseif (-not (Test-Path -LiteralPath $sliceGateScript -PathType Leaf)) {
  Fail-Stage 'SliceGate' 'Required run_slice_gate.ps1 script not found' 3
} else {
  $sliceGateReason = $null
  if ($env:OWZX_SLICE_GATE -eq 'force') {
    $sliceGateReason = 'OWZX_SLICE_GATE=force'
  } else {
    $dirtySliceFiles = @(git -C $repoRoot status --porcelain -- $sliceGateSurface 2>$null)
    if ($dirtySliceFiles.Count -gt 0) {
      $sliceGateReason = ('uncommitted slice-surface change: ' + ($dirtySliceFiles[0] -replace '^\S+\s+', ''))
    } else {
      $sliceStateCommit = $null
      if (Test-Path $sliceGateStatePath) {
        try { $sliceStateCommit = (Get-Content $sliceGateStatePath -Raw | ConvertFrom-Json).commit } catch { $sliceStateCommit = $null }
      }
      $sliceStateValid = $false
      if ($sliceStateCommit) {
        git -C $repoRoot cat-file -e "$sliceStateCommit^{commit}" 2>$null
        if ($LASTEXITCODE -eq 0) { $sliceStateValid = $true }
      }
      if (-not $sliceStateValid) {
        $sliceGateReason = 'first run (no valid gate state recorded yet)'
      } else {
        $committedSliceFiles = @(git -C $repoRoot diff --name-only "$sliceStateCommit..HEAD" -- $sliceGateSurface 2>$null)
        if ($committedSliceFiles.Count -gt 0) {
          $sliceGateReason = ('committed slice-surface change since ' + $sliceStateCommit + ': ' + $committedSliceFiles[0])
        }
      }
    }
  }

  if ($sliceGateReason) {
    Write-Stage 'SliceGate' ("triggered -- " + $sliceGateReason)
    $sliceGateExit = Invoke-SliceVerification 'powershell.exe' $sliceGateScript (Join-Path $buildDir 'perf_out\slice_gate_report.json') (Join-Path $repoRoot 'tests\data\slice_gate_baseline.json')
    if ($sliceGateExit -ne 0) {
      Fail-Stage 'SliceGate' ("slice regression gate failed (exit " + $sliceGateExit + ": 1=correctness, 2=efficiency, 3=infra) -- see build\perf_out\slice_gate_report.json and tests\data\slice_gate_baseline.json") $sliceGateExit
    }
    $headCommitNow = (git -C $repoRoot rev-parse --short HEAD 2>$null)
    if ($headCommitNow) {
      $headCommitNow = $headCommitNow.Trim()
      $gateStateDir = Split-Path -Parent $sliceGateStatePath
      if (-not (Test-Path $gateStateDir)) { New-Item -ItemType Directory -Force -Path $gateStateDir | Out-Null }
      @{ commit = $headCommitNow; passed_at_utc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ') } |
        ConvertTo-Json | Set-Content -Path $sliceGateStatePath
      Write-Host ("[SliceGate] green at commit " + $headCommitNow) -ForegroundColor Green
    }
  } else {
    Write-Host '[SliceGate] no slice-surface changes since last green run -- skipping slice regression gate' -ForegroundColor DarkGray
  }
}

# ── Reclaim disk: PDBs are regenerable build artifacts ──
# Each full-PDB target is ~1 GB (main exe via /DEBUG:FULL; tests used to emit
# PDBs via a propagated /DEBUG, now removed). E: historically dropped below
# ~5 GB free mid-run, killing ninja. Deleting PDBs after a successful verify
# keeps the tree at a stable size; the next build regenerates them.
$pdbs = Get-ChildItem -Path '.' -Filter '*.pdb' -File -ErrorAction SilentlyContinue
if ($pdbs) {
  $freedBytes = ($pdbs | Measure-Object -Property Length -Sum).Sum
  $pdbs | Remove-Item -Force -ErrorAction SilentlyContinue
  Write-Stage 'Cleanup' ("Removed " + $pdbs.Count + " regenerable PDB files (freed " + [math]::Round($freedBytes / 1GB, 2) + " GB)")
}

exit 0
