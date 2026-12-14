# One benchmark run on a saved skirmish: -Game TW|KW, -Build 1.9|1.10 (TW, default 1.9) or 1.2|1.3 (KW, default 1.2).
#
#   pwsh -File tools\bench\run_load.ps1 -Out profiles\x\feature_1.txt -Engine 1 -D3D12 0 -Set 'Engine.MyFeature=1'
#
# What it does: takes the shared game lock (optional), backs up TWEngine.ini and TWD3D12.ini, sets [Engine] Enabled,
# [D3D12] Enabled and any extra Section.Key=Value pairs, launches the game with the player's normal settings
# (full screen, no -win), opens Skirmish > Load and loads the first save in the list, waits until the simulation
# advances, waits OffsetSec more, presses the profiler hotkey (Scroll Lock) for a CaptureSeconds capture, copies
# the new TWEngine_profile_*.txt to -Out, quits the game, restores both inis byte for byte and frees the lock.
#
# Menu clicks are in 2560x1080 client pixels (the owner's resolution). The save to load must be the newest one
# (top row of the Load list). The game window is visible while it runs; nothing else opens a window.
param(
    [Parameter(Mandatory)][string]$Out,
    [ValidateSet(0, 1)][int]$Engine = 1,
    [ValidateSet(0, 1)][int]$D3D12 = 0,
    [string[]]$Set = @(),
    [int]$CaptureSeconds = 360,
    [int]$OffsetSec = 15,
    [string]$GameDir = 'D:\SteamLibrary\steamapps\common\Command and Conquer 3 Tiberium Wars',
    [string]$LockFile = '',          # e.g. ...\TW_GAME_LOCK.txt; empty = no lock
    [string]$LockOwner = $env:USERNAME,
    [int]$LockStaleMinutes = 25,
    [ValidateSet('TW', 'KW')][string]$Game = 'TW',
    [ValidateSet('', '1.9', '1.10', '1.2', '1.3')][string]$Build = '',
    [string]$SkuDef = ''             # another .SkuDef file name in the game folder (default: the build's stock one)
)
$ErrorActionPreference = 'Stop'
if (-not $Build) { $Build = if ($Game -eq 'KW') { '1.2' } else { '1.9' } }
$kwDir = "D:\SteamLibrary\steamapps\common\Command and Conquer 3 - Kane's Wrath"
$builds = @{   # TheGameLogic per build (the frame counter is at +0x38 in all four)
    'TW 1.9'  = @{ Dir = $GameDir; Exe = 'cnc3game.dat'; Sku = 'CNC3_english_1.9.SkuDef'; Logic = 0xC0CA7C }
    'TW 1.10' = @{ Dir = $GameDir; Exe = 'cnc3game.dat'; Sku = 'CNC3_english_1.10.SkuDef'; Logic = 0xBEE574 }
    'KW 1.2'  = @{ Dir = $kwDir; Exe = 'cnc3ep1.dat'; Sku = 'CNC3EP1_english_1.2.SkuDef'; Logic = 0xC09AF0 }
    'KW 1.3'  = @{ Dir = $kwDir; Exe = 'cnc3ep1.dat'; Sku = 'CNC3EP1_english_1.3.SkuDef'; Logic = 0xBF7F98 }
}
$K = $builds["$Game $Build"]; if (-not $K) { throw "no build $Game $Build" }
if ($SkuDef) { $K.Sku = $SkuDef }
$K.Sub = "RetailExe\$Build"; $K.P = $Game
# Main menu Skirmish and Load Skirmish (2560x1080 client pixels; every later screen is at the same place in both games)
$K.Sk = if ($Game -eq 'KW') { 992, 326 } else { 1013, 428 }; $K.Ld = if ($Game -eq 'KW') { 1242, 395 } else { 1262, 495 }
if ($Game -eq 'KW' -and -not $PSBoundParameters.ContainsKey('GameDir')) { $GameDir = $K.Dir }
$LogicGlobal = $K.Logic
. "$PSScriptRoot\ui.ps1"; . "$PSScriptRoot\logicframe.ps1"
Add-Type -Namespace W -Name K -MemberDefinition '[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern void keybd_event(byte v, byte s, uint f, System.UIntPtr e);' -ErrorAction SilentlyContinue
$E = Join-Path $GameDir $K.Sub
$Out = [IO.Path]::GetFullPath($Out); New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$tag = "[$(Split-Path $Out -Leaf)]"

function Get-GameRunning { [bool](Get-CimInstance Win32_Process -Filter "Name='cnc3game.dat' OR Name='cnc3ep1.dat'") }   # either game: one at a time
function Enter-Lock {
    if (-not $LockFile) { return }
    while ($true) {
        if (Test-Path $LockFile) {
            $age = ((Get-Date) - (Get-Item $LockFile).LastWriteTime).TotalMinutes
            if ($age -gt $LockStaleMinutes -and -not (Get-GameRunning)) { "$tag stale lock ($([int]$age) min) removed: $(Get-Content $LockFile -Raw)"; Remove-Item $LockFile -Force }
            else { "$tag lock held: $((Get-Content $LockFile -Raw).Trim()); retry in 2 min"; Start-Sleep 120; continue }
        }
        try { $fs = [IO.File]::Open($LockFile, 'CreateNew', 'Write'); $w = New-Object IO.StreamWriter $fs; $w.Write("$LockOwner $(Get-Date -f 'yyyy-MM-dd HH:mm:ss') benchmark run"); $w.Close(); return }
        catch [IO.IOException] { Start-Sleep 5 }
    }
}
function Exit-Lock { if ($LockFile -and (Test-Path $LockFile) -and ((Get-Content $LockFile -Raw) -like "$LockOwner *")) { Remove-Item $LockFile -Force } }
function Set-Ini([string]$File, [string]$Section, [string]$Key, [string]$Val) {
    $l = [Collections.Generic.List[string]](Get-Content $File); $in = $false; $done = $false
    for ($i = 0; $i -lt $l.Count; $i++) { if ($l[$i] -match '^\[(.+)\]') { $in = ($Matches[1] -eq $Section); continue }; if ($in -and $l[$i] -match "^$Key=") { $l[$i] = "$Key=$Val"; $done = $true } }
    if (-not $done) { $s = $l.FindIndex({ param($x) $x -eq "[$Section]" }); if ($s -lt 0) { throw "no [$Section] in $File" }; $l.Insert($s + 1, "$Key=$Val") }
    [IO.File]::WriteAllText($File, ($l -join "`r`n") + "`r`n", [Text.Encoding]::ASCII)
}
function Remove-IniKey([string]$File, [string]$Key) { $l = Get-Content $File | ? { $_ -notmatch "^$Key=" }; [IO.File]::WriteAllText($File, ($l -join "`r`n") + "`r`n", [Text.Encoding]::ASCII) }
function Send-Esc { [W.K]::keybd_event(0x1B, 0x01, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80; [W.K]::keybd_event(0x1B, 0x01, 2, [UIntPtr]::Zero) }

Enter-Lock
$iniE = Join-Path $E "$($K.P)Engine.ini"; $iniD = Join-Path $E "$($K.P)D3D12.ini"
$hasD = Test-Path $iniD   # no Direct3D 12 package in this folder: nothing to switch or restore
$bakE = [IO.File]::ReadAllBytes($iniE); $bakD = if ($hasD) { [IO.File]::ReadAllBytes($iniD) } else { $null }
$p = $null
try {
    if (Get-GameRunning) { throw 'the game is already running' }
    Set-Ini $iniE 'Engine' 'Enabled' $Engine; if ($hasD) { Set-Ini $iniD 'D3D12' 'Enabled' $D3D12 }
    Set-Ini $iniE 'Profiler' 'Enabled' 1; Set-Ini $iniE 'Profiler' 'CaptureSeconds' $CaptureSeconds; Remove-IniKey $iniE 'StartOnLoad'
    foreach ($kv in $Set) { if ($kv -notmatch '^(\w+)\.(\w+)=(.*)$') { throw "bad -Set '$kv' (want Section.Key=Value)" }; $f = if ($Matches[1] -eq 'D3D12') { $iniD } else { $iniE }; Set-Ini $f $Matches[1] $Matches[2] $Matches[3] }
    $before = @(Get-ChildItem (Join-Path $E "$($K.P)Engine_profile_*.txt") -ErrorAction SilentlyContinue | % FullName)
    $loaded = $false
    for ($try = 1; $try -le 4 -and -not $loaded; $try++) {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; Start-Sleep 15 }
        $psi = New-Object Diagnostics.ProcessStartInfo; $psi.FileName = Join-Path $E $K.Exe; $psi.WorkingDirectory = $E; $psi.UseShellExecute = $false
        $psi.Arguments = "-config `"$GameDir\$($K.Sku)`""
        $p = [Diagnostics.Process]::Start($psi); "$tag launched pid $($p.Id) (try $try) $(Get-Date -f HH:mm:ss)"; Start-Sleep 30
        $c = Get-ClientRect
        if ($c -and $c.W -eq 407) { "$tag startup error dialog (mapmetadata.manifest); relaunching"; [UI]::Click($c.X + 360, $c.Y + 360, 90); Start-Sleep 3; continue }
        [void][UI]::SetForegroundWindow((Get-GameWindow)); Start-Sleep 1
        Click-Game ($K.Sk[0]) ($K.Sk[1]); Start-Sleep 3; Click-Game ($K.Ld[0]) ($K.Ld[1]); Start-Sleep 4; Click-Game 1178 998; $tl = Get-Date   # Skirmish > Load > Load
        for ($i = 0; $i -lt 40; $i++) { Start-Sleep 3; $f = Get-LogicFrame $p.Id; if ($f -gt 0) { $loaded = $true; break } }
        if (-not $loaded) { "$tag load did not start (frame $f)" }
    }
    if (-not $loaded) { throw 'load failed' }
    $f0 = Get-LogicFrame $p.Id; while ((Get-LogicFrame $p.Id) -le $f0 + 2) { Start-Sleep 1 }
    "$tag battle resumed $([int]((Get-Date) - $tl).TotalSeconds) s after Load (frame $(Get-LogicFrame $p.Id))"
    Start-Sleep -Seconds $OffsetSec
    [void][UI]::SetForegroundWindow((Get-GameWindow)); Start-Sleep -Milliseconds 300
    $fs0 = Get-LogicFrame $p.Id; Press-Key 0x91; "$tag capture started at logic frame $fs0 $(Get-Date -f HH:mm:ss)"
    Start-Sleep -Seconds ($CaptureSeconds + 15)
    $fe = Get-LogicFrame $p.Id
    $new = Get-ChildItem (Join-Path $E "$($K.P)Engine_profile_*.txt") | ? { $before -notcontains $_.FullName } | Sort-Object LastWriteTime | Select-Object -Last 1
    if (-not $new) { throw 'no report written' }
    Copy-Item $new.FullName $Out -Force
    "$tag report $($new.Name) -> $Out; logic frames in window $($fe - $fs0)"
    try {   # Pause > Exit > Yes > Skip > Main menu > Quit
        Send-Esc; Start-Sleep 3; Click-Game 1280 627; Start-Sleep 3; Click-Game 1155 609; Start-Sleep 8
        Click-Game 1734 1024; Start-Sleep 4; Click-Game 782 996; Start-Sleep 3; Click-Game 956 835
    } catch { "$tag menu close failed: $_" }
} finally {
    if ($p -and -not $p.HasExited -and -not $p.WaitForExit(20000)) { "$tag ending the game process"; Stop-Process -Id $p.Id -Force; [void]$p.WaitForExit(10000) }
    Start-Sleep 5
    [IO.File]::WriteAllBytes($iniE, $bakE); if ($hasD) { [IO.File]::WriteAllBytes($iniD, $bakD) }; "$tag inis restored"
    Exit-Lock
}
