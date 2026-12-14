# Efficiency self-test harness: runs the stage-level PerfBench against the
# synthetic benchmark models and writes a machine-readable report.
#
# Usage (from anywhere):
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/perf/run_stage_bench.ps1
#
# Env overrides:
#   PERF_BENCH_TIERS   default "400k,2m" (append ",5m,grid" for the heavy tiers)
#   PERF_BENCH_SLICE   default "1" (slice+preview-parse the 400k tier)
#
# Standing rule (docs/perf-baseline.md): re-run this after perf-relevant
# changes; per-stage wall time must not regress beyond noise (~10%).

$ErrorActionPreference = 'Stop'

function Assert-StageReport($Report, [string[]]$Tiers, [bool]$IncludeSlice) {
    foreach ($tier in $Tiers) {
        $model = $Report.models.$tier
        if ($null -eq $model) { throw "Missing PerfBench tier: $tier" }
        $fields = @('load_ms')
        if ($tier -eq 'multiplate') {
            if ($model.plate_count -ne 4) { throw 'Expected four benchmark plates' }
        } else {
            $fields += 'meshdata_ms', 'scene_expand_ms', 'pick_build_ms', 'pick_sweep_ms', 'arrange_total_ms'
        }
        # PerfBench always slices multiplate, and never slices 2m/5m.
        if ($tier -eq 'multiplate' -or ($IncludeSlice -and $tier -notin '2m', '5m')) {
            $fields += 'slice_ms', 'preview_parse_ms', 'slice_gcode_bytes', 'preview_layer_count'
        }
        foreach ($field in $fields) {
            $value = $model.$field
            if (($value -isnot [int] -and $value -isnot [long] -and $value -isnot [double]) -or
                [double]::IsNaN($value) -or [double]::IsInfinity($value) -or $value -lt 0 -or
                ($field -in 'slice_gcode_bytes', 'preview_layer_count' -and $value -eq 0)) {
                throw "Missing or invalid PerfBench result: $tier.$field"
            }
        }
    }
}

function Invoke-StageBenchmark([string]$Exe, [string]$ReportPath, [string[]]$Tiers, [bool]$IncludeSlice) {
    # A successful process can still fail to open its report. Never read
    # the previous run's file, and retain failed runs for diagnosis.
    $directory = Join-Path (Split-Path -Parent $ReportPath) 'stage_runs'
    $null = New-Item -ItemType Directory -Force -Path $directory
    $fresh = Join-Path $directory ([guid]::NewGuid().ToString('N') + '.json')
    $previous = $env:PERF_BENCH_REPORT
    try {
        $env:PERF_BENCH_REPORT = $fresh
        & $Exe | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "PerfBench exited with code $LASTEXITCODE (see $fresh)" }
    } finally {
        $env:PERF_BENCH_REPORT = $previous
    }
    if (-not (Test-Path -LiteralPath $fresh -PathType Leaf)) { throw "Missing new report: $fresh" }
    $report = Get-Content -LiteralPath $fresh -Raw -Encoding UTF8 | ConvertFrom-Json
    Assert-StageReport $report $Tiers $IncludeSlice
    Copy-Item -LiteralPath $fresh -Destination $ReportPath -Force
    return $report
}

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$buildDir = Join-Path $repoRoot 'build'
$exe = Join-Path $buildDir 'PerfBench.exe'
$modelsDir = Join-Path $buildDir 'perf_models'
$reportPath = Join-Path $buildDir 'perf_out\stage_report.json'

if (-not (Test-Path $exe)) {
    Write-Error "PerfBench.exe not found at $exe -- run the canonical build first: scripts/auto_verify_with_vcvars.ps1"
}

if (-not $env:PERF_BENCH_TIERS) { $env:PERF_BENCH_TIERS = '400k,2m' }
$tiers = @($env:PERF_BENCH_TIERS.Split(',') | ForEach-Object { $_.Trim().ToLowerInvariant() })
$fixtures = @{
    '400k' = 'bench_sphere_400k.stl'
    '2m' = 'bench_sphere_2m.stl'
    '5m' = 'bench_sphere_5m.stl'
    grid = 'bench_grid_20x100k.stl'
    tower = 'bench_overhang_tower.stl'
    jumbo = 'bench_jumbo_200mm.stl'
}
$required = $tiers
if ($tiers -contains 'multiplate') { $required += '400k', 'tower', 'grid', 'orca_real' }
$paths = foreach ($tier in $required) {
    if ($fixtures.ContainsKey($tier)) { Join-Path $modelsDir $fixtures[$tier] }
    elseif ($tier -eq 'orca_real') { Join-Path $repoRoot 'third_party/OrcaSlicer/resources/handy_models/OrcaSliced.3mf' }
    elseif ($tier -eq 'block') { Join-Path $repoRoot 'tests/test_models/Block20XY.stl' }
    elseif ($tier -ne 'multiplate') { throw "Unknown PerfBench tier: '$tier'" }
}
if ($paths | Where-Object { (Split-Path -Parent $_) -eq $modelsDir -and -not (Test-Path -LiteralPath $_) }) {
    Write-Host '[perf] generating missing benchmark models...'
    python (Join-Path $repoRoot 'scripts\perf\gen_benchmark_models.py') $modelsDir --only-missing
    if ($LASTEXITCODE -ne 0) { Write-Error 'gen_benchmark_models.py failed' }
}
foreach ($path in $paths) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing PerfBench input: $path" }
}

$env:OWZX_PERF_LOG = '1'
$env:PERF_BENCH_MODELS_DIR = $modelsDir

# PerfBench links Qt6Test (the deployed app runtime does not carry it);
# resolve the Qt bin dir from the build's CMake cache.
$qtBin = (Get-Content (Join-Path $buildDir 'CMakeCache.txt') |
    Select-String -Pattern '^Qt6_DIR:[^=]*=(.*)$').Matches[0].Groups[1].Value |
    Split-Path -Parent | Split-Path -Parent | Split-Path -Parent
$qtBin = Join-Path $qtBin 'bin'
$env:PATH = "$qtBin;$env:PATH"
Write-Host "[perf] Qt bin: $qtBin"

Write-Host "[perf] running $exe (tiers=$env:PERF_BENCH_TIERS slice=$env:PERF_BENCH_SLICE)"
# Qt logging may not reach a redirected console for this target; the JSON
# stage report is the source of truth. Print it after the run so the
# baseline numbers are visible in the transcript.
$report = Invoke-StageBenchmark $exe $reportPath $tiers ($env:PERF_BENCH_SLICE -ne '0')
Write-Host "[perf] report: $reportPath"
foreach ($model in $report.models.PSObject.Properties) {
    Write-Host ("[perf] == {0} ==" -f $model.Name)
    $model.Value.PSObject.Properties | ForEach-Object {
        Write-Host ("[perf]   {0,-26} {1}" -f $_.Name, $_.Value)
    }
}
