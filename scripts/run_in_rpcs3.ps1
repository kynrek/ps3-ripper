# Run a PS3 ELF/SELF in RPCS3 (Windows), capture screenshots and logs.
# Usage (PowerShell on the 3080):
#   pwsh -File \\wsl.localhost\Ubuntu\home\kynrek\projects\ps3-ripper\scripts\run_in_rpcs3.ps1 [-Elf <path>] [-Seconds 90] [-Shots 10,25,45]
# Output goes to C:\Emulators\runs\<timestamp>\ : tty.log, rpcs3_errors.log, boot.txt, ripper.log, shot_*.png
param(
    # Use the .self (or build*/x.elf, which is stripped + sprxlinker'd). The top-level
    # x.elf has unpatched PRX import stubs and crashes at once (jump to 0x7c0802a4).
    [string]$Elf = '\\wsl.localhost\Ubuntu\home\kynrek\projects\ps3-ripper\ps3_probe.self',
    [int]$Seconds = 90,
    # A string, not [int[]]: "pwsh -File x.ps1 -Shots 10,25" passes "10,25" as one token.
    [string]$Shots = '10,25,45'
)
$ShotTimes = $Shots -split '[,; ]+' | Where-Object { $_ } | ForEach-Object { [int]$_ } | Sort-Object
$ErrorActionPreference = 'Stop'
$rpcs3 = 'C:\Emulators\RPCS3'
$hdd0  = Join-Path $rpcs3 'dev_hdd0'
$run   = Join-Path 'C:\Emulators\runs' (Get-Date -Format 'yyyyMMdd-HHmmss')
New-Item -ItemType Directory -Force $run | Out-Null

# Fresh copy of the binary (RPCS3 can't open \\wsl.localhost paths reliably).
$bin = Join-Path $run (Split-Path $Elf -Leaf)
Copy-Item $Elf $bin

# Clear only this project's outputs inside the emulated HDD.
Remove-Item (Join-Path $hdd0 'tmp\ps3ripper_boot.txt') -ErrorAction SilentlyContinue
Remove-Item (Join-Path $hdd0 'PS3RIPPER') -Recurse -Force -ErrorAction SilentlyContinue

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
}
'@
function Save-Shot([System.Diagnostics.Process]$p, [string]$path) {
    $p.Refresh(); $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { "  (no window yet for $path)"; return }
    $r = New-Object W+RECT; [void][W]::GetWindowRect($h, [ref]$r)
    $w = $r.R - $r.L; $ht = $r.B - $r.T
    if ($w -le 0 -or $ht -le 0) { "  (window has no size)"; return }
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc(); [void][W]::PrintWindow($h, $hdc, 2); $g.ReleaseHdc($hdc)
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $g.Dispose(); $bmp.Dispose()
    "  screenshot: $path"
}

"[$(Get-Date -Format T)] starting RPCS3 with $bin (max ${Seconds}s)"
$p = Start-Process (Join-Path $rpcs3 'rpcs3.exe') -ArgumentList '--no-gui', "`"$bin`"" -PassThru
$t0 = Get-Date
foreach ($s in $ShotTimes) {
    while (((Get-Date) - $t0).TotalSeconds -lt $s -and -not $p.HasExited) { Start-Sleep -Milliseconds 250 }
    if ($p.HasExited) { break }
    Save-Shot $p (Join-Path $run ("shot_{0:d3}s.png" -f $s))
}
if (-not $p.WaitForExit([Math]::Max(0, ($Seconds - ((Get-Date) - $t0).TotalSeconds)) * 1000)) {
    "[$(Get-Date -Format T)] still running after ${Seconds}s; stopping RPCS3"
    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; $p.WaitForExit(10000) | Out-Null; $exited = 'timeout'
} else { $exited = "exited by itself after $([int]((Get-Date) - $t0).TotalSeconds)s" }
Start-Sleep 1

$log = Join-Path $rpcs3 'log'
Copy-Item (Join-Path $log 'TTY.log') (Join-Path $run 'tty.log') -ErrorAction SilentlyContinue
Copy-Item (Join-Path $log 'RPCS3.log') (Join-Path $run 'rpcs3_full.log') -ErrorAction SilentlyContinue
Select-String -Path (Join-Path $run 'rpcs3_full.log') -Pattern '^\S*[EF] |·E |·F |·U |Unimplemented|Stopped|Exit|sys_process_exit' -ErrorAction SilentlyContinue |
    ForEach-Object Line | Set-Content (Join-Path $run 'rpcs3_errors.log')
Copy-Item (Join-Path $hdd0 'tmp\ps3ripper_boot.txt') (Join-Path $run 'boot.txt') -ErrorAction SilentlyContinue
Copy-Item (Join-Path $hdd0 'PS3RIPPER\ripper.log') (Join-Path $run 'ripper.log') -ErrorAction SilentlyContinue

"===== RPCS3: $exited"
"===== boot checkpoints:";   if (Test-Path "$run\boot.txt")   { Get-Content "$run\boot.txt" }   else { '(none)' }
"===== TTY (program stdout):"; if (Test-Path "$run\tty.log")   { Get-Content "$run\tty.log" -Tail 60 } else { '(none)' }
"===== ripper.log:";         if (Test-Path "$run\ripper.log") { Get-Content "$run\ripper.log" -Tail 40 } else { '(none)' }
"===== RPCS3 errors/warnings (last 40):"; Get-Content "$run\rpcs3_errors.log" -Tail 40 -ErrorAction SilentlyContinue
"===== run folder: $run"
