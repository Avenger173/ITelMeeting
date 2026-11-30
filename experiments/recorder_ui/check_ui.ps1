param()
$ErrorActionPreference='Stop'
$project=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$logs=Join-Path $project 'build/webrtc'
$nonce=[Guid]::NewGuid().ToString('N').Substring(0,8)
$password=[Guid]::NewGuid().ToString('N')
$prefix=Join-Path $logs ('recorder-ui-'+$nonce)
$client=$null
$server=$null
$peer=$null
$workbenchHandle=[IntPtr]::Zero
$preferences=@{}
$preferenceKey='Software\SmartMeet\SmartMeet\auth'
$savedKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($preferenceKey)
if($savedKey) {
    foreach($name in @('remember_user','last_user','last_room')) { if($savedKey.GetValueNames() -contains $name) { $preferences[$name]=@($savedKey.GetValue($name),$savedKey.GetValueKind($name)) } }
    $savedKey.Dispose()
}
$names=@('PATH','SMARTMEET_CONFIG','SMARTMEET_PROFILE','QT_FORCE_STDERR_LOGGING','SMARTMEET_RECORDER_TEST_PREFIX','SMARTMEET_RECORDER_TEST_NONCE','SMARTMEET_RECORDER_TEST_PASSWORD')
$environment=@{}
foreach($name in $names) { $environment[$name]=[Environment]::GetEnvironmentVariable($name,'Process') }
Add-Type -AssemblyName UIAutomationClient
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class RecorderTestWindow {
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X; public int Y; }
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr handle, uint message, IntPtr first, IntPtr second);
    [DllImport("user32.dll")] public static extern bool ScreenToClient(IntPtr handle, ref Point point);
}
'@
function Windows {
    $condition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,$client.Id)
    return [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$condition)
}
function Window([string]$title) {
    for($attempt=0;$attempt -lt 80;$attempt++) { foreach($window in (Windows)) { if($window.Current.Name -eq $title -and -not $window.Current.IsOffscreen) { return $window } }; Start-Sleep -Milliseconds 150 }
    throw "Window missing: $title"
}
function Control($window,[string]$suffix) {
    $items=$window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
    foreach($item in $items) { if($item.Current.AutomationId.EndsWith('.'+$suffix)) { return $item } }
    throw "Control missing: $suffix"
}
function Named([string]$name) {
    for($attempt=0;$attempt -lt 40;$attempt++) {
        foreach($window in (Windows)) {
            $items=$window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
            foreach($item in $items) { if($item.Current.Name.Replace('&','') -eq $name -and -not $item.Current.IsOffscreen) { return $item } }
        }
        Start-Sleep -Milliseconds 100
    }
    $visible=@()
    foreach($window in (Windows)) {
        $visible+=$window.Current.Name
        $items=$window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
        foreach($item in $items) { if(-not $item.Current.IsOffscreen -and $item.Current.ControlType.ProgrammaticName -match 'Button|MenuItem') { $visible+=$item.Current.Name } }
    }
    throw "Action missing: $name; visible controls: $($visible -join ', ')"
}
function Click-Control($item,[bool]$arrow=$false) {
    $rectangle=$item.Current.BoundingRectangle
    $point=New-Object RecorderTestWindow+Point
    $point.X=if($arrow) { [int]($rectangle.Right-5) } else { [int]($rectangle.Left+$rectangle.Width/2) }
    $point.Y=[int]($rectangle.Top+$rectangle.Height/2)
    $ancestor=$item
    while($ancestor -and $ancestor.Current.NativeWindowHandle -eq 0) { $ancestor=[System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($ancestor) }
    if(-not $ancestor -or $ancestor.Current.ProcessId -ne $client.Id) { throw 'No owned window for click' }
    $handle=[IntPtr]$ancestor.Current.NativeWindowHandle
    [RecorderTestWindow]::ScreenToClient($handle,[ref]$point) | Out-Null
    $location=[IntPtr](($point.Y -shl 16) -bor ($point.X -band 0xffff))
    [RecorderTestWindow]::PostMessage($handle,0x201,[IntPtr]1,$location) | Out-Null
    [RecorderTestWindow]::PostMessage($handle,0x202,[IntPtr]::Zero,$location) | Out-Null
}
function Invoke-Control($item) { Click-Control $item }
function Open-More($meeting) { Click-Control (Control $meeting 'moreMenuButton') $true }
function Set-Input($window,[string]$name,[string]$value) { ([System.Windows.Automation.ValuePattern](Control $window $name).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)).SetValue($value) }
function Login($meeting,[bool]$register) {
    Set-Input $meeting 'loginUserEdit' ('rtc_smoke_'+$nonce+'a')
    Set-Input $meeting 'loginPasswordEdit' $password
    Set-Input $meeting 'loginRoomEdit' ('ui_smoke_'+$nonce)
    if($register) { Invoke-Control (Control $meeting 'loginRegisterButton') } else { Invoke-Control (Control $meeting 'loginLoginButton') }
    Start-Sleep -Milliseconds 1500
}
function Wait-Active([int]$expected) {
    for($attempt=0;$attempt -lt 100;$attempt++) {
        $health=Invoke-RestMethod 'http://127.0.0.1:18082/healthz' -TimeoutSec 3
        if($health.recorders.active -eq $expected) { return }
        Start-Sleep -Milliseconds 150
    }
    throw "Unexpected active worker count; wanted $expected"
}
try {
    if(Get-NetTCPConnection -State Listen -LocalPort 18082 -ErrorAction SilentlyContinue) { throw 'Test port 18082 is occupied' }
    $python=Join-Path $project 'pythonMeetingService/.venv/Scripts/python.exe'
    $server=Start-Process $python -ArgumentList @('-X','utf8','-m','uvicorn','main:app','--host','127.0.0.1','--port','18082','--no-access-log') -WorkingDirectory (Join-Path $project 'pythonMeetingService') -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $logs 'recorder-manager-ui.err.log')
    for($attempt=0;$attempt -lt 50;$attempt++) { try { $null=Invoke-RestMethod 'http://127.0.0.1:18082/healthz' -TimeoutSec 1; break } catch { Start-Sleep -Milliseconds 150 } }
    $env:SMARTMEET_RECORDER_TEST_PREFIX=$prefix
    $env:SMARTMEET_RECORDER_TEST_NONCE=$nonce
    $env:SMARTMEET_RECORDER_TEST_PASSWORD=$password
    $peer=Start-Process $python -ArgumentList @('-X','utf8',(Join-Path $project 'experiments/meeting_asr/ui_peer.py')) -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $logs 'recorder-ui-peer.err.log')
    $null=$peer.Handle
    $config=Join-Path $logs ('recorder-ui-'+$nonce+'.ini')
    ((Get-Content (Join-Path $project 'rtc/smartmeet.local.ini') -Raw -Encoding UTF8)+"`n[meeting_service]`nurl=http://127.0.0.1:18082`n") | Set-Content -LiteralPath $config -Encoding UTF8
    $env:SMARTMEET_CONFIG=$config
    $env:SMARTMEET_PROFILE='local'
    $env:QT_FORCE_STDERR_LOGGING='1'
    $env:PATH='D:\QT4.9.0\6.9.0\msvc2022_64\bin;D:\Opencv\opencv-4.8.0-windows\opencv\build\x64\vc16\bin;'+$env:PATH
    $executable=Join-Path $project 'build/webrtc/qt-main-debug/SmartMeet.exe'
    $client=Start-Process $executable -WorkingDirectory (Split-Path -Parent $executable) -PassThru -RedirectStandardError (Join-Path $logs 'recorder-ui-client.err.log')
    $null=$client.Handle
    $workbench=Window 'SmartMeet 音视频工作台'
    $workbenchHandle=[IntPtr]$workbench.Current.NativeWindowHandle
    Invoke-Control (Control $workbench 'enterMeetingButton')
    $meeting=Window 'SmartMeet视频会议系统'
    Login $meeting $true
    Open-More $meeting
    $start=Named '开启共享转写'
    if(-not $start.Current.IsEnabled) { throw 'Host start action is disabled' }
    Invoke-Control $start
    Invoke-Control (Named '取消')
    Wait-Active 0
    Set-Content -LiteralPath ($prefix+'.join') -Value 'join' -Encoding ASCII
    for($attempt=0;$attempt -lt 80;$attempt++) { if(Test-Path ($prefix+'.ready')) { break }; Start-Sleep -Milliseconds 100 }
    if(-not (Test-Path ($prefix+'.ready'))) { throw 'Peer did not join' }
    Open-More $meeting
    Invoke-Control (Named '开启共享转写')
    Invoke-Control (Named '确认开启')
    Wait-Active 1
    $ready=$false
    for($attempt=0;$attempt -lt 100;$attempt++) { if((Control $meeting 'signalBadgeLabel').Current.Name.Contains('共享音轨记录中')) { $ready=$true; break }; Start-Sleep -Milliseconds 150 }
    if(-not $ready) { throw 'Qt did not show the authoritative recorder status' }
    Open-More $meeting
    Invoke-Control (Named '停止共享转写')
    Wait-Active 0
    for($attempt=0;$attempt -lt 80;$attempt++) { if(-not (Control $meeting 'signalBadgeLabel').Current.Name.Contains('共享')) { break }; Start-Sleep -Milliseconds 100 }
    Open-More $meeting
    Invoke-Control (Named '开启共享转写')
    Invoke-Control (Named '确认开启')
    Wait-Active 1
    $ready=$false
    for($attempt=0;$attempt -lt 100;$attempt++) { if((Control $meeting 'signalBadgeLabel').Current.Name.Contains('共享音轨记录中')) { $ready=$true; break }; Start-Sleep -Milliseconds 150 }
    if(-not $ready) { throw 'UI stop/start did not restore the recorder' }
    Invoke-Control (Named '转写')
    Set-Content -LiteralPath ($prefix+'.publish') -Value 'publish' -Encoding ASCII
    $initialText=''
    for($attempt=0;$attempt -lt 200;$attempt++) {
        $pattern=[System.Windows.Automation.TextPattern](Control $meeting 'transcriptLog').GetCurrentPattern([System.Windows.Automation.TextPattern]::Pattern)
        $initialText=$pattern.DocumentRange.GetText(-1).Trim()
        if($initialText.Contains('rtc_smoke_'+$nonce+'b') -and $initialText.Contains('转写')) { break }
        Start-Sleep -Milliseconds 150
    }
    if(-not $initialText.Contains('rtc_smoke_'+$nonce+'b')) { throw 'Real ASR was not displayed in the transcript tab' }
    & python (Join-Path $project 'experiments/workbench/capture_window.py') --handle $meeting.Current.NativeWindowHandle --output (Join-Path $logs 'recorder-ui-running.png')
    if($LASTEXITCODE -ne 0) { throw 'Recorder screenshot failed' }
    Invoke-Control (Named '返回首页')
    $workbench=Window 'SmartMeet 音视频工作台'
    Wait-Active 1
    Invoke-Control (Control $workbench 'enterMeetingButton')
    $meeting=Window 'SmartMeet视频会议系统'
    Login $meeting $false
    Invoke-Control (Named '转写')
    $restored=$false
    for($attempt=0;$attempt -lt 100;$attempt++) {
        $pattern=[System.Windows.Automation.TextPattern](Control $meeting 'transcriptLog').GetCurrentPattern([System.Windows.Automation.TextPattern]::Pattern)
        if($pattern.DocumentRange.GetText(-1).Contains($initialText)) { $restored=$true; break }
        Start-Sleep -Milliseconds 150
    }
    if(-not $restored) { throw 'Saved transcription was not restored on rejoin' }
    Invoke-Control (Control $meeting 'syncTranscriptButton')
    Open-More $meeting
    if((Named '开启共享转写').Current.IsEnabled -or (Named '停止共享转写').Current.IsEnabled) { throw 'Ordinary member received recorder controls' }
    $shell=New-Object -ComObject WScript.Shell
    $shell.SendKeys('{ESC}')
    Set-Content -LiteralPath ($prefix+'.stop') -Value 'stop' -Encoding ASCII
    Wait-Active 0
    Invoke-Control (Named '返回首页')
    $workbench=Window 'SmartMeet 音视频工作台'
    [RecorderTestWindow]::PostMessage([IntPtr]$workbench.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
    if(-not $client.WaitForExit(15000) -or $client.ExitCode -ne 0) { throw 'Qt client did not exit cleanly' }
    if(-not $peer.WaitForExit(10000) -or $peer.ExitCode -ne 0) { throw 'Peer did not stop its recorder' }
    Write-Output "PASS: UI start/stop/restart, real ASR display, saved transcript rejoin, member permissions and clean exit. Room=ui_smoke_$nonce"
} finally {
    if($client -and -not $client.HasExited) {
        if($workbenchHandle -ne [IntPtr]::Zero) { [RecorderTestWindow]::PostMessage($workbenchHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null }
        $client.WaitForExit(15000) | Out-Null
    }
    if($peer -and -not $peer.HasExited) { Stop-Process -Id $peer.Id }
    if($server -and -not $server.HasExited) { Stop-Process -Id $server.Id }
    foreach($name in $environment.Keys) { [Environment]::SetEnvironmentVariable($name,$environment[$name],'Process') }
    $savedKey=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($preferenceKey)
    foreach($name in @('remember_user','last_user','last_room')) { if($preferences.ContainsKey($name)) { $savedKey.SetValue($name,$preferences[$name][0],$preferences[$name][1]) } else { $savedKey.DeleteValue($name,$false) } }
    $savedKey.Dispose()
}
