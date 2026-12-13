# UI helpers for the benchmark: screenshot, click, keys. Dot-source: . ui.ps1
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Threading;
public static class UI {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte sc, uint f, UIntPtr e);
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
  public static void Move(int x, int y) { SetCursorPos(x, y); }
  public static void Click(int x, int y, int holdMs) {
    SetCursorPos(x, y); Thread.Sleep(120);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(holdMs);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
  }
  public static void Key(byte vk) { keybd_event(vk, 0, 0, UIntPtr.Zero); Thread.Sleep(60); keybd_event(vk, 0, 2, UIntPtr.Zero); }
}
'@
[void][UI]::SetProcessDPIAware()
function Get-GameProcess { Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -like 'cnc3game*' -or $_.ProcessName -like 'cnc3ep1*' } | Select-Object -First 1 }
function Get-GameWindow { $p = Get-GameProcess; if ($p) { $p.Refresh(); $p.MainWindowHandle } else { [IntPtr]::Zero } }
function Get-ClientRect {
    $h = Get-GameWindow; if ($h -eq [IntPtr]::Zero) { return $null }
    $r = New-Object UI+RECT; [void][UI]::GetClientRect($h, [ref]$r)
    $p = New-Object UI+POINT; [void][UI]::ClientToScreen($h, [ref]$p)
    [pscustomobject]@{ X = $p.X; Y = $p.Y; W = $r.R; H = $r.B }
}
function Save-Rect([string]$Path, [int]$x, [int]$y, [int]$w, [int]$h) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($x, $y, 0, 0, (New-Object System.Drawing.Size $w, $h)); $g.Dispose()
    $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
# Screenshot of the game's client area (or the whole primary screen with -Screen).
function Save-Shot([string]$Path, [switch]$Screen) {
    $c = Get-ClientRect
    if (-not $c -and -not $Screen) { return 'no game window: nothing captured' }
    if ($Screen) { $w = [UI]::GetSystemMetrics(0); $h = [UI]::GetSystemMetrics(1); Save-Rect $Path 0 0 $w $h; return "$Path (screen ${w}x$h)" }
    Save-Rect $Path $c.X $c.Y $c.W $c.H; "$Path (client $($c.W)x$($c.H) at $($c.X),$($c.Y))"
}
# Click at coordinates relative to the game's client area.
function Click-Game([int]$x, [int]$y, [int]$hold = 90) {
    [void][UI]::SetForegroundWindow((Get-GameWindow)); Start-Sleep -Milliseconds 200
    $c = Get-ClientRect; [UI]::Click($c.X + $x, $c.Y + $y, $hold)
}
function Move-Game([int]$x, [int]$y) { $c = Get-ClientRect; [UI]::Move($c.X + $x, $c.Y + $y) }
function Press-Key([byte]$vk) { [UI]::Key($vk) }
