<#
Single-machine experiments required by the brief (Part 2), run unattended.

  E1 thread scaling : 1, 2, 4, 8 ... threads (dynamic schedule)
  E2 scheduling     : static (equal contiguous chunks) vs dynamic vs guided, at all hardware threads
  E3 false sharing  : per-thread work counters packed together (pad 0) vs one per cache line (pad 1)

Every configuration is repeated -Repeats times (default 5); each run is one line in
results\timings\experiments_<COMPUTERNAME>.csv (raw data; medians are computed afterwards).
Every run must print the same checksum (it is checked: a different one means a bug).

Run on the main laptop from the project folder, or on another PC from the copied worker_pack folder:
    powershell -ExecutionPolicy Bypass -File scripts\run_experiments.ps1        (laptop)
    powershell -ExecutionPolicy Bypass -File run_experiments.ps1                (worker_pack)
Options: -Flood 2022-08-27 -Points 5000 -Rows 2000 -Repeats 5 -Only E1,E2,E3
Do not use the computer while it runs (other programs distort the timings).
#>
param(
    [string]$Flood = "2022-08-27",
    [int]$Points = 5000,
    [int]$Rows = 2000,
    [int]$Repeats = 5,
    [string]$Only = "E1,E2,E3"
)
$ErrorActionPreference = "Stop"

# Find the program and the data: project layout (build\) or worker_pack layout (same folder).
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = if (Test-Path (Join-Path $here "table_omp.exe")) { $here } else { Split-Path -Parent $here }
Set-Location $root
$exe = if (Test-Path ".\table_omp.exe") { ".\table_omp.exe" } else { ".\build\table_omp.exe" }
if (-not (Test-Path $exe)) { throw "table_omp.exe not found (run build.bat on the main laptop)" }
if (-not (Test-Path "data_flood\prepared\graph_$Flood.bin")) { throw "data_flood\prepared\graph_$Flood.bin not found" }

$hw = [Environment]::ProcessorCount
$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim()
$cores = (Get-CimInstance Win32_Processor | Measure-Object -Property NumberOfCores -Sum).Sum
$threadList = @(1, 2, 4, 8) + @(6, 12, 16 | Where-Object { $_ -le $hw }) | Sort-Object -Unique
$threadList = @($threadList | Where-Object { $_ -le [Math]::Max(8, $hw) })

New-Item -ItemType Directory -Force -Path "results\timings" | Out-Null
$csv = "results\timings\experiments_$($env:COMPUTERNAME).csv"
if (-not (Test-Path $csv)) {
    "timestamp,machine,cpu,physical_cores,hw_threads,experiment,flood,points,rows,threads,schedule,chunk,count,pad,repeat,seconds,busy_min,busy_max,checksum" |
        Out-File -FilePath $csv -Encoding ascii
}

# Build the run list
$runs = @()
$exps = $Only.Split(",")
if ($exps -contains "E1") { foreach ($t in $threadList) { $runs += @{e="E1-threads"; t=$t; s="dynamic"; c=1; cnt=0; pad=1} } }
if ($exps -contains "E2") { foreach ($s in @(@("static",0), @("dynamic",1), @("guided",1))) { $runs += @{e="E2-schedule"; t=$hw; s=$s[0]; c=$s[1]; cnt=0; pad=1} } }
if ($exps -contains "E3") { foreach ($p in @(0, 1)) { $runs += @{e="E3-falseshare"; t=$hw; s="dynamic"; c=1; cnt=1; pad=$p} } }

$total = $runs.Count * $Repeats
Write-Host "Machine $($env:COMPUTERNAME): $cpu, $cores cores / $hw threads"
Write-Host "Flood $Flood, $Points points, $Rows rows per run; $($runs.Count) configurations x $Repeats repeats = $total runs"
Write-Host "Results: $csv`n"

$checksum = $null
$n = 0
$t0 = Get-Date
for ($rep = 1; $rep -le $Repeats; $rep++) {          # repeats in the outer loop: slow drifts hit all configs equally
    foreach ($r in $runs) {
        $n++
        $out = & $exe --flood $Flood --points $Points --rows $Rows --contracted --threads $r.t `
                      --schedule $r.s --chunk $r.c --count $r.cnt --pad $r.pad 2>&1 | Out-String
        $m = [regex]::Match($out, "rows \d+ in ([\d.]+) s")
        $b = [regex]::Match($out, "busy min ([\d.]+) s max ([\d.]+) s")
        $k = [regex]::Match($out, "checksum ([0-9a-f]{16})")
        if (-not $m.Success -or -not $k.Success) { Write-Host $out; throw "run failed" }
        if ($null -eq $checksum) { $checksum = $k.Groups[1].Value }
        elseif ($checksum -ne $k.Groups[1].Value) { throw "CHECKSUM CHANGED: $($k.Groups[1].Value) vs $checksum" }
        $line = "{0},{1},""{2}"",{3},{4},{5},{6},{7},{8},{9},{10},{11},{12},{13},{14},{15},{16},{17},{18}" -f `
            (Get-Date -Format s), $env:COMPUTERNAME, $cpu, $cores, $hw, $r.e, $Flood, $Points, $Rows, $r.t, $r.s, $r.c, `
            $r.cnt, $r.pad, $rep, $m.Groups[1].Value, $b.Groups[1].Value, $b.Groups[2].Value, $k.Groups[1].Value
        Add-Content -Path $csv -Value $line -Encoding ascii
        $elapsed = ((Get-Date) - $t0).TotalMinutes
        $eta = $elapsed / $n * ($total - $n)
        Write-Host ("[{0,3}/{1}] {2,-14} threads {3,2} {4,-7} pad {5}: {6,8} s   (elapsed {7:N0} min, about {8:N0} min left)" -f `
            $n, $total, $r.e, $r.t, $r.s, $r.pad, $m.Groups[1].Value, $elapsed, $eta)
    }
}
Write-Host "`nALL DONE. Checksum identical in all $total runs: $checksum"
Write-Host "Raw results: $csv"
