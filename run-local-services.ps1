param(
    [ValidateRange(1024,65535)][int]$AiPort=18080,
    [ValidateRange(1024,65535)][int]$MeetingPort=18081
)
$ErrorActionPreference='Stop'
if($AiPort -eq $MeetingPort) { throw 'AI and meeting services need different ports.' }
$python=Join-Path $PSScriptRoot 'pythonAiService/.venv/Scripts/python.exe'
if(-not (Test-Path -LiteralPath $python)) { throw 'Install pythonAiService requirements in its .venv first.' }
$mutex=New-Object Threading.Mutex($false,'Local\SmartMeetLocalPythonServices')
$locked=$false
try {
    try { $locked=$mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $locked=$true }
    if(-not $locked) {
        Write-Output 'The unified service launcher is already running. Reuse its window.'
        exit 0
    }
    & $python -u -X utf8 (Join-Path $PSScriptRoot 'deploy/windows/local_services.py') --ai-port $AiPort --meeting-port $MeetingPort
    $serviceExitCode=$LASTEXITCODE
} finally {
    if($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
exit $serviceExitCode
