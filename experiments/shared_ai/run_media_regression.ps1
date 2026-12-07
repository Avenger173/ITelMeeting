param(
    [string]$BuildDirectory='build/webrtc/qt-smoke',
    [string]$Endpoint='ws://192.168.16.132:9001',
    [string]$QtBin='D:/QT4.9.0/6.9.0/msvc2022_64/bin'
)
$ErrorActionPreference='Stop'
$project=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$executable=Join-Path (Join-Path $project $BuildDirectory) 'smartmeet_qt_rtc_smoke.exe'
if(-not (Test-Path -LiteralPath $executable)) { throw 'Build experiments/qt_rtc before running this check.' }
$address=[Uri]$Endpoint
if($address.Scheme -notin @('ws','wss') -or $address.UserInfo) { throw 'Expected a business WebSocket address without credentials.' }
$output=Join-Path $project ('build/webrtc/d6-media-'+[Guid]::NewGuid().ToString('N').Substring(0,8))
$null=New-Item -ItemType Directory -Path $output
$names=@('PATH','SMARTMEET_SIGNAL_URL','QT_FORCE_STDERR_LOGGING','SMARTMEET_RTC_RECEIVER_ONLY','SMARTMEET_RTC_KICK_TEST','SMARTMEET_RTC_CONTROL_TEST','SMARTMEET_RTC_ROOM_CONTROL_TEST','SMARTMEET_RTC_DELAY_PUBLISH','SMARTMEET_RTC_REVERSE_PUBLISH','SMARTMEET_RTC_TEST_SECONDS')
$previous=@{}
foreach($name in $names) { $previous[$name]=[Environment]::GetEnvironmentVariable($name) }
$results=@()
$client=$null
try {
    $env:PATH=$QtBin+';'+$env:PATH
    $env:SMARTMEET_SIGNAL_URL=$Endpoint
    $env:QT_FORCE_STDERR_LOGGING='1'
    foreach($mode in @('bidirectional','receiver-only','host-controls','roles-and-sharing')) {
        foreach($name in $names | Where-Object { $_ -like 'SMARTMEET_RTC_*' }) { [Environment]::SetEnvironmentVariable($name,$null) }
        if($mode -eq 'receiver-only') { $env:SMARTMEET_RTC_RECEIVER_ONLY='1' }
        if($mode -eq 'host-controls') { $env:SMARTMEET_RTC_CONTROL_TEST='1' }
        if($mode -eq 'roles-and-sharing') { $env:SMARTMEET_RTC_ROOM_CONTROL_TEST='1' }
        $errors=Join-Path $output ($mode+'.err.log')
        $stdout=Join-Path $output ($mode+'.out.log')
        Write-Output "Running synthetic media mode: $mode"
        $client=Start-Process -FilePath $executable -WorkingDirectory (Split-Path -Parent $executable) -WindowStyle Hidden -PassThru -RedirectStandardError $errors -RedirectStandardOutput $stdout
        $null=$client.Handle
        if(-not $client.WaitForExit(90000)) { $client.Kill();$client.WaitForExit();throw "Synthetic client timed out: $mode" }
        $log=[string](Get-Content -LiteralPath $errors -Raw -Encoding Default)
        $rooms=@([regex]::Matches($log,'\brtc_smoke_[a-f0-9]{8}(?=[ab]?\b)') | ForEach-Object { $_.Value } | Sort-Object -Unique)
        $passed=$client.ExitCode -eq 0 -and $rooms.Count -eq 1
        $results+=@{mode=$mode;passed=$passed;exit_code=$client.ExitCode;rooms=$rooms;log=$errors}
        if(-not $passed) { throw "Synthetic media assertion failed: $mode; inspect $errors" }
        Write-Output "PASS: $mode / $($rooms[0])"
    }
} finally {
    if($client -and -not $client.HasExited) { $client.Kill();$client.WaitForExit() }
    foreach($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name,$previous[$name]) }
    @{cases=$results;complete=($results.Count -eq 4 -and @($results | Where-Object { -not $_.passed }).Count -eq 0)} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output 'receipt.json') -Encoding UTF8
    Write-Output "Receipt: $output/receipt.json"
}
