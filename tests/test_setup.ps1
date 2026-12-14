<#
  Installer/uninstaller scenarios on throw-away fake game folders (build\setup_run\). Each scenario
  snapshots every file (name + SHA-256) before install and requires the exact same snapshot after
  uninstall. Needs sandbox\exe\<engine image> of the game; skips without it.
  -Game TW (default: TWEngine, cnc3game.dat) or KW (KWEngine, cnc3ep1.dat); -ProjectRoot: the project whose
  build\ and sandbox\ are used (default: this project).
#>
param([ValidateSet('TW', 'KW')][string]$Game = 'TW', [string]$ProjectRoot)
$ErrorActionPreference = 'Stop'
if (-not $ProjectRoot) { $ProjectRoot = Split-Path -Parent $PSScriptRoot }
$root = $ProjectRoot
if ($Game -eq 'KW') { $prod = 'KWEngine'; $exe = 'cnc3ep1.dat'; $sub = 'RetailExe\1.2'; $sub2025 = 'RetailExe\1.3'
    $origSha = '42A95042F8BE153CFE9594C21FC0FA7C9E44FF3221F59DF0F3B49565E7F7E23A'; $laaSha = '14CE459E52366A176CC4B9F1E659089D19DA22404060481B61A1CB35C00286AD' }
else { $prod = 'TWEngine'; $exe = 'cnc3game.dat'; $sub = 'RetailExe\1.9'; $sub2025 = 'RetailExe\1.10'
    $origSha = 'FB0CB9BBE40AD429743DDABE614150514FFFA9DDBDE1E091A7760E9AB8C21958'; $laaSha = '8864CF6FD29562643F24BB27ADDEE2EA102FEEC8CF753C47358740D8D52489F7' }
$setup = Join-Path $root "build\${prod}Setup.exe"
$engine = Join-Path $root "sandbox\exe\$exe"
if (-not (Test-Path $engine)) { Write-Host 'SKIP no sandbox engine image'; exit 0 }
# Optional: another build of the game file (the 2025 update) for the any-build scenario.
$other = if ($env:TWENG_OTHER_EXE) { $env:TWENG_OTHER_EXE } elseif ($Game -eq 'TW') { Join-Path $root "sandbox\exe110\$exe" } else { Join-Path $root "sandbox\exe13\$exe" }
$run = Join-Path $root 'build\setup_run'
$script:fail = 0
function Check($ok, $what) { if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what"; $script:fail++ } }
function Snapshot($dir) {
    Get-ChildItem -LiteralPath $dir -Recurse -File | Sort-Object FullName | ForEach-Object {
        "{0} {1}" -f $_.FullName.Substring($dir.Length), (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash }
}
function NewGame([string]$name, [scriptblock]$prep) {
    $g = Join-Path $run $name; if (Test-Path $g) { Remove-Item -Recurse -Force $g }
    $exeDir = Join-Path $g $sub; New-Item -ItemType Directory -Force $exeDir | Out-Null
    Copy-Item $engine (Join-Path $exeDir $exe)
    Set-Content -LiteralPath (Join-Path $exeDir 'config.txt') -Value 'add-big *.big'
    if ($prep) { & $prep $exeDir }
    return $g
}
function Setup([string[]]$a) { $out = & $setup @a 2>&1 | Out-String; return @{ Code = $LASTEXITCODE; Out = $out } }

# 1. Clean install and uninstall restore the folder exactly.
$g = NewGame 'clean' $null; $before = Snapshot $g
$r = Setup @('install', '--path', $g, '--yes'); Check ($r.Code -eq 0) 'clean: install exit 0'
$x = Join-Path $g $sub
Check ((Test-Path "$x\d3d9.dll") -and (Test-Path "$x\$prod.ini") -and (Test-Path "$x\$prod.install.txt")) 'clean: files and manifest present'
$r = Setup @('status', '--path', $g); Check ($r.Out -match "${prod}: installed" -and $r.Code -eq 0) 'clean: status reports installed + supported'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0) 'clean: uninstall exit 0'
Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'clean: folder identical after uninstall'

# 2. A foreign d3d9.dll is kept and chained, then restored.
$g = NewGame 'foreign' { param($d) [IO.File]::WriteAllBytes("$d\d3d9.dll", [Text.Encoding]::ASCII.GetBytes('MZ fake wrapper')) }; $before = Snapshot $g
$r = Setup @('install', '--path', $g, '--yes'); $x = Join-Path $g $sub
Check ($r.Code -eq 0 -and (Test-Path "$x\d3d9_chained.dll")) 'foreign: wrapper kept as d3d9_chained.dll'
Check ((Get-Content "$x\$prod.ini" -Raw) -match 'Chain=d3d9_chained.dll') 'foreign: Chain= set'
$r = Setup @('uninstall', '--path', $g, '--yes')
Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'foreign: folder identical after uninstall'

# 3. A user TWEngine.ini is backed up and restored.
$g = NewGame 'userini' { param($d) Set-Content "$d\$prod.ini" '[Profiler]`r`nEnabled=1' }; $before = Snapshot $g
$r = Setup @('install', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Test-Path "$g\$sub\${prod}_backup\$prod.ini")) 'userini: backed up'
$r = Setup @('uninstall', '--path', $g, '--yes')
Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'userini: folder identical after uninstall'

# 3b. Reinstall keeps the player's ini values, adds keys missing from it, keeps the player's own keys.
$g = NewGame 'inikeep' $null; $before = Snapshot $g; $x = Join-Path $g $sub
$r = Setup @('install', '--path', $g, '--yes')
$ini = Get-Content "$x\$prod.ini" -Raw
$ini = $ini -replace '(?m)^FastRenderLock=1', 'FastRenderLock=0' -replace '(?m)^PartitionPrefetch=1\r?\n', ''
$ini = $ini -replace '(?m)^\[Engine\]', "[Engine]`r`nMyOwnKey=7"
[IO.File]::WriteAllText("$x\$prod.ini", $ini)
$r = Setup @('install', '--path', $g, '--yes'); $ini = Get-Content "$x\$prod.ini" -Raw
Check ($r.Code -eq 0 -and $ini -match '(?m)^FastRenderLock=0') 'inikeep: reinstall keeps a changed value'
Check ($ini -match '(?m)^PartitionPrefetch=1') 'inikeep: a key missing from the old ini is added with its default'
Check ($ini -match '(?m)^MyOwnKey=7') "inikeep: the player's own key is kept"
Check ($ini -match '(?m)^; ') 'inikeep: the comments of the new ini are there'
$r = Setup @('uninstall', '--path', $g, '--yes')
Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'inikeep: folder identical after uninstall'
# 3c. A player's own ini (no install record): its values are used, the new keys are added, the original is restored on uninstall.
$g = NewGame 'iniown' { param($d) [IO.File]::WriteAllText("$d\$prod.ini", "[Engine]`r`nFastRenderLock=0`r`n") }; $before = Snapshot $g; $x = Join-Path $g $sub
$r = Setup @('install', '--path', $g, '--yes'); $ini = Get-Content "$x\$prod.ini" -Raw
Check ($r.Code -eq 0 -and $ini -match '(?m)^FastRenderLock=0' -and $ini -match '(?m)^PartitionPrefetch=1') "iniown: the player's value is used and the other keys are added"
$r = Setup @('uninstall', '--path', $g, '--yes')
Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'iniown: folder identical after uninstall'

# 4. Unsupported executable: refused, nothing changed.
# No exact-file gate: a file whose hash differs installs (on TW, with the anchors, it is still the 1.9 layout); another
# build installs with a note and the 4 GB flag left alone; only a non-executable is refused. Uninstall is exact.
$g = NewGame 'changed' { param($d) $b = [IO.File]::ReadAllBytes("$d\$exe"); $b[0x2000] = $b[0x2000] -bxor 1; [IO.File]::WriteAllBytes("$d\$exe", $b) }
$before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
Check ($r.Code -eq 0 -and ($Game -ne 'TW' -or $r.Out -notmatch 'Note:')) 'changed file (new hash): installed'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'changed file: folder identical after uninstall'
# The 2025 update: with its DLL in the installer (build\2025\), it is a supported build with its own folder.
$dll2025 = Join-Path $root 'build\2025\d3d9.dll'
if ((Test-Path $other) -and (Test-Path $dll2025)) {
    $sha2025 = (Get-FileHash -Algorithm SHA256 $dll2025).Hash; $shaFix = (Get-FileHash -Algorithm SHA256 (Join-Path $root 'build\2025\dinput8.dll')).Hash; $shaClassic = (Get-FileHash -Algorithm SHA256 (Join-Path $root 'build\d3d9.dll')).Hash
    # 2025 folder alone: its own DLL, the full feature set, exact uninstall.
    $g = Join-Path $run 'u2025'; $d = Join-Path $g $sub2025; New-Item -ItemType Directory -Force $d | Out-Null; Copy-Item $other (Join-Path $d $exe)
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes'); $st = Setup @('status', '--path', $g)
    Check ($r.Code -eq 0 -and $r.Out -notmatch 'Note:' -and $st.Out -match '2025 update\) code layout \(all engine features' -and (Get-FileHash -Algorithm SHA256 "$d\d3d9.dll").Hash -eq $sha2025) '2025 build: installed with the 2025 DLL and every feature'
    Check ((Get-FileHash -Algorithm SHA256 "$d\dinput8.dll").Hash -eq $shaFix -and (Get-Content "$d\$prod.ini" -Raw) -match '(?m)^AppNameRegionFix=1') '2025 build: the startup fix (dinput8.dll) installed, switch on'
    $r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) '2025 build: folder identical after uninstall'
    # Another program's dinput8.dll in the 2025 folder: kept as dinput8_chained.dll, back in place after uninstall.
    $g = Join-Path $run 'u2025di8'; $d = Join-Path $g $sub2025; New-Item -ItemType Directory -Force $d | Out-Null; Copy-Item $other (Join-Path $d $exe)
    Copy-Item (Join-Path $root 'build\sample_plugin.dll') "$d\dinput8.dll"; $shaForeign = (Get-FileHash -Algorithm SHA256 "$d\dinput8.dll").Hash
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
    Check ($r.Code -eq 0 -and (Get-FileHash -Algorithm SHA256 "$d\dinput8_chained.dll").Hash -eq $shaForeign -and (Get-FileHash -Algorithm SHA256 "$d\dinput8.dll").Hash -eq $shaFix) '2025 build: a foreign dinput8.dll is kept as dinput8_chained.dll'
    $r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) '2025 build: foreign dinput8.dll back in place after uninstall'
    # Both builds in one game folder: each gets its DLL, one manifest each, uninstall restores both.
    $g = NewGame 'bothbuilds' $null; $d = Join-Path $g $sub2025; New-Item -ItemType Directory -Force $d | Out-Null; Copy-Item $other (Join-Path $d $exe)
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
    Check ($r.Code -eq 0 -and (Get-FileHash -Algorithm SHA256 "$g\$sub\d3d9.dll").Hash -eq $shaClassic -and (Get-FileHash -Algorithm SHA256 "$d\d3d9.dll").Hash -eq $sha2025 -and (Test-Path "$g\$sub\$prod.install.txt") -and (Test-Path "$d\$prod.install.txt") -and (Test-Path "$d\dinput8.dll") -and -not (Test-Path "$g\$sub\dinput8.dll")) 'both builds: each folder gets its own DLL and manifest; the startup fix only in the 2025 folder'
    $r = Setup @('status', '--path', $g); Check ($r.Code -eq 0 -and ([regex]::Matches($r.Out, "${prod}: installed")).Count -eq 2) 'both builds: status lists both as installed'
    $r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'both builds: game folder identical after uninstall'
    # A 2025 executable in the classic folder: picked by its code layout, so it gets the 2025 DLL.
    $g = NewGame 'swapped' { param($x) Copy-Item -Force $other "$x\$exe" }
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
    Check ($r.Code -eq 0 -and (Get-FileHash -Algorithm SHA256 "$g\$sub\d3d9.dll").Hash -eq $sha2025) '2025 exe in the classic folder: gets the 2025 DLL'
    $r = Setup @('uninstall', '--path', $g, '--yes'); Check ((Compare-Object $before (Snapshot $g)) -eq $null) '2025 exe in the classic folder: identical after uninstall'
} elseif (Test-Path $other) {
    $g = NewGame 'otherbuild' { param($d) Copy-Item -Force $other "$d\$exe" }
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes', '--laa')
    # The 4 GB flag is left as the file has it: off stays off (it is tested on the build's own engine only), and a build
    # that ships with it on (Kane's Wrath 1.3) keeps it.
    Check ($r.Code -eq 0 -and $r.Out -match 'code layout' -and $r.Out -match '4 GB flag is (left off|already on)') 'other build: installed with a note, 4 GB flag left as it is'
    $r = Setup @('uninstall', '--path', $g, '--yes'); Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'other build: folder identical after uninstall'
} else { Write-Host "SKIP other build (no $other)" }
$g = NewGame 'unsupported' { param($d) [IO.File]::WriteAllBytes("$d\$exe", [Text.Encoding]::ASCII.GetBytes('not an executable')) }
$before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
Check ($r.Code -ne 0 -and $r.Out -match 'not a 32-bit Windows executable') 'not an executable: refused'
Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'unsupported: nothing changed'

# 4b. The other game's executable under this game's file name (KW exe for TWEngine, TW exe for KWEngine): refused.
$other = if ($Game -eq 'KW') { Join-Path $root '..\CNC3-TW_Engine_Improvements\sandbox\exe\cnc3game.dat' } else { Join-Path $root '..\CNC3-KW_Engine_Improvements\sandbox\exe\cnc3ep1.dat' }
if (Test-Path $other) {
    $g = NewGame 'othergame' { param($d) Copy-Item -Force $other "$d\$exe" }
    $before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes')
    Check ($r.Code -ne 0 -and $r.Out -match 'executable: install' -and (Compare-Object $before (Snapshot $g)) -eq $null) 'other game: the other edition''s executable is refused, nothing changed'
} else { Write-Host 'SKIP other game: its sandbox image is not present' }

# 5. Large Address Aware copy is accepted.
$g = NewGame 'laa' { param($d) $b = [IO.File]::ReadAllBytes("$d\$exe"); $pe = [BitConverter]::ToInt32($b, 0x3c); $b[$pe + 22] = $b[$pe + 22] -bor 0x20; [IO.File]::WriteAllBytes("$d\$exe", $b) }
$before = Snapshot $g; $r = Setup @('install', '--path', $g, '--yes'); Check ($r.Code -eq 0) 'laa: install accepted'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'laa: folder identical after uninstall'

# 6. Reinstall over an install, then uninstall.
$g = NewGame 'reinstall' { param($d) [IO.File]::WriteAllBytes("$d\d3d9.dll", [Text.Encoding]::ASCII.GetBytes('MZ other')) }; $before = Snapshot $g
$null = Setup @('install', '--path', $g, '--yes'); $r = Setup @('install', '--path', $g, '--yes'); Check ($r.Code -eq 0) 'reinstall: second install exit 0'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'reinstall: folder identical after uninstall'

# 7. Dry run changes nothing.
$g = NewGame 'dry' $null; $before = Snapshot $g
$r = Setup @('install', '--path', $g, '--dry-run'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'dry-run: nothing changed'

# 8. d3d9.dll replaced by another program after install: uninstall refuses and touches nothing.
$g = NewGame 'tampered' $null; $null = Setup @('install', '--path', $g, '--yes'); $x = Join-Path $g $sub
[IO.File]::WriteAllBytes("$x\d3d9.dll", [Text.Encoding]::ASCII.GetBytes('MZ someone else')); $mid = Snapshot $g
$r = Setup @('uninstall', '--path', $g, '--yes')
Check ($r.Code -ne 0 -and (Compare-Object $mid (Snapshot $g)) -eq $null) 'tampered: uninstall refused, nothing changed'

# 9. Optional 4 GB flag (--laa) on an exe without it: exactly the known two-byte edit, kept on reinstall,
#    cleared by uninstall (byte-exact original); never touches a flag set by someone else.
$clear = { param($d) $b = [IO.File]::ReadAllBytes("$d\$exe"); $pe = [BitConverter]::ToInt32($b, 0x3c); $b[$pe + 22] = $b[$pe + 22] -band 0xDF; [IO.File]::WriteAllBytes("$d\$exe", $b) }
function ExeSha($g) { (Get-FileHash -Algorithm SHA256 (Join-Path $g "$sub\$exe")).Hash }
$g = NewGame 'laaopt' $clear; $before = Snapshot $g
Check ((ExeSha $g) -eq $origSha) 'laa-opt: test exe is the original (flag off)'
$r = Setup @('install', '--path', $g, '--dry-run', '--laa'); Check ($r.Code -eq 0 -and $r.Out -match 'set the 4 GB flag' -and (Compare-Object $before (Snapshot $g)) -eq $null) 'laa-opt: dry run plans the flag, changes nothing'
$r = Setup @('install', '--path', $g, '--yes', '--laa'); Check ($r.Code -eq 0 -and (ExeSha $g) -eq $laaSha) 'laa-opt: install --laa gives the known 4 GB-patched hash'
$r = Setup @('status', '--path', $g); Check ($r.Out -match "Large Address Aware\) in $([regex]::Escape($exe)): on \(set by $prod") 'laa-opt: status reports the flag as set by TWEngine'
$r = Setup @('install', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (ExeSha $g) -eq $laaSha) 'laa-opt: reinstall keeps the flag'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (ExeSha $g) -eq $origSha -and (Compare-Object $before (Snapshot $g)) -eq $null) 'laa-opt: uninstall restores the original exe and folder exactly'
# flag already on (another tool): left alone, no record
$g = NewGame 'laaother' $null; $before = Snapshot $g
$r = Setup @('install', '--path', $g, '--yes', '--laa'); Check ($r.Code -eq 0 -and $r.Out -match 'already on' -and (ExeSha $g) -eq $laaSha) 'laa-other: flag already on is left as it is'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (ExeSha $g) -eq $laaSha -and (Compare-Object $before (Snapshot $g)) -eq $null) 'laa-other: uninstall does not clear a flag it did not set'
# exe restored by someone else (e.g. Steam file check) after install: uninstall leaves it, still exact
$g = NewGame 'laarestored' $clear; $before = Snapshot $g
$null = Setup @('install', '--path', $g, '--yes', '--laa'); & $clear (Join-Path $g $sub)
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ($r.Code -eq 0 -and (Compare-Object $before (Snapshot $g)) -eq $null) 'laa-restored: uninstall after an external restore leaves the original'
# interactive: the question is asked and answered yes
$g = NewGame 'laaask' $clear; $before = Snapshot $g
$out = "y`ny`n" | & $setup install --path $g 2>&1 | Out-String
Check ($out -match 'Also set the 4 GB flag\?' -and (ExeSha $g) -eq $laaSha) 'laa-ask: interactive install asks and sets the flag on yes'
$r = Setup @('uninstall', '--path', $g, '--yes'); Check ((Compare-Object $before (Snapshot $g)) -eq $null) 'laa-ask: uninstall exact'
# --yes without --laa never sets it
$g = NewGame 'laano' $clear
$null = Setup @('install', '--path', $g, '--yes'); Check ((ExeSha $g) -eq $origSha) 'laa-no: install --yes without --laa leaves the exe untouched'

Remove-Item -Recurse -Force $run
if ($script:fail) { Write-Host "FAILED ($script:fail)"; exit 1 } else { Write-Host 'ALL PASSED' }
