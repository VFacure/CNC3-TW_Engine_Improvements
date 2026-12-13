<#
.SYNOPSIS
    Builds TWEngine (build\d3d9.dll) and the test programs with Zig 0.13.0.
.PARAMETER ZigPath
    zig.exe. Defaults to ZIG_EXE, then the copy vendored by the sibling Minimap_Rotator project, then PATH.
.PARAMETER Release
    Also publish the player package to dist\TWEngine-<version>. An existing version folder is never
    changed: the build stops if its checksums differ (a released version is immutable; bump
    TWE_TW_VERSION / TWE_KW_VERSION in src\game.h). Without -Release the package goes to dist-dev\ only.
.PARAMETER Game
    TW (default): TWEngine for Tiberium Wars 1.9. KW: KWEngine for Kane's Wrath 1.2, the same source built
    with -DTWE_GAME_KW (called by ..\CNC3-KW_Engine_Improvements\build.ps1).
.PARAMETER Build
    all (default): the classic build (TW 1.9 / KW 1.2) into build\, and the 2025 update (TW 1.10 / KW 1.3, with
    -DTWE_BUILD_2025) into build\2025\ when its sites header exists; the installer carries both DLLs.
    classic or 2025: only that one (no installer or package for 2025 alone).
.PARAMETER ProjectRoot
    The project that receives build\, dist-dev\, dist\ and supplies kits\release\<product>.ini and
    README-<product>.txt. Default: this project.
#>
param([string]$ZigPath, [switch]$Release, [ValidateSet('TW', 'KW')][string]$Game = 'TW', [string]$ProjectRoot,
      [ValidateSet('all', 'classic', '2025')][string]$Build = 'all')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$proj = if ($ProjectRoot) { (Resolve-Path -LiteralPath $ProjectRoot).Path } else { $root }
$prod = if ($Game -eq 'KW') { 'KWEngine' } else { 'TWEngine' }
if (-not $ZigPath) { $ZigPath = $env:ZIG_EXE }
if (-not $ZigPath) {
    $vendored = Join-Path $root '..\Minimap_Rotator\tools\compiler\zig-windows-x86_64-0.13.0\zig.exe'
    if (Test-Path -LiteralPath $vendored) { $ZigPath = (Resolve-Path -LiteralPath $vendored).Path }
}
if (-not $ZigPath) { $c = Get-Command zig -ErrorAction SilentlyContinue; if ($c) { $ZigPath = $c.Source } }
if (-not $ZigPath -or -not (Test-Path -LiteralPath $ZigPath)) { throw 'Zig 0.13.0 not found: pass -ZigPath or set ZIG_EXE.' }
if ((& $ZigPath version) -ne '0.13.0') { throw 'Zig 0.13.0 is required.' }

$buildDir = Join-Path $proj 'build'
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
$flags = @('-target', 'x86-windows-gnu', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
           '-I', (Join-Path $root 'src'), '-I', (Join-Path $root 'third_party\minhook\include'))
if ($Game -eq 'KW') { $flags += '-DTWE_GAME_KW' }
# The 2025 update build exists once its generated sites header does (sites_tw110.h / sites_kw13.h).
$sites2025 = Join-Path $root ('src\' + $(if ($Game -eq 'KW') { 'sites_kw13.h' } else { 'sites_tw110.h' }))
$variants = @()
if ($Build -ne '2025') { $variants += 'classic' }
if ($Build -ne 'classic') {
    if (Test-Path $sites2025) { $variants += '2025' }
    elseif ($Build -eq '2025') { throw "No $(Split-Path -Leaf $sites2025): the 2025 build cannot be made yet." }
    else { "no $(Split-Path -Leaf $sites2025) yet: the 2025 update build is skipped" }
}
$mh = @('src\hook.c', 'src\buffer.c', 'src\trampoline.c', 'src\hde\hde32.c') | ForEach-Object { Join-Path $root "third_party\minhook\$_" }
$src = @('dllmain.c', 'identity.c', 'd3d9_proxy.c', 'd3dhooks.c', 'profiler.c', 'proftimers.c', 'spgate.c', 'relcache.c', 'renderlock.c', 'particlescan.c', 'partquery.c', 'pairhash.c', 'partfast.c', 'bitsets.c', 'renderskip.c', 'condevents.c', 'updprefetch.c', 'aithrottle.c', 'aibuffshare.c', 'issueguard.c', 'researchclock.c', 'd3dthread.c', 'plugins.c', 'scriptapi.c', 'iat.c', 'fileio.c', 'crashreport.c') | ForEach-Object { Join-Path $root "src\$_" }
# Exports: the marker export carries the product name (installers find the DLL by it).
$def = Join-Path $root 'src\d3d9.def'
if ($Game -eq 'KW') {
    $def = Join-Path $buildDir 'd3d9_kw.def'
    (Get-Content -Raw (Join-Path $root 'src\d3d9.def')).Replace('TWEngine_Version=', 'KWEngine_Version=') | Set-Content -NoNewline -Encoding ascii $def
}
$src += $def

# Reproducible output: zero the link timestamps (COFF header and debug directory entries).
function Clear-PeTimestamps([string]$Path) {
    $b = [IO.File]::ReadAllBytes($Path)
    $pe = [BitConverter]::ToInt32($b, 0x3c)
    [Array]::Clear($b, $pe + 8, 4)
    $opt = $pe + 24; $nsec = [BitConverter]::ToUInt16($b, $pe + 6); $optSize = [BitConverter]::ToUInt16($b, $pe + 20)
    $dbgRva = [BitConverter]::ToUInt32($b, $opt + 96 + 6 * 8); $dbgSize = [BitConverter]::ToUInt32($b, $opt + 96 + 6 * 8 + 4)
    if ($dbgRva) {
        for ($i = 0; $i -lt $nsec; $i++) {
            $s = $opt + $optSize + 40 * $i
            $va = [BitConverter]::ToUInt32($b, $s + 12); $vs = [BitConverter]::ToUInt32($b, $s + 8); $raw = [BitConverter]::ToUInt32($b, $s + 20)
            if ($dbgRva -ge $va -and $dbgRva -lt $va + $vs) {
                $off = $raw + ($dbgRva - $va)
                for ($e = 0; $e -lt $dbgSize; $e += 28) {
                    [Array]::Clear($b, $off + $e + 4, 4)
                    # CodeView (type 2) entry: the linker derives the PDB GUID from a hash that includes the
                    # link timestamp, so it differs per build; zero the GUID (RSDS signature + 16 bytes).
                    if ([BitConverter]::ToUInt32($b, $off + $e + 12) -eq 2) {
                        $p = [BitConverter]::ToUInt32($b, $off + $e + 24)
                        if ($p -gt 0 -and [BitConverter]::ToUInt32($b, $p) -eq 0x53445352) { [Array]::Clear($b, $p + 4, 16) }
                    }
                }
            }
        }
    }
    [IO.File]::WriteAllBytes($Path, $b)
}

# Sample plugin (SDK example; also used by tests\test_plugins.c, which loads it from its own folder).
& $ZigPath cc @flags -shared -I (Join-Path $root 'sdk') (Join-Path $root 'sdk\sample\sample_plugin.c') -o (Join-Path $buildDir 'sample_plugin.dll')
if ($LASTEXITCODE -ne 0) { throw 'Sample plugin build failed.' }
Clear-PeTimestamps (Join-Path $buildDir 'sample_plugin.dll')

function Build-Variant([string]$v) {
    $out = if ($v -eq '2025') { Join-Path $buildDir '2025' } else { $buildDir }
    $label = if ($v -eq '2025') { 'd3d9.dll (2025 update)' } else { 'd3d9.dll' }
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $vflags = $flags + $(if ($v -eq '2025') { @('-DTWE_BUILD_2025') } else { @() })
    & $ZigPath cc @vflags -shared @src @mh -lwinmm -lshell32 -o (Join-Path $out 'd3d9.dll')
    if ($LASTEXITCODE -ne 0) { throw "$prod build failed ($v)." }

    Clear-PeTimestamps (Join-Path $out 'd3d9.dll')
    if ($out -ne $buildDir) { Copy-Item -Force (Join-Path $buildDir 'sample_plugin.dll') $out }
    if ($v -eq '2025') {
        # The Steam app-name region fix (src\steamfix): dinput8.dll, loaded before the 2025 executables' Steam start-up.
        $d8def = Join-Path $out 'dinput8.def'
        (Get-Content -Raw (Join-Path $root 'src\steamfix\dinput8.def')).Replace('TWEngine_Version=', "${prod}_Version=") | Set-Content -NoNewline -Encoding ascii $d8def
        & $ZigPath cc @vflags -shared (Join-Path $root 'src\steamfix\dinput8.c') $d8def -o (Join-Path $out 'dinput8.dll')
        if ($LASTEXITCODE -ne 0) { throw 'dinput8.dll (Steam app-name region fix) build failed.' }
        Clear-PeTimestamps (Join-Path $out 'dinput8.dll')
        Get-FileHash -Algorithm SHA256 (Join-Path $out 'dinput8.dll') | ForEach-Object { "dinput8.dll (2025 update)  $($_.Hash.ToLowerInvariant())" }
    }

    foreach ($t in Get-ChildItem (Join-Path $root 'tests') -Filter 'test_*.c') {
        $extra = @()
        # Tests that map the engine image at 0x400000 must themselves live elsewhere.
        if ($t.BaseName -like 'test_engine_*') { $extra = @((Join-Path $root 'tests\engine_image.c'), (Join-Path $root 'src\renderlock.c'), (Join-Path $root 'src\particlescan.c'), (Join-Path $root 'src\partquery.c'), (Join-Path $root 'src\pairhash.c'), (Join-Path $root 'src\partfast.c'), (Join-Path $root 'src\bitsets.c'), (Join-Path $root 'src\renderskip.c'), (Join-Path $root 'src\condevents.c'), (Join-Path $root 'src\updprefetch.c'), (Join-Path $root 'src\aithrottle.c'), (Join-Path $root 'src\aibuffshare.c'), (Join-Path $root 'src\issueguard.c'), (Join-Path $root 'src\researchclock.c'), (Join-Path $root 'src\spgate.c'), '-Wl,--image-base=0x30000000', '-Wl,--no-dynamicbase', '-Wl,--stack,0x100000') }
        if ($t.BaseName -eq 'test_fileio') { $extra = @((Join-Path $root 'src\iat.c'), (Join-Path $root 'src\fileio.c')) }
        if ($t.BaseName -eq 'test_crashreport') { $extra = @((Join-Path $root 'src\crashreport.c'), (Join-Path $root 'src\iat.c'), (Join-Path $root 'src\fileio.c')) }
        if ($t.BaseName -eq 'test_steamfix') { $extra = @('-lwininet', '-lole32') }
        if ($t.BaseName -eq 'test_profiler') { $extra = @((Join-Path $root 'src\proftimers.c')) }
        if ($t.BaseName -eq 'test_plugins') { $extra = @((Join-Path $root 'src\plugins.c'), (Join-Path $root 'src\scriptapi.c')) + $mh + @('-lshell32') }
        if ($t.BaseName -eq 'test_engine_script') { $extra += @((Join-Path $root 'src\scriptapi.c')) + $mh }
        if ($t.BaseName -eq 'test_engine_relcache') { $extra += @((Join-Path $root 'src\relcache.c')) + $mh }
        & $ZigPath cc @vflags $t.FullName (Join-Path $root 'src\identity.c') @extra -luser32 -lgdi32 -o (Join-Path $out ($t.BaseName + '.exe'))
        if ($LASTEXITCODE -ne 0) { throw "Test build failed: $($t.Name)" }
    }
    Get-FileHash -Algorithm SHA256 (Join-Path $out 'd3d9.dll') | ForEach-Object { "$label  $($_.Hash.ToLowerInvariant())" }
}
foreach ($v in $variants) { Build-Variant $v }
if ($variants -notcontains 'classic') { return }

# Installer: setup stub + appended payload. Layout: files, then a table of 136-byte entries
# (name[64], offset u32, size u32, sha256 hex[64]), then count u32, table offset u32, "TWEPAYL1".
$stub = Join-Path $buildDir 'setup_stub.exe'
$setupSrc = @((Join-Path $root 'src\setup\setup.c'), (Join-Path $root 'src\identity.c'))
$setupFlags = @()
if ($variants -contains '2025') {
    # The installer recognises both builds: identity.c a second time, for the 2025 layout, its symbols renamed.
    $id2025 = Join-Path $buildDir 'identity_2025.o'
    $ren = 'twe_exe_kind', 'twe_exe_sha_canon', 'twe_exe_sha_file', 'twe_addr', 'twe_layout_anchors', 'twe_layout_ok',
           'twe_sha256', 'twe_hex', 'twe_identify_file', 'twe_identify' | ForEach-Object { "-D${_}=${_}_2025" }
    & $ZigPath cc @flags -DTWE_BUILD_2025 @ren -c (Join-Path $root 'src\identity.c') -o $id2025
    if ($LASTEXITCODE -ne 0) { throw 'Setup build failed (2025 identity).' }
    $setupSrc += $id2025; $setupFlags += '-DTWE_HAVE_2025'
}
& $ZigPath cc @flags @setupFlags -municode @setupSrc -ladvapi32 -o $stub
if ($LASTEXITCODE -ne 0) { throw 'Setup build failed.' }
Clear-PeTimestamps $stub
$files = @(@{ Name = 'd3d9.dll'; Path = (Join-Path $buildDir 'd3d9.dll') })
if ($variants -contains '2025') {
    $files += @{ Name = 'd3d9_2025.dll'; Path = (Join-Path $buildDir '2025\d3d9.dll') }
    $files += @{ Name = 'dinput8_2025.dll'; Path = (Join-Path $buildDir '2025\dinput8.dll') }
}
$files += @{ Name = "$prod.ini"; Path = (Join-Path $proj "kits\release\$prod.ini") }
$ms = New-Object IO.MemoryStream
$stubBytes = [IO.File]::ReadAllBytes($stub); $ms.Write($stubBytes, 0, $stubBytes.Length)
$table = New-Object IO.MemoryStream
foreach ($f in $files) {
    $data = [IO.File]::ReadAllBytes($f.Path); $off = [uint32]$ms.Length; $ms.Write($data, 0, $data.Length)
    $sha = (Get-FileHash -Algorithm SHA256 $f.Path).Hash.ToLowerInvariant()
    $name = New-Object byte[] 64; $nb = [Text.Encoding]::ASCII.GetBytes($f.Name); [Array]::Copy($nb, $name, $nb.Length)
    $table.Write($name, 0, 64)
    $table.Write([BitConverter]::GetBytes($off), 0, 4); $table.Write([BitConverter]::GetBytes([uint32]$data.Length), 0, 4)
    $sb = [Text.Encoding]::ASCII.GetBytes($sha); $table.Write($sb, 0, 64)
}
$tableOff = [uint32]$ms.Length; $tb = $table.ToArray(); $ms.Write($tb, 0, $tb.Length)
$ms.Write([BitConverter]::GetBytes([uint32]$files.Count), 0, 4); $ms.Write([BitConverter]::GetBytes($tableOff), 0, 4)
$magic = [Text.Encoding]::ASCII.GetBytes('TWEPAYL1'); $ms.Write($magic, 0, 8)
[IO.File]::WriteAllBytes((Join-Path $buildDir "${prod}Setup.exe"), $ms.ToArray())
Get-FileHash -Algorithm SHA256 (Join-Path $buildDir "${prod}Setup.exe") | ForEach-Object { "${prod}Setup.exe  $($_.Hash.ToLowerInvariant())" }

# Player package: dist-dev\<product>-<version>\{<product>Setup.exe, README-<product>.txt, SDK\, SHA256SUMS.txt};
# with -Release also dist\<product>-<version>, which is immutable once it exists.
$ver = (Select-String -Path (Join-Path $root 'src\game.h') -Pattern "TWE_${Game}_VERSION ""([^""]+)""").Matches[0].Groups[1].Value
$kit = Join-Path $proj "dist-dev\$prod-$ver"
if (Test-Path $kit) { Remove-Item -Recurse -Force $kit }
New-Item -ItemType Directory -Force -Path $kit | Out-Null
Copy-Item -Force (Join-Path $buildDir "${prod}Setup.exe") $kit
Copy-Item -Force (Join-Path $proj "README-$prod.txt") $kit
$sdk = Join-Path $kit 'SDK'; New-Item -ItemType Directory -Force -Path $sdk | Out-Null
Copy-Item -Force (Join-Path $root 'sdk\twengine_plugin.h'), (Join-Path $root 'sdk\README-SDK.txt'), (Join-Path $root 'sdk\sample\sample_plugin.c'), (Join-Path $buildDir 'sample_plugin.dll') $sdk
Get-ChildItem $kit -File -Recurse | Where-Object Name -ne 'SHA256SUMS.txt' | Sort-Object FullName | ForEach-Object {
    "{0}  {1}" -f (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLowerInvariant(), $_.FullName.Substring($kit.Length + 1) } |
    Set-Content -Encoding ascii (Join-Path $kit 'SHA256SUMS.txt')
if ($Release) {
    $rel = Join-Path $proj "dist\$prod-$ver"
    if (Test-Path $rel) {
        if ((Get-Content -Raw (Join-Path $rel 'SHA256SUMS.txt')) -ne (Get-Content -Raw (Join-Path $kit 'SHA256SUMS.txt'))) {
            throw "dist\$prod-$ver exists and differs from this build: a released version is immutable; bump TWE_${Game}_VERSION in src\game.h." }
        "dist\$prod-$ver unchanged (identical rebuild)"
    } else { New-Item -ItemType Directory -Force -Path (Split-Path $rel) | Out-Null; Copy-Item -Recurse $kit $rel; "published dist\$prod-$ver" }
}

# Optional A/B kit: profiler + DXVK 2.6.2 (the newest DXVK that runs on the owner's RX 580 driver).
# DXVK is third-party (zlib licence) and is fetched into the gitignored sandbox, never committed.
$dxvk = Join-Path $root 'sandbox\thirdparty\dxvk-2.6.2'
if ($Game -eq 'TW' -and (Test-Path (Join-Path $dxvk 'x32\d3d9.dll'))) {
    $kit2 = Join-Path $root 'dist-dev\profiler-dxvk'
    New-Item -ItemType Directory -Force -Path $kit2 | Out-Null
    Copy-Item -Force (Join-Path $buildDir 'd3d9.dll') $kit2
    Copy-Item -Force (Join-Path $root 'kits\profiler-dxvk\TWEngine.ini') $kit2
    Copy-Item -Force (Join-Path $dxvk 'x32\d3d9.dll') (Join-Path $kit2 'dxvk_d3d9.dll')
    Copy-Item -Force (Join-Path $dxvk 'LICENSE') (Join-Path $kit2 'DXVK-LICENSE.txt')
    Get-ChildItem $kit2 -File | Where-Object Name -ne 'SHA256SUMS.txt' | ForEach-Object {
        "{0}  {1}" -f (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLowerInvariant(), $_.Name } |
        Set-Content -Encoding ascii (Join-Path $kit2 'SHA256SUMS.txt')
}
