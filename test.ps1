<# Runs the headless tests (build first with build.ps1). Exit code 0 = all passed.
   -Game KW -ProjectRoot <KW project>: the Kane's Wrath build (called by ..\CNC3-KW_Engine_Improvements\test.ps1). #>
param([ValidateSet('TW', 'KW')][string]$Game = 'TW', [string]$ProjectRoot)
$ErrorActionPreference = 'Stop'
$proj = if ($ProjectRoot) { (Resolve-Path -LiteralPath $ProjectRoot).Path } else { $PSScriptRoot }
$build = Join-Path $proj 'build'
$failed = 0
# The classic build's tests (build\), then the 2025 update build's (build\2025\, on sandbox\exe110 or exe13) if built.
foreach ($dir in @($build, (Join-Path $build '2025'))) {
    if (-not (Test-Path (Join-Path $dir 'd3d9.dll'))) { continue }
    if ($dir -ne $build) { Write-Host '== 2025 update build' }
    foreach ($t in Get-ChildItem $dir -Filter 'test_*.exe') {
        Write-Host "== $($t.Name)"
        Push-Location $dir; try { & $t.FullName; if ($LASTEXITCODE -ne 0) { $failed++ } } finally { Pop-Location }
    }
}
if ($failed) { Write-Host "$failed test program(s) failed"; exit 1 } else { Write-Host 'all test programs passed' }
Write-Host '== test_setup.ps1'
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'tests\test_setup.ps1') -Game $Game -ProjectRoot $proj
if ($LASTEXITCODE -ne 0) { Write-Host 'installer tests failed'; exit 1 }
