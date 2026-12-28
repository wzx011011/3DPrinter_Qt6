# Run with Windows PowerShell 5.1 or pwsh. Evaluate only the named pure
# checks and runners, never the top-level MSVC setup, product or benchmarks.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$verifyScript = Join-Path $root 'scripts/auto_verify_with_vcvars.ps1'
$stageScript = Join-Path $root 'scripts/perf/run_stage_bench.ps1'
$sliceScript = Join-Path $root 'scripts/perf/run_slice_gate.ps1'
$guiScript = Join-Path $root 'scripts/verify_windows_gui.ps1'
$functions = @{}
foreach ($scriptFile in @($verifyScript, $stageScript, $sliceScript, $guiScript)) {
    $errors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($scriptFile, [ref]$null, [ref]$errors)
    if ($errors.Count) { throw ($errors | Out-String) }
    foreach ($statement in $ast.EndBlock.Statements) {
        if ($statement -is [Management.Automation.Language.FunctionDefinitionAst]) {
            $functions[$statement.Name] = [scriptblock]::Create($statement.Extent.Text)
        }
    }
}
function Assert-True([bool]$Condition, [string]$Reason) {
    if (-not $Condition) { throw $Reason }
    Write-Host "PASS $Reason"
}
function Assert-Rejected([scriptblock]$Check, [string]$Reason) {
    $caught = $false
    try { & $Check } catch { $caught = $true }
    Assert-True $caught $Reason
}

. (Join-Path $root 'packaging/windows/release.ps1')
. $functions['Get-VerificationSuites']
. $functions['Get-RegisteredVehicleSuites']
. $functions['Test-VehicleInventory']
. $functions['Get-ShowIncludesEncoding']
. $functions['Test-CachedDependencyPaths']
. $functions['Write-Stage']
# Identical localized /showIncludes lines from consoles with different
# code pages. Keep the fixture bytes independent of the script encoding.
$cp936 = [byte[]](0xd7,0xa2,0xd2,0xe2,0x3a,0x20,0xb0,0xfc,0xba,0xac,0xce,0xc4,0xbc,0xfe,0x3a)
$cpUtf8 = [byte[]](0xe6,0xb3,0xa8,0xe6,0x84,0x8f,0x3a,0x20,0xe5,0x8c,0x85,0xe5,0x90,0xab,0xe6,0x96,0x87,0xe4,0xbb,0xb6,0x3a)
Assert-True ((Get-ShowIncludesEncoding $cp936) -eq 936) 'Recognize a CP936 showIncludes prefix'
Assert-True ((Get-ShowIncludesEncoding $cpUtf8) -eq 65001) 'Recognize a UTF-8 showIncludes prefix'
Assert-True ((Get-ShowIncludesEncoding ([Text.Encoding]::ASCII.GetBytes('Note: including file: x.h'))) -eq 0) 'Leave other toolchain languages unchanged'
$commit = 'a' * 40
$candidate = 'refs/heads/candidate/windows-verify-20261221'
foreach ($eventName in 'push','workflow_dispatch') {
    $identity = Get-WindowsReleaseIdentity $eventName $candidate $commit
    Assert-True (!$identity.Release -and !$identity.Version -and $identity.Artifact -eq "verify-$commit") "$eventName candidate is verification only"
}
$manual = Get-WindowsReleaseIdentity workflow_dispatch refs/heads/v1.2.3 $commit
Assert-True (!$manual.Release) 'A branch named like a tag is still verification only'
$shortTag = Get-WindowsReleaseIdentity push refs/tags/v5.16 $commit
Assert-True ($shortTag.Release -and $shortTag.Version -ceq '5.16') 'Historical Windows major.minor release tags remain supported'
$tag = Get-WindowsReleaseIdentity push refs/tags/v2.4.1-rc1+build5 $commit
Assert-True ($tag.Release -and $tag.Version -ceq '2.4.1-rc1+build5') 'Pushed release tag preserves suffix and metadata'
Assert-Rejected { Get-WindowsReleaseIdentity workflow_dispatch refs/tags/v2.4.1 $commit } 'Manual tag dispatch is rejected'
Assert-Rejected { Get-WindowsReleaseIdentity push refs/heads/main $commit } 'Other branch pushes are rejected'
Assert-Rejected { Get-WindowsReleaseIdentity push refs/tags/latest $commit } 'Non-version tag is rejected'
Assert-Rejected { Get-WindowsReleaseIdentity pull_request $candidate $commit } 'Unexpected events fail closed'

$discovery = '{"tests":[{"name":"AppToolTests"},{"name":"ColorRecipeTests","command":["C:/build/ColorRecipeTests.exe"]},{"name":"CadSandboxTests","command":["C:/Python312/python.exe","-B","-m","unittest","tests.cad.test_build123d_sandbox","-v"]},{"name":"ThreejsSandboxTests","command":["C:/Python312/python.exe","-B","-m","unittest","tests.cad.test_threejs_sandbox","-v"]},{"name":"ParamRegressionComparatorTests","command":["C:/Python312/python.exe","-B","-m","unittest","tests.param_regression.test_gcode_compare"]},{"name":"VehicleFitTests","command":["C:/cmake/bin/cmake.exe","-E","env","OWZX_FIT_QT_TEST=C:/build/QmlInteractiveUiTests.exe","C:/Users/runner/.cache/owzx-vehicle-fit/Scripts/python.exe","-I","-B","tests/cad/vehicle_fit_checks.py"]},{"name":"VehiclePanelTests","command":["C:/Users/runner/.cache/owzx-vehicle-fit/Scripts/python.exe","-I","-B","tests/cad/test_panel_parts.py"]},{"name":"CustomScriptTests","command":["C:/Python312/python.exe","-B","tests/custom.py"]},{"name":"PatchStateCheck"}]}'
$suites = @(Get-VerificationSuites @('AppToolTests') $discovery)
Assert-True (($suites -join ',') -ceq 'AppToolTests,ColorRecipeTests') 'Add configured Qt suites once without requiring absent platform targets or scripts'
$vehicle = @(Get-RegisteredVehicleSuites $discovery)
Assert-True (($vehicle -join ',') -ceq 'VehicleFitTests,VehiclePanelTests') 'Discover registered vehicle Python CTests separately for post-build CTest execution'
$fit = 'C:\Users\runner\.cache\owzx-vehicle-fit\Scripts\python.exe'
Assert-True (Test-VehicleInventory $discovery $fit) 'Reuse matching vehicle interpreter and Qt integration'
Assert-True (Test-VehicleInventory '{"tests":[]}' '') 'No vehicle registration without the optional interpreter'
Assert-True (!(Test-VehicleInventory $discovery '')) 'Removed interpreter invalidates the old registration'
Assert-True (!(Test-VehicleInventory '{"tests":[]}' $fit)) 'New interpreter requires configuration'
Assert-True (!(Test-VehicleInventory $discovery 'D:\runtime\python.exe')) 'Changed interpreter requires configuration'
Assert-True (!(Test-VehicleInventory ($discovery.Replace('VehiclePanelTests','OtherTests')) $fit)) 'Both Python suites must be registered'
Assert-True (!(Test-VehicleInventory ($discovery.Replace('OWZX_FIT_QT_TEST=', 'IGNORED=')) $fit)) 'Vehicle integration must run the real Qt test binary'
Assert-Rejected { Get-VerificationSuites @('AppToolTests','VisualRegressionTests') $discovery } 'Missing mandatory suite blocks discovery'

. $functions['Invoke-QtTestReport']
. $functions['Assert-ApplicationClosed']
. $functions['Assert-SliceReport']
. $functions['Invoke-SliceVerification']
. $functions['Assert-StageReport']
. $functions['Invoke-StageBenchmark']
. $functions['Complete-RegressionChecks']

function Get-Process([string]$Name) {
    if ($Name -eq 'OWzxSlicer') { return $runningFixture }
}
function Fail-Stage($Stage, $Message) { throw $Message }
function Complete-Gate($Code, $Phase, $Message) {
    return [pscustomobject]@{ Code = $Code; Phase = $Phase; Message = $Message }
}
function Stop-Process { throw 'Unexpected stop attempt' }
$runningFixture = [pscustomobject]@{ Id = 1234; SessionId = [Diagnostics.Process]::GetCurrentProcess().SessionId }
$problem = ''
try { Assert-ApplicationClosed } catch { $problem = $_.Exception.Message }
Assert-True ($problem -match 'Save your work.*1234') 'Existing user instance blocks verification without being terminated'
$runningFixture = $null
Assert-ApplicationClosed

foreach ($mask in 0..7) {
    $failed = @()
    if ($mask -band 1) { $failed += 'correctness' }
    if ($mask -band 2) { $failed += 'efficiency' }
    if ($mask -band 4) { $failed += 'step_profiles' }
    $result = Complete-RegressionChecks $failed
    if ($mask -eq 0) {
        Assert-True ($null -eq $result) 'All three slice checks can pass'
    } else {
        $expected = if ($mask -band 1) { 1 } else { 2 }
        Assert-True ($result.Code -eq $expected -and $result.Phase -eq $failed[0] -and
            $result.Message.EndsWith(($failed -join ', '))) "All failures retained for slice mask $mask"
    }
}
# Keep all fixture outputs local, including the native stderr log.
$here = Join-Path ([IO.Path]::GetTempPath()) ('owzx-gate-test-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $here
$oldReport = $env:PERF_BENCH_REPORT
Push-Location $here
try {
    $kit = (New-Item -ItemType Directory -Path (Join-Path $here 'kit')).FullName
    $oldBuild = (New-Item -ItemType Directory -Path (Join-Path $here 'legacy')).FullName
    $staged = (New-Item -ItemType Directory -Path (Join-Path $here 'staged')).FullName
    Set-Content -LiteralPath "$oldBuild/Qt6Lottie.dll" -Value 'stale'
    Set-Content -LiteralPath "$oldBuild/TKDESTEP.dll" -Value 'needed'
    Copy-WindowsNativeLibraries $oldBuild $staged
    Assert-True ((Test-Path "$staged/TKDESTEP.dll") -and !(Test-Path "$staged/Qt6Lottie.dll")) 'Stage OCCT without importing stale Qt DLLs'
    # Reuse a real version resource without assuming Qt is already installed.
    foreach ($lib in 'Qt6Core.dll','Qt6Quick.dll','Qt6Qml.dll') {
        Copy-Item -LiteralPath ([object].Assembly.Location) -Destination "$kit/$lib"
        Copy-Item -LiteralPath "$kit/$lib" -Destination $staged
    }
    Assert-WindowsQtRuntime $staged $kit
    $null = New-Item -ItemType Directory -Path "$staged/position"
    Set-Content -LiteralPath "$staged/position/qtposition_nmea.dll" -Value 'NMEA'
    Assert-Rejected { Assert-WindowsQtRuntime $staged $kit } 'Reject NMEA without Qt Serial Port'
    Copy-Item "$kit/Qt6Core.dll" "$kit/Qt6SerialPort.dll"
    Copy-Item "$kit/Qt6SerialPort.dll" $staged
    Assert-WindowsQtRuntime $staged $kit
    Copy-Item "$oldBuild/Qt6Lottie.dll" $staged
    Assert-Rejected { Assert-WindowsQtRuntime $staged $kit } 'Reject foreign Qt runtime'

    $cache = Join-Path $here 'CMakeCache.txt'
    Set-Content -LiteralPath $cache -Value 'CGAL_DIR:PATH=E:/deps/CGAL/lib/cmake/CGAL'
    Assert-True (Test-CachedDependencyPaths $cache @('-DCGAL_DIR=E:\deps\CGAL\lib\cmake\CGAL\')) 'Reuse the same CGAL package after path normalization'
    Assert-True (!(Test-CachedDependencyPaths $cache @('-DCGAL_DIR=E:/deps/other/lib/cmake/CGAL'))) 'Invalidate the configure cache for a changed CGAL package'
    $header = Join-Path $here 'buildinfo.h'
    Set-Content -LiteralPath $header -Value '#define OWZX_VERSION "2.4.1-rc1+build5"'
    Assert-True ((Get-WindowsPackageVersion $header $tag.Version) -ceq $tag.Version) 'Compile and installer versions agree'
    Assert-Rejected { Get-WindowsPackageVersion $header '2.4.1' } 'A stale compiled version blocks installation'
    Set-Content -LiteralPath $header -Value '#define OWZX_VERSION "2.4.0-dev"'
    Assert-True ((Get-WindowsPackageVersion $header '') -ceq '2.4.0-dev') 'Manual install uses compiled version instead of branch name'
    $info = [pscustomobject]@{
        ProductVersion = '2.4.0-dev'.PadRight(50)
        ProductMajorPart = 2; ProductMinorPart = 4; ProductBuildPart = 0; ProductPrivatePart = 0
    }
    Assert-WindowsInstallerVersion $info '2.4.0-dev'
    foreach ($bad in '2.4.0', '2.4.0-DEV', ' 2.4.0-dev', "2.4.0-dev`t", '') {
        $info.ProductVersion = $bad
        Assert-Rejected { Assert-WindowsInstallerVersion $info '2.4.0-dev' } 'Reject missing or altered product version'
    }
    $info.ProductVersion = '2.4.0-dev'
    $info.ProductBuildPart = 1
    Assert-Rejected { Assert-WindowsInstallerVersion $info '2.4.0-dev' } 'Reject inconsistent numeric product version'
    $info.ProductVersion = '2.4.1.7-rc1+build5'
    $info.ProductPrivatePart = 7
    Assert-WindowsInstallerVersion $info '2.4.1.7-rc1+build5'
    Add-Content -LiteralPath $header -Value '#define OWZX_VERSION "2.4.1"'
    Assert-Rejected { Get-WindowsPackageVersion $header '' } 'Ambiguous build version is rejected'
    $qt = Join-Path $here 'CliTests.ps1'
    $reportName = 'CliTests.verify.txt'
    @'
if ($null -ne $fixture) {
    Set-Content -LiteralPath ($args[1] -replace ',txt$', '') -Value $fixture
}
exit $fixtureExit
'@ | Set-Content -LiteralPath $qt
    $good = @(
        '********* Start testing of CliTests *********'
        'PASS   : CliTests::initTestCase()'
        'PASS   : CliTests::roundTrip()'
        'PASS   : CliTests::cleanupTestCase()'
        'Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 4ms'
        '********* Finished testing of CliTests *********'
    )
    $fixtureExit = 0
    $fixture = $good
    Assert-True ((Invoke-QtTestReport $qt $reportName) -eq 0) 'QtTest accepts a complete successful run'
    $fixture = $null
    Assert-True ((Invoke-QtTestReport $qt $reportName) -ne 0) 'A stale report cannot satisfy a missing run'
    $fixture = $good[0..3]
    Assert-True ((Invoke-QtTestReport $qt $reportName) -ne 0) 'Truncation before totals is a failure'
    foreach ($kind in 'failed', 'skipped', 'blacklisted') {
        $fixture = $good -replace "0 $kind", "1 $kind"
        Assert-True ((Invoke-QtTestReport $qt $reportName) -ne 0) "QtTest blocks $kind cases even with exit zero"
    }
    $fixture = $good -replace 'CliTests', 'OtherTests'
    Assert-True ((Invoke-QtTestReport $qt $reportName) -ne 0) 'A report for another suite cannot pass'
    $fixture = $good
    $fixtureExit = 17
    Assert-True ((Invoke-QtTestReport $qt $reportName) -eq 17) 'A native failure retains its exit code'

    # Exercise orchestration in a child scope. Keep real process/report
    # validation above separate from the controlled Ninja and suite exits.
    & {
        . $functions['Invoke-VerificationBuild']
        . $functions['Invoke-VerificationSuites']
        function Write-Stage($Stage, $Message) {}
        function Fail-Stage($Stage, $Message, $Code) { throw "$Code $Message" }
        $calls = New-Object 'System.Collections.Generic.List[string]'
        $testEnv = @{}
        foreach ($key in 'OWZX_VISREG_UPDATE_BASELINE','OWZX_VISREG_PAGE','GITHUB_ACTIONS','CMAKE_BUILD_PARALLEL_LEVEL') {
            $testEnv[$key] = [Environment]::GetEnvironmentVariable($key)
        }
        try {
            $env:OWZX_VISREG_UPDATE_BASELINE = $null
            $env:OWZX_VISREG_PAGE = $null
            $env:GITHUB_ACTIONS = 'true'
            $env:CMAKE_BUILD_PARALLEL_LEVEL = '3'
            function ninja {
                $global:LASTEXITCODE = 0
                if ($args[0] -eq '-t') { return 'test-slice-direct: phony' }
                $calls.Add(($args -join ' '))
                $global:LASTEXITCODE = $ninjaExit
            }
            $ninjaExit = 0
            Invoke-VerificationBuild @('FirstTests','LastTests','E2EWorkflowTests') $false
            Assert-True ($calls.Count -eq 1 -and $calls[0] -eq '-j3 -k 0 OWzxSlicer.exe PerfBench owzx-cli FirstTests LastTests E2EWorkflowTests test-slice-direct') 'Hosted build submits all targets together'
            $ninjaExit = 1
            Assert-Rejected { Invoke-VerificationBuild @('FirstTests') $true } 'Compiler failures block verification'
            Assert-True ($calls[1].Contains('owzx-render-bench')) 'Renderer target remains opt-in'
            $calls.Clear()
            function Invoke-QtTestReport($Exe, $ReportName) {
                $calls.Add($ReportName)
                if ($Exe -eq './FirstTests.exe') { return 17 }
                return 0
            }
            foreach ($suite in 'FirstTests','LastTests') {
                $null = New-Item -ItemType File -Path "$suite.exe"
            }
            $problem = ''
            try { Invoke-VerificationSuites @('FirstTests','MissingTests','LastTests') } catch { $problem = $_.Exception.Message }
            Assert-True ($problem -eq '17 Failed suites: FirstTests (17), MissingTests (1)' -and $calls.Count -eq 2 -and $calls[1] -eq 'LastTests.verify.txt') 'Collect independent failures and preserve the first exit'
            $env:OWZX_VISREG_PAGE = 'Home'
            Assert-Rejected { Invoke-VerificationSuites @('LastTests') } 'Filtered visual runs cannot satisfy verification'
            $env:OWZX_VISREG_PAGE = $null
            Invoke-VerificationSuites @('LastTests')
            Assert-True ($calls.Count -eq 3) 'All-green suites pass'
            $problem = ''
            try {
                Invoke-VerificationSuites @('FirstTests') { throw 'no frame' }
            } catch { $problem = $_.Exception.Message }
            Assert-True ($problem -eq '17 Failed suites: FirstTests (17), Launch (no frame)') 'Launch failure remains visible after a failed test'
            Assert-Rejected { Invoke-VerificationSuites @('LastTests') { throw 'early exit' } } 'Startup alone can block verification'
        } finally {
            foreach ($key in $testEnv.Keys) { [Environment]::SetEnvironmentVariable($key, $testEnv[$key]) }
        }
    }

    $bench = Join-Path $here 'PerfBench.ps1'
    $report = Join-Path $here 'stage_report.json'
    @'
if ($null -ne $fixture) {
    Set-Content -LiteralPath $env:PERF_BENCH_REPORT -Value $fixture -Encoding UTF8
}
exit $fixtureExit
'@ | Set-Content -LiteralPath $bench
    $normal = @{
        load_ms = 1; meshdata_ms = 0; scene_expand_ms = 2; pick_build_ms = 3
        pick_sweep_ms = 4; arrange_total_ms = 5
    }
    $slice = @{ slice_ms = 6; preview_parse_ms = 0; slice_gcode_bytes = 7; preview_layer_count = 8 }
    $models = @{
        '400k' = $normal + $slice
        '2m' = $normal
        multiplate = @{ load_ms = 1; plate_count = 4 } + $slice
    }
    $tiers = @('400k', '2m', 'multiplate')
    $fixture = @{ models = $models } | ConvertTo-Json -Depth 4
    $fixtureExit = 0
    $run = Invoke-StageBenchmark $bench $report $tiers $true
    Assert-True ($run.models.multiplate.plate_count -eq 4 -and (Test-Path $report)) 'Fresh complete stage report accepted'
    Assert-Rejected { Invoke-StageBenchmark $bench $report ($tiers + '5m') $true } 'Missing requested tier rejected'
    $fixtureExit = 42
    Assert-Rejected { Invoke-StageBenchmark $bench $report $tiers $true } 'Failing PerfBench cannot publish a complete report'
    $fixtureExit = 0
    $fixture = $null
    Assert-Rejected { Invoke-StageBenchmark $bench $report $tiers $true } 'Old stage report cannot satisfy a missing run'
    $fixture = '{'
    Assert-Rejected { Invoke-StageBenchmark $bench $report $tiers $true } 'Truncated JSON rejected'
    $run.models.'400k'.slice_ms = $null
    Assert-Rejected { Assert-StageReport $run $tiers $true } 'Missing slice timing rejected'
    Assert-StageReport $run $tiers $false
    $run.models.multiplate.preview_layer_count = 0
    Assert-Rejected { Assert-StageReport $run $tiers $false } 'Multiplate preview mandatory even with slice disabled'
    $run.models.'2m'.load_ms = -1
    Assert-Rejected { Assert-StageReport $run @('2m') $true } 'Negative timings rejected'
    $run.models.'2m'.load_ms = 'bad'
    Assert-Rejected { Assert-StageReport $run @('2m') $true } 'Non-numeric timings rejected'

    $shell = Join-Path $here 'shell.ps1'
    $gate = Join-Path $here 'slice.ps1'
    $summary = Join-Path $here 'slice.json'
    @'
if ($null -ne $fixture) {
    Set-Content -LiteralPath $summary -Value $fixture -Encoding UTF8
}
exit $fixtureExit
'@ | Set-Content -LiteralPath $shell
    $baselinePath = Join-Path $root 'tests/data/slice_gate_baseline.json'
    $baseline = Get-Content -LiteralPath $baselinePath -Raw -Encoding UTF8 | ConvertFrom-Json
    $profileRows = foreach ($model in $baseline.step_profiles.PSObject.Properties) {
        foreach ($step in $model.Value.steps_ms.PSObject.Properties) {
            $verdict = if ($step.Value -lt 20) { 'ok (below 20ms floor)' } else { 'ok' }
            @{ model = $model.Name; step = $step.Name; verdict = $verdict
               base_ms = $step.Value; cur_ms = $step.Value; delta_pct = 0 }
        }
    }
    $gateReport = @{
        mode = 'enforce'; exit_code = 0; phase = 'complete'; failed_phases = @()
        correctness = @(
            @{ key = 'sphere_400k'; verdict = 'PASS'; diffs = @() }
            @{ key = 'block_20xy'; verdict = 'PASS'; diffs = @() }
        )
        timing = @{ failed = $false; rows = @(
            @{ metric = 'slice_ms'; verdict = 'ok'; base = 100; cur = 100; limit = 25 }
            @{ metric = 'preview_parse_ms'; verdict = 'IMPROVED -10%'; base = 100; cur = 90; limit = 10 }
        ) }
        step_profiles = @{ failed = $false; rows = $profileRows }
    }
    $validReport = $gateReport | ConvertTo-Json -Depth 6
    $fixture = $validReport
    Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq 3) 'Required script must exist'
    Set-Content -LiteralPath $gate -Value 'throw "not a real gate"'
    Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq 0) 'Complete results matching the committed step inventory accepted'
    $fixture = $null
    Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq 3) 'Stale slice report rejected'
    $defects = [ordered]@{
        'missing model' = { $r.correctness = @($r.correctness[0]) }
        'duplicate model' = { $r.correctness[0].key = 'block_20xy' }
        'failed comparison' = { $r.correctness[0].verdict = 'FAIL' }
        'contradictory differences' = { $r.correctness[0].diffs = @('normalized_sha256') }
        'candidate baseline' = { $r.mode = 'establish-baseline' }
        'missing failed phases' = { $r.PSObject.Properties.Remove('failed_phases') }
        'missing metric' = { $r.timing.rows = @($r.timing.rows[0]) }
        'absent measurement' = { $r.timing.rows[0].cur = $null }
        'zero slice time' = { $r.timing.rows[0].cur = 0 }
        'duplicate metric' = { $r.timing.rows[0].metric = 'preview_parse_ms' }
        'regressed metric' = { $r.timing.rows[0].verdict = 'REGRESSION' }
        'missing timing flag' = { $r.timing.PSObject.Properties.Remove('failed') }
        'incomplete profile' = { $r.step_profiles.rows = @($r.step_profiles.rows | Select-Object -Skip 1) }
        'duplicate step' = { $r.step_profiles.rows[0] = $r.step_profiles.rows[1] }
        'unknown model' = { $r.step_profiles.rows[0].model = 'other' }
        'missing step flag' = { $r.step_profiles.PSObject.Properties.Remove('failed') }
        'non-numeric step' = { $r.step_profiles.rows[0].cur_ms = 'unknown' }
        'invalid step flag' = { $r.step_profiles.failed = 0 }
        'missing step' = { $r.step_profiles.rows[0].verdict = 'MISSING-KEY' }
        'new step' = { $r.step_profiles.rows[0].verdict = 'NEW-KEY' }
        'regressed step' = { $r.step_profiles.rows[0].verdict = 'REGRESSION' }
    }
    foreach ($case in $defects.GetEnumerator()) {
        $r = $validReport | ConvertFrom-Json
        & $case.Value
        $fixture = $r | ConvertTo-Json -Depth 6
        Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq 3) "Exit zero cannot mask $($case.Key)"
    }
    foreach ($fixtureExit in 1, 2, 3) {
        Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq $fixtureExit) "Slice exit $fixtureExit preserved"
    }
    $fixtureExit = 9
    Assert-True ((Invoke-SliceVerification $shell $gate $summary $baselinePath) -eq 3) 'Unexpected process failure classified as infrastructure'

    # Exercise the real gate preflight in a child shell with isolated files.
    # No product binary is present. The committed baseline must get as far as
    # the executable check, while incomplete inventories must fail earlier.
    $childShell = if ($PSVersionTable.PSEdition -eq 'Desktop') {
        Join-Path $PSHOME 'powershell.exe'
    } else { [Diagnostics.Process]::GetCurrentProcess().MainModule.FileName }
    $null = New-Item -ItemType Directory -Force -Path 'scripts/perf', 'tests/data'
    $childScript = Join-Path $here 'scripts/perf/run_slice_gate.ps1'
    Copy-Item -LiteralPath $sliceScript -Destination $childScript
    $childBaseline = Join-Path $here 'tests/data/slice_gate_baseline.json'
    $childReport = Join-Path $here 'build/perf_out/slice_gate_report.json'
    $cases = [ordered]@{
        'owzx-cli.exe not found' = {}
        'Baseline must cover' = { $b.models.PSObject.Properties.Remove('block_20xy') }
        'invalid correctness baseline' = { $b.models.block_20xy.stl = $b.models.sphere_400k.stl }
        'invalid step baseline' = { $b.step_profiles.overhang_tower.steps_ms = @{} }
        'invalid G-code summary' = { $b.models.block_20xy.PSObject.Properties.Remove('total_e') }
        'Infrastructure error' = { $b = $null }
    }
    foreach ($case in $cases.GetEnumerator()) {
        $b = Get-Content -LiteralPath $baselinePath -Raw -Encoding UTF8 | ConvertFrom-Json
        . $case.Value
        $text = if ($null -eq $b) { '{' } else { $b | ConvertTo-Json -Depth 8 }
        Set-Content -LiteralPath $childBaseline -Value $text -Encoding UTF8
        if (Test-Path -LiteralPath $childReport) { Remove-Item -LiteralPath $childReport -Force }
        & $childShell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $childScript | Out-Host
        $code = $LASTEXITCODE
        $result = Get-Content -LiteralPath $childReport -Raw -Encoding UTF8 | ConvertFrom-Json
        Assert-True ($code -eq 3 -and $result.exit_code -eq 3 -and $result.phase -eq 'infrastructure' -and
            $result.message.Contains($case.Key)) "Preflight reports $($case.Key) with exit 3"
    }
} finally {
    Pop-Location
    $env:PERF_BENCH_REPORT = $oldReport
    Remove-Item -LiteralPath $here -Recurse -Force
}
