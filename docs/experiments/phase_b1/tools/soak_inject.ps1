# Phase B1 소크: 지정 PID 창에 bg 입력 메시지(PostMessage) 주입. stdin "k <vk> <1|0>" -> "ok".
param([int]$ProcessId)
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class Inj { [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l); }
"@
$h = [IntPtr]::Zero
while ($h -eq [IntPtr]::Zero) { $p = Get-Process -Id $ProcessId -ErrorAction Stop; $h = $p.MainWindowHandle; if ($h -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 300 } }
[Console]::Out.WriteLine("ready"); [Console]::Out.Flush()
while ($true) {
  $line = [Console]::In.ReadLine(); if ($null -eq $line) { break }
  $a = $line.Split(" ")
  if ($a[0] -eq "k") { [void][Inj]::PostMessageW($h, 0x8012, [IntPtr][int]$a[1], [IntPtr][int]$a[2]) }
  [Console]::Out.WriteLine("ok"); [Console]::Out.Flush()
}
