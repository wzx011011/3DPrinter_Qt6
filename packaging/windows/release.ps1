# Shared by CI and the offline release contract tests. Fail closed for
# unexpected events, including manual runs targeting a tag.
function Get-WindowsReleaseIdentity([string]$EventName, [string]$Ref, [string]$Commit) {
  if ($Commit -cnotmatch '^[0-9a-f]{40}$') { throw 'Missing checkout identity' }
  if ($EventName -ceq 'push' -and $Ref -cmatch '^refs/tags/(v([0-9]+\.[0-9]+(\.[0-9]+){0,2}(-[A-Za-z0-9]+)?([+][A-Za-z0-9]+)?))$') {
    return [pscustomobject]@{ Artifact = $Matches[1]; Version = $Matches[2]; Release = $true }
  }
  if (($EventName -ceq 'workflow_dispatch' -and $Ref -cmatch '^refs/heads/.+$') -or
      ($EventName -ceq 'push' -and $Ref -ceq 'refs/heads/candidate/windows-verify-20261221')) {
    return [pscustomobject]@{ Artifact = "verify-$Commit"; Version = ''; Release = $false }
  }
  throw 'Expected a verification branch or a pushed vX.Y[.Z[.N]][-suffix][+metadata] release tag'
}

function Get-WindowsPackageVersion([string]$Header, [string]$Requested) {
  $lines = @(Get-Content -LiteralPath $Header -ErrorAction Stop | Where-Object { $_ -cmatch '^#define OWZX_VERSION ' })
  if ($lines.Count -ne 1 -or $lines[0] -cnotmatch '^#define OWZX_VERSION "([0-9]+\.[0-9]+(\.[0-9]+){0,2}(-[A-Za-z0-9]+)?([+][A-Za-z0-9]+)?)"$') {
    throw "Cannot determine version from $Header"
  }
  $version = $Matches[1]
  if ($Requested -and $Requested -cne $version) { throw "Compiled version $version differs from $Requested" }
  return $version
}

# The build tree may contain Qt libraries left by an older kit. Only the
# selected kit's windeployqt may populate the initially empty Qt runtime.
function Copy-WindowsNativeLibraries([string]$BuildDir, [string]$Payload) {
  Get-ChildItem -LiteralPath $BuildDir -File -Filter '*.dll' -ErrorAction Stop |
    Where-Object { $_.Name -notlike 'Qt6*.dll' } |
    Copy-Item -Destination $Payload -Force -ErrorAction Stop
}

function Assert-WindowsQtRuntime([string]$Payload, [string]$QtBin) {
  $core = Get-Item -LiteralPath (Join-Path $QtBin 'Qt6Core.dll') -ErrorAction Stop
  $expected = $core.VersionInfo.FileVersion
  if (!$expected) { throw 'Cannot identify Qt kit version' }
  foreach ($name in 'Qt6Core.dll', 'Qt6Quick.dll', 'Qt6Qml.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $Payload $name) -PathType Leaf)) { throw "Missing $name" }
  }
  if ((Test-Path -LiteralPath (Join-Path $Payload 'position/qtposition_nmea.dll')) -and
      !(Test-Path -LiteralPath (Join-Path $Payload 'Qt6SerialPort.dll') -PathType Leaf)) {
    throw 'qtposition_nmea requires the Qt Serial Port module'
  }
  foreach ($dll in (Get-ChildItem -LiteralPath $Payload -File -Filter 'Qt6*.dll' -ErrorAction Stop)) {
    if ($dll.VersionInfo.FileVersion -ne $expected -or
        !(Test-Path -LiteralPath (Join-Path $QtBin $dll.Name) -PathType Leaf)) {
      throw "Unexpected Qt runtime $($dll.Name) ($($dll.VersionInfo.FileVersion)), expected kit $expected"
    }
  }
}

function Assert-WindowsInstallerVersion($Info, [string]$Expected) {
  # Inno Setup's loader stores ProductVersion in a fixed-width, space-padded
  # resource. Only trailing ASCII spaces are padding. Preserve the full suffix.
  $text = [string]$Info.ProductVersion
  $numeric = @($Info.ProductMajorPart, $Info.ProductMinorPart,
               $Info.ProductBuildPart, $Info.ProductPrivatePart) -join '.'
  $parts = @(($Expected -split '[-+]')[0] -split '\.')
  while ($parts.Count -lt 4) { $parts += '0' }
  if (!$Expected -or $text.TrimEnd([char]32) -cne $Expected -or $numeric -cne ($parts -join '.')) {
    throw "Installer ProductVersion='$text' (length $($text.Length)), numeric=$numeric, expected='$Expected'"
  }
}
