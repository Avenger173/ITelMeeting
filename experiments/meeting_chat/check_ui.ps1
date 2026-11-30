param([string]$BuildDirectory='build/webrtc/qt-main-debug')
$ErrorActionPreference='Stop'
$project=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$logs=Join-Path $project 'build/webrtc'
$nonce=[Guid]::NewGuid().ToString('N').Substring(0,8)
$password=[Guid]::NewGuid().ToString('N')
$receipt=Join-Path $logs ('chat-ui-'+$nonce+'.json')
$client=$null
$seed=$null
$preferences=@{}
$preferenceKey='Software\SmartMeet\SmartMeet\auth'
$savedKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($preferenceKey)
if ($savedKey) {
    foreach($name in @('remember_user','last_user','last_room')) {
        if ($savedKey.GetValueNames() -contains $name) { $preferences[$name]=@($savedKey.GetValue($name),$savedKey.GetValueKind($name)) }
    }
    $savedKey.Dispose()
}
$savedEnvironment=@{}
foreach($name in @('PATH','SMARTMEET_CONFIG','SMARTMEET_PROFILE','QT_FORCE_STDERR_LOGGING','SMARTMEET_CHAT_TEST_NONCE','SMARTMEET_CHAT_TEST_PASSWORD')) { $savedEnvironment[$name]=[Environment]::GetEnvironmentVariable($name,'Process') }
Add-Type -AssemblyName UIAutomationClient
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ChatTestWindow {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr handle, uint message, IntPtr first, IntPtr second);
}
'@
function Find-Window([string]$title) {
    $condition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,$client.Id)
    $windows=[System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$condition)
    foreach($window in $windows) { if ($window.Current.Name -eq $title) { return $window } }
    return $null
}
function Wait-Window([string]$title) {
    for($attempt=0;$attempt -lt 80;$attempt++) { $window=Find-Window $title; if($window -and -not $window.Current.IsOffscreen) { return $window }; Start-Sleep -Milliseconds 200 }
    throw "Window did not appear: $title"
}
function Control($window,[string]$suffix) {
    $elements=$window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
    foreach($element in $elements) { if ($element.Current.AutomationId.EndsWith('.'+$suffix)) { return $element } }
    throw "Control missing: $suffix"
}
function Invoke-Control($element) { ([System.Windows.Automation.InvokePattern]$element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)).Invoke() }
function Set-Input($window,[string]$suffix,[string]$value) {
    ([System.Windows.Automation.ValuePattern](Control $window $suffix).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)).SetValue($value)
}
function Read-Chat($window) {
    $text=[System.Windows.Automation.TextPattern](Control $window 'chatMessageLog').GetCurrentPattern([System.Windows.Automation.TextPattern]::Pattern)
    return $text.DocumentRange.GetText(-1)
}
try {
    $env:SMARTMEET_CHAT_TEST_NONCE=$nonce
    $env:SMARTMEET_CHAT_TEST_PASSWORD=$password
    $seed=Start-Process python -ArgumentList @('-X','utf8',(Join-Path $PSScriptRoot 'check_chat.py'),'--hold-receipt',$receipt) -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $logs 'chat-seed.err.log')
    $null=$seed.Handle
    for($attempt=0;$attempt -lt 100;$attempt++) { if(Test-Path $receipt) { break }; if($seed.HasExited) { throw 'Chat seed failed' }; Start-Sleep -Milliseconds 200 }
    if(-not (Test-Path $receipt)) { throw 'Chat seed timed out' }
    $details=Get-Content $receipt -Raw -Encoding UTF8 | ConvertFrom-Json
    $env:PATH='D:\QT4.9.0\6.9.0\msvc2022_64\bin;D:\Opencv\opencv-4.8.0-windows\opencv\build\x64\vc16\bin;'+$env:PATH
    $env:SMARTMEET_CONFIG=Join-Path $project 'rtc/smartmeet.local.ini'
    $env:SMARTMEET_PROFILE='local'
    $env:QT_FORCE_STDERR_LOGGING='1'
    $executable=Join-Path (Join-Path $project $BuildDirectory) 'SmartMeet.exe'
    $client=Start-Process $executable -WorkingDirectory (Split-Path -Parent $executable) -PassThru -RedirectStandardError (Join-Path $logs 'chat-ui.err.log')
    $null=$client.Handle
    for($cycle=1;$cycle -le 2;$cycle++) {
        $workbench=Wait-Window 'SmartMeet 音视频工作台'
        Invoke-Control (Control $workbench 'enterMeetingButton')
        $meeting=Wait-Window 'SmartMeet视频会议系统'
        Set-Input $meeting 'loginUserEdit' ('rtc_smoke_'+$nonce+'b')
        Set-Input $meeting 'loginPasswordEdit' $password
        Set-Input $meeting 'loginRoomEdit' $details.room
        if($cycle -eq 1) { Invoke-Control (Control $meeting 'loginRegisterButton') } else { Invoke-Control (Control $meeting 'loginLoginButton') }
        $ready=$false
        for($attempt=0;$attempt -lt 120;$attempt++) {
            $status=(Control $meeting 'chatHistoryStatus').Current.Name
            $text=Read-Chat $meeting
            if($status -eq '本场聊天记录已同步' -and $text.Contains('live-ui-'+$cycle)) { $ready=$true; break }
            Start-Sleep -Milliseconds 200
        }
        if(-not $ready) { throw 'Late join/re-entry history did not synchronize' }
        for($index=0;$index -lt 105;$index++) {
            if([regex]::Matches($text,('seed-{0:000}' -f $index)).Count -ne 1) { throw "Missing or duplicated seed message: $index" }
        }
        Invoke-Control (Control $meeting 'syncChatHistoryButton')
        Start-Sleep -Milliseconds 500
        if([regex]::Matches((Read-Chat $meeting),'seed-000').Count -ne 1) { throw 'Manual sync duplicated history' }
        & python (Join-Path $project 'experiments/workbench/capture_window.py') --handle $meeting.Current.NativeWindowHandle --output (Join-Path $logs 'chat-history-ui.png')
        $items=$meeting.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
        foreach($item in $items) { if($item.Current.Name -eq '返回首页') { Invoke-Control $item; break } }
        $null=Wait-Window 'SmartMeet 音视频工作台'
    }
    $workbench=Wait-Window 'SmartMeet 音视频工作台'
    [ChatTestWindow]::PostMessage([IntPtr]$workbench.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
    if(-not $client.WaitForExit(15000) -or $client.ExitCode -ne 0) { throw 'Qt client did not exit cleanly' }
    if(-not $seed.WaitForExit(10000) -or $seed.ExitCode -ne 0) { throw 'Seed member did not observe both exits' }
    Write-Output "PASS: Qt late join, 105-message pagination, concurrent live chat, manual deduplication, return/re-entry and clean exit. Room=$($details.room)"
} finally {
    if($client -and -not $client.HasExited) {
        $workbench=Find-Window 'SmartMeet 音视频工作台'
        if($workbench) { [ChatTestWindow]::PostMessage([IntPtr]$workbench.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null; $client.WaitForExit(15000) | Out-Null }
    }
    if($seed -and -not $seed.HasExited) { Stop-Process -Id $seed.Id }
    foreach($name in $savedEnvironment.Keys) { [Environment]::SetEnvironmentVariable($name,$savedEnvironment[$name],'Process') }
    $savedKey=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($preferenceKey)
    foreach($name in @('remember_user','last_user','last_room')) {
        if($preferences.ContainsKey($name)) { $savedKey.SetValue($name,$preferences[$name][0],$preferences[$name][1]) } else { $savedKey.DeleteValue($name,$false) }
    }
    $savedKey.Dispose()
}
