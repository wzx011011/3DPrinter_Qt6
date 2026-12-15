# Exercise a fresh process. Input-idle alone can precede QML loading.
param(
  [Parameter(Mandatory = $true)][string]$AppDir,
  [switch]$DisposableInstallation
)
$ErrorActionPreference = 'Stop'
$oldLogs = $env:OWZX_DIAGNOSTIC_DIR
$oldDebug = $env:QML_DEBUG_LOG
$dir = Join-Path $AppDir ('startup-' + [guid]::NewGuid().ToString('N'))
$log = Join-Path $dir 'startup_diagnostics.log'
$app = $null
try {
  $env:OWZX_DIAGNOSTIC_DIR = (New-Item -ItemType Directory -Path $dir).FullName
  if ($env:GITHUB_ACTIONS -eq 'true') { $env:QML_DEBUG_LOG = '1' }
  $app = Start-Process (Join-Path $AppDir 'OWzxSlicer.exe') -WorkingDirectory $AppDir -PassThru
  $timeout = [Diagnostics.Stopwatch]::StartNew()
  do {
    $app.Refresh()
    if ($app.HasExited) { throw "GUI exited during startup ($($app.ExitCode))" }
    $ready = $app.MainWindowHandle -ne [IntPtr]::Zero -and (Test-Path -LiteralPath $log) -and
      (Select-String -LiteralPath $log -SimpleMatch 'Main window presented first frame' -Quiet)
    if ($ready) { break }
    Start-Sleep -Milliseconds 250
  } while ($timeout.Elapsed.TotalSeconds -lt 60)
  if (!$ready) { throw "No presented frame and visible window within 60 s (handle $($app.MainWindowHandle))" }
  Write-Host "[Launch] APP_RUNNING_PID=$($app.Id) first frame at $($timeout.ElapsedMilliseconds) ms"
  if ($app.WaitForExit(5000)) { throw "GUI exited after first frame ($($app.ExitCode))" }
  $app.Refresh()
  if ($app.MainWindowHandle -eq [IntPtr]::Zero) { throw 'GUI lost its window' }
  if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000)) { throw "GUI did not close normally (PID $($app.Id))" }
  if ($app.ExitCode -ne 0) { throw "GUI shutdown failed ($($app.ExitCode))" }
  Write-Host '[Launch] Window closed normally'
} catch {
  if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 60 | Out-Host }
  throw
} finally {
  $env:OWZX_DIAGNOSTIC_DIR = $oldLogs
  $env:QML_DEBUG_LOG = $oldDebug
  # Never terminate a developer's window. Only the temporary CI installation
  # is disposable, and only the process we started ourselves.
  if ($DisposableInstallation -and $env:GITHUB_ACTIONS -eq 'true' -and $app -and !$app.HasExited) {
    $app.Kill()
  }
}
