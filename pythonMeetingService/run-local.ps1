param([ValidateRange(1024,65535)][int]$Port=18081)
$ErrorActionPreference='Stop'
$python=Join-Path $PSScriptRoot '.venv/Scripts/python.exe'
if(-not (Test-Path $python)) { throw 'Run pythonMeetingService/setup-local.ps1 first.' }
$listener=Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue
if($listener) { throw "Port $Port is already in use. Reuse or stop that service instead of starting another copy." }
Write-Output "Meeting ASR service: http://127.0.0.1:$Port (foreground; Ctrl+C stops this service and its recorders)"
Push-Location $PSScriptRoot
try {
    & $python -X utf8 -m uvicorn main:app --host 127.0.0.1 --port $Port --timeout-graceful-shutdown 120
} finally { Pop-Location }
