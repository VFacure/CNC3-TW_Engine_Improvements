<# Runs the headless tests (build first with build.ps1). Exit code 0 = all passed.
   -Game KW -ProjectRoot <KW project>: the Kane's Wrath build (called by ..\CNC3-KW_Engine_Improvements\test.ps1). #>
param([ValidateSet('TW', 'KW')][string]$Game = 'TW', [string]$ProjectRoot)
$ErrorActionPreference = 'Stop'
$proj = if ($ProjectRoot) { (Resolve-Path -LiteralPath $ProjectRoot).Path } else { $PSScriptRoot }
$build = Join-Path $proj 'build'
$failed = 0
foreach ($t in Get-ChildItem $build -Filter 'test_*.exe') {
    Write-Host "== $($t.Name)"
    Push-Location $build; try { & $t.FullName; if ($LASTEXITCODE -ne 0) { $failed++ } } finally { Pop-Location }
}
if ($failed) { Write-Host "$failed test program(s) failed"; exit 1 } else { Write-Host 'all test programs passed' }
Write-Host '== test_setup.ps1'
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'tests\test_setup.ps1') -Game $Game -ProjectRoot $proj
if ($LASTEXITCODE -ne 0) { Write-Host 'installer tests failed'; exit 1 }
