# Phase B1 소크: 지정 PID 의 프로세스 메모리/핸들 + GPU 전용 메모리(성능 카운터)를 IntervalSec 마다 JSON 한 줄로 출력.
param([int]$ProcessId, [double]$IntervalSec = 10)
while ($true) {
  $p = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
  if (-not $p) { break }
  $gpu = 0.0
  try {
    $c = Get-Counter -Counter "\GPU Process Memory(pid_$($ProcessId)_*)\Dedicated Usage" -ErrorAction Stop
    $gpu = ($c.CounterSamples | Measure-Object -Property CookedValue -Sum).Sum / 1MB
  } catch {}
  $o = [ordered]@{ t = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds(); ws_mb = [math]::Round($p.WorkingSet64 / 1MB, 1);
    private_mb = [math]::Round($p.PrivateMemorySize64 / 1MB, 1); handles = $p.HandleCount; threads = $p.Threads.Count;
    gpu_dedicated_mb = [math]::Round($gpu, 1) }
  [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush()
  Start-Sleep -Milliseconds ([int]($IntervalSec * 1000))
}
