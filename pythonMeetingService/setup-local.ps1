param([switch]$Recorder)
$ErrorActionPreference='Stop'
$project=Split-Path -Parent $PSScriptRoot
$temporary=Join-Path $project 'build/asr/tmp'
$cache=Join-Path $project 'build/asr/pip-cache'
New-Item -ItemType Directory -Force -Path $temporary,$cache | Out-Null
$previous=@{TEMP=$env:TEMP;TMP=$env:TMP;PIP_CACHE_DIR=$env:PIP_CACHE_DIR}
try {
    $env:TEMP=$temporary
    $env:TMP=$temporary
    $env:PIP_CACHE_DIR=$cache
    $python=Join-Path $PSScriptRoot '.venv/Scripts/python.exe'
    if(-not (Test-Path $python)) {
        & python -m venv (Join-Path $PSScriptRoot '.venv')
        if($LASTEXITCODE -ne 0) { throw 'Python 3.12 environment creation failed' }
    }
    $requirements=if($Recorder) { 'requirements-recorder.txt' } else { 'requirements.txt' }
    & $python -m pip install --disable-pip-version-check -r (Join-Path $PSScriptRoot $requirements)
    if($LASTEXITCODE -ne 0) { throw 'ASR dependency installation failed' }
    & $python -X utf8 (Join-Path $PSScriptRoot 'download_model.py')
    if($LASTEXITCODE -ne 0) { throw 'ASR model setup failed' }
    & $python -X utf8 (Join-Path $PSScriptRoot 'download_vad.py')
    if($LASTEXITCODE -ne 0) { throw 'VAD model setup failed' }
    Write-Output 'ASR setup complete. Run pythonMeetingService/run-local.ps1 next.'
} finally {
    foreach($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name,$previous[$name],'Process') }
}
