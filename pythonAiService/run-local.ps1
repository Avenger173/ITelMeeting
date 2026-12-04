param([ValidateRange(1024,65535)][int]$Port=18080)
$ErrorActionPreference='Stop'
$python=Join-Path $PSScriptRoot '.venv/Scripts/python.exe'
if(-not (Test-Path $python)) { throw 'Install pythonAiService requirements in its .venv first. See pythonAiService/README.md.' }
$config=if($env:SMARTMEET_AI_CONFIG) { $env:SMARTMEET_AI_CONFIG } else { Join-Path $PSScriptRoot 'ai_service.ini' }
if(-not (Test-Path $config)) { throw 'AI config not found. Copy ai_service.example.ini to ai_service.ini and configure your API key; existing files must not be overwritten.' }
$listener=Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue
if($listener) {
    try {
        $health=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/healthz" -TimeoutSec 3
    } catch { throw "Port $Port is already in use and did not return an AI health response. Do not start a duplicate service." }
    if($health.service -ne 'smartmeet-ai') { throw "Port $Port belongs to another service. Do not start a duplicate service." }
    Write-Output "AI assistant service is already running on http://127.0.0.1:$Port. Reuse it; restart its original process after changing config."
    exit 0
}
Write-Output "AI assistant/vision service: http://127.0.0.1:$Port (foreground; Ctrl+C stops this service)"
Write-Output 'Meeting transcription uses a DIFFERENT service: pythonMeetingService on 18081.'
$previousConfig=$env:SMARTMEET_AI_CONFIG
$env:SMARTMEET_AI_CONFIG=(Resolve-Path -LiteralPath $config).Path
Push-Location $PSScriptRoot
try {
    & $python -X utf8 -m uvicorn main:app --host 127.0.0.1 --port $Port --no-use-colors
    $serviceExitCode=$LASTEXITCODE
} finally {
    Pop-Location
    $env:SMARTMEET_AI_CONFIG=$previousConfig
}
exit $serviceExitCode
