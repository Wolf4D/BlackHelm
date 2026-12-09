# gpu_check.ps1 - which GPU a running game renders on.
# Usage: powershell -ExecutionPolicy Bypass -File gpu_check.ps1 [-Names Level,DoorTest,Game] [-Wait 300]
# Waits until one of the processes runs, samples per-process "GPU Engine" counters for a few seconds,
# groups 3D load by adapter LUID and names the adapter (by dedicated memory size + nvidia-smi app list).
param([string[]]$Names = @("Level", "DoorTest", "CC_Base", "CC_PM2"), [int]$Wait = 300, [switch]$WaitExit)

$deadline = (Get-Date).AddSeconds($Wait)
$procs = @()
while ((Get-Date) -lt $deadline) {
    $procs = Get-Process -Name $Names -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 -or $_.Name -ne "Game" }
    if ($procs) { break }
    Start-Sleep -Seconds 2
}
if (-not $procs) { "no game process found ($($Names -join ', '))"; exit 1 }
Start-Sleep -Seconds 5   # let it get to rendering
foreach ($p in $procs) { "process: $($p.Name).exe pid=$($p.Id)" }

# adapter LUID -> dedicated memory (big = discrete)
$mem = @{}
(Get-Counter "\GPU Adapter Memory(*)\Dedicated Usage" -ErrorAction SilentlyContinue).CounterSamples | ForEach-Object {
    if ($_.InstanceName -match "luid_0x[0-9a-f]+_0x([0-9a-f]+)") { $mem[$matches[1]] = [math]::Round($_.CookedValue / 1MB) }
}

$load = @{}
for ($i = 0; $i -lt 5; $i++) {
    $s = (Get-Counter "\GPU Engine(*)\Utilization Percentage" -ErrorAction SilentlyContinue).CounterSamples
    foreach ($p in $procs) {
        $s | Where-Object { $_.InstanceName -match "pid_$($p.Id)_luid_0x[0-9a-f]+_0x([0-9a-f]+)_.*engtype_(\w+)" } | ForEach-Object {
            $null = $_.InstanceName -match "luid_0x[0-9a-f]+_0x([0-9a-f]+)_.*engtype_(\w+)"
            $key = "$($matches[1]) $($matches[2])"
            $load[$key] = [double]$load[$key] + $_.CookedValue / 5
        }
    }
    Start-Sleep -Milliseconds 500
}
"--- per adapter (LUID low part, engine type): avg utilization %, adapter dedicated memory in use"
$load.GetEnumerator() | Sort-Object Value -Descending | ForEach-Object {
    $luid = $_.Key.Split(" ")[0]
    "{0,-22} {1,6:N1}%   dedicated in use: {2} MB" -f $_.Key, $_.Value, $mem[$luid]
}
"--- nvidia-smi processes on the RTX:"
& nvidia-smi --query-compute-apps=pid,process_name --format=csv,noheader 2>$null
& nvidia-smi 2>$null | Select-String -Pattern ($procs | ForEach-Object { "$($_.Id)" }) | ForEach-Object { "  " + $_.Line.Trim() }
$onNv = (& nvidia-smi 2>$null | Select-String -Pattern ($procs | ForEach-Object { " $($_.Id) " })) -ne $null
if ($onNv) { "VERDICT: game is listed by nvidia-smi -> renders on the NVIDIA RTX" }
else { "VERDICT: game is NOT listed by nvidia-smi -> most likely the integrated AMD Radeon 610M" }
if ($WaitExit) { $procs | ForEach-Object { try { $_.WaitForExit() } catch {} } ; "process exited" }
