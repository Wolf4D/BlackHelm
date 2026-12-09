for i in 1 2 3; do echo "=== run $i"; powershell -ExecutionPolicy Bypass -File 'C:\BlackHelm\tools\gpu_check.ps1' -Wait 1500 -WaitExit; done
