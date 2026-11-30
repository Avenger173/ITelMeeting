param(
    [string]$BuildDirectory = 'build/webrtc/qt-main-debug',
    [string]$QtBin = 'D:/QT4.9.0/6.9.0/msvc2022_64/bin',
    [string]$OpenCvBin = 'D:/Opencv/opencv-4.8.0-windows/opencv/build/x64/vc16/bin',
    [string]$VsDevCmd = 'D:/VS2022/Common7/Tools/VsDevCmd.bat',
    [switch]$Build,
    [switch]$Wait
)
$ErrorActionPreference = 'Stop'
$projectDirectory = Split-Path -Parent $PSScriptRoot
$buildPath = [IO.Path]::GetFullPath((Join-Path $projectDirectory $BuildDirectory))
$executablePath = Join-Path $buildPath 'SmartMeet.exe'
$bridgePath = Join-Path $buildPath 'smartmeet_rtc_bridge.dll'
$buildStamp = Join-Path $buildPath 'local-launch.build-stamp'
Write-Host "Checking local client: $executablePath"
if (-not (Test-Path -LiteralPath (Join-Path $buildPath 'CMakeCache.txt'))) {
    throw 'Configure SmartMeet with SMARTMEET_ENABLE_RTC=ON first; see rtc/README.md.'
}
$sources = @(Get-ChildItem -LiteralPath $projectDirectory -File | Where-Object {
    $_.Extension -in '.cpp', '.h', '.ui', '.qrc' -or $_.Name -eq 'CMakeLists.txt'
})
$sources += @(Get-ChildItem -LiteralPath (Join-Path $projectDirectory 'rtc'), (Join-Path $projectDirectory 'cmake') -Recurse -File | Where-Object {
    $_.Extension -in '.cpp', '.h', '.cmake', '.py' -or $_.Name -eq 'CMakeLists.txt'
})
$latestSource = ($sources | Measure-Object -Property LastWriteTimeUtc -Maximum).Maximum
$needsBuild = $Build -or -not (Test-Path -LiteralPath $executablePath) -or -not (Test-Path -LiteralPath $bridgePath) -or -not (Test-Path -LiteralPath $buildStamp)
if (-not $needsBuild) { $needsBuild = (Get-Item -LiteralPath $buildStamp).LastWriteTimeUtc -lt $latestSource }
if ($needsBuild) {
    $buildMutex = New-Object Threading.Mutex($false, 'Local\SmartMeetRtcLocalBuild')
    $locked = $false
    try {
        try { $locked = $buildMutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $locked = $true }
        if (-not $locked) {
            Write-Host 'A client build is already running. Wait for it to finish before launching another instance.'
            return
        }
        $runningClients = @(Get-Process -Name SmartMeet -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $executablePath })
        if ($runningClients.Count -gt 0) { throw 'Close SmartMeet windows from this build directory before rebuilding.' }
        if (-not (Test-Path -LiteralPath $VsDevCmd)) { throw "Missing MSVC environment: $VsDevCmd" }
        $cmake = (Get-Command cmake -ErrorAction Stop).Source
        Write-Host 'Sources changed. Building the client and RTC bridge; please wait...'
        $buildCommand = 'call "{0}" -arch=x64 -host_arch=x64 && "{1}" --build "{2}" --parallel 2' -f $VsDevCmd, $cmake, $buildPath
        & $env:ComSpec /d /c $buildCommand
        if ($LASTEXITCODE -ne 0) { throw 'Client build failed. The old executable was not launched.' }
        New-Item -ItemType File -Path $buildStamp -Force | Out-Null
    } finally {
        if ($locked) { $buildMutex.ReleaseMutex() }
        $buildMutex.Dispose()
    }
}
$logDirectory = Join-Path $projectDirectory 'build/webrtc/logs'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
$logId = Get-Date -Format 'yyyyMMdd-HHmmss-fffffff'
$stdout = Join-Path $logDirectory "$logId.out.log"
$stderr = Join-Path $logDirectory "$logId.err.log"
$previousConfig = $env:SMARTMEET_CONFIG
$previousProfile = $env:SMARTMEET_PROFILE
$previousPath = $env:PATH
$previousLogging = $env:QT_FORCE_STDERR_LOGGING
try {
    $env:SMARTMEET_CONFIG = Join-Path $PSScriptRoot 'smartmeet.local.ini'
    $env:SMARTMEET_PROFILE = 'local'
    $env:PATH = "$QtBin;$OpenCvBin;$previousPath"
    $env:QT_FORCE_STDERR_LOGGING = '1'
    $launchResult = & python (Join-Path $PSScriptRoot 'launch_client.py') --executable $executablePath --stdout $stdout --stderr $stderr
    if ($LASTEXITCODE -ne 0) { throw 'Client launch failed; check the Python error above.' }
    $clientPid = ($launchResult | ConvertFrom-Json).pid
    Write-Host "SmartMeet started. PID=$clientPid"
    Write-Host "Log: $stderr"
    if ($Wait) {
        $process = Get-Process -Id $clientPid -ErrorAction SilentlyContinue
        if ($process) {
            $null = $process.Handle
            $process.WaitForExit()
            Write-Host "SmartMeet exited: $($process.ExitCode)"
        }
    }
} finally {
    $env:SMARTMEET_CONFIG = $previousConfig
    $env:SMARTMEET_PROFILE = $previousProfile
    $env:PATH = $previousPath
    $env:QT_FORCE_STDERR_LOGGING = $previousLogging
}
