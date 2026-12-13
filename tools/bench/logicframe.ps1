# Reads the game's logic frame counter ([0xC0CA7C] + 0x38, TW 1.9 exe) from a running process. Dot-source, then Get-LogicFrame.
Add-Type -Namespace M -Name R -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError=true)] public static extern System.IntPtr OpenProcess(uint a, bool b, int pid);
[System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError=true)] public static extern bool ReadProcessMemory(System.IntPtr h, System.IntPtr addr, byte[] buf, int n, out int read);
[System.Runtime.InteropServices.DllImport("kernel32.dll")] public static extern bool CloseHandle(System.IntPtr h);
'@ -ErrorAction SilentlyContinue
function Get-LogicFrame([int]$ProcId) {
    $h = [M.R]::OpenProcess(0x10, $false, $ProcId); if ($h -eq [IntPtr]::Zero) { return -1 }
    try {
        $b = New-Object byte[] 4; $n = 0
        if (-not [M.R]::ReadProcessMemory($h, [IntPtr]0xC0CA7C, $b, 4, [ref]$n)) { return -1 }
        $gl = [BitConverter]::ToUInt32($b, 0); if ($gl -eq 0) { return 0 }
        if (-not [M.R]::ReadProcessMemory($h, [IntPtr]([int64]$gl + 0x38), $b, 4, [ref]$n)) { return -1 }
        return [int][BitConverter]::ToUInt32($b, 0)
    } finally { [void][M.R]::CloseHandle($h) }
}
