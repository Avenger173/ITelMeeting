param([string]$BuildDirectory='build/webrtc/qt-main-debug')
$ErrorActionPreference='Stop'
$project=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$executable=Join-Path (Join-Path $project $BuildDirectory) 'SmartMeet.exe'
$logs=Join-Path $project 'build/webrtc'
Add-Type -AssemblyName UIAutomationClient
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WorkspaceTestWindow {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr handle, uint message, IntPtr first, IntPtr second);
}
'@
$saved=@{}
foreach($name in @('PATH','SMARTMEET_CONFIG','SMARTMEET_PROFILE','SMARTMEET_SIGNAL_URL','SMARTMEET_ACCOUNT_CACHE_DIR','QT_FORCE_STDERR_LOGGING')) { $saved[$name]=[Environment]::GetEnvironmentVariable($name) }
$nonce=[Guid]::NewGuid().ToString('N').Substring(0,8)
$username='workspace_smoke_'+$nonce
$password=[Guid]::NewGuid().ToString('N')
$room=[string](Get-Random -Minimum 100000 -Maximum 999999)
$errorLog=Join-Path $logs ("workspace-"+$nonce+'.err.log')
Write-Output "Synthetic test scope: $username / $room"
$client=$null
$originalClipboard=Get-Clipboard -Raw
try {
    $env:PATH='D:\QT4.9.0\6.9.0\msvc2022_64\bin;D:\Opencv\opencv-4.8.0-windows\opencv\build\x64\vc16\bin;'+$env:PATH
    $env:SMARTMEET_CONFIG=Join-Path $project 'rtc/smartmeet.local.ini'
    $env:SMARTMEET_PROFILE='local'
    $env:SMARTMEET_SIGNAL_URL=$null
    $env:SMARTMEET_ACCOUNT_CACHE_DIR=Join-Path $logs ('workspace-account-'+$nonce)
    $env:QT_FORCE_STDERR_LOGGING='1'
    $launched=& python (Join-Path $project 'rtc/launch_client.py') --executable $executable --stderr $errorLog --stdout (Join-Path $logs ("workspace-"+$nonce+'.out.log'))
    if($LASTEXITCODE -ne 0) { throw 'Client launch failed' }
    $client=Get-Process -Id ($launched | ConvertFrom-Json).pid
    $null=$client.Handle
    function Find-Window([string]$title) {
        $condition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,$client.Id)
        $windows=[System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$condition)
        foreach($window in $windows) {
            if($window.Current.Name -eq $title -and -not $window.Current.IsOffscreen) { return $window }
            foreach($child in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants,$condition)) { if($child.Current.Name -eq $title -and $child.Current.ControlType -eq [System.Windows.Automation.ControlType]::Window -and -not $child.Current.IsOffscreen) { return $child } }
        }
        return $null
    }
    function Wait-For([scriptblock]$condition,[string]$message) {
        for($attempt=0;$attempt -lt 100;$attempt++) { try { if(&$condition) { return } } catch { if($_.Exception.Message -notlike 'Control missing:*') { throw } }; if($client.HasExited) { throw 'Client exited unexpectedly' }; Start-Sleep -Milliseconds 200 }
        throw $message
    }
    function Find-Control($window,[string]$suffix) {
        foreach($element in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)) {
            if($element.Current.AutomationId.EndsWith('.'+$suffix)) { return $element }
        }
        throw "Control missing: $suffix"
    }
    function Click($window,[string]$suffix) {
        $control=Find-Control $window $suffix
        $pattern=$null
        if($control.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern,[ref]$pattern)) {
            $pattern.Invoke()
        } else {
            ([System.Windows.Automation.TogglePattern]$control.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)).Toggle()
        }
        Start-Sleep -Milliseconds 200
    }
    function Input($window,[string]$suffix,[string]$value) {
        ([System.Windows.Automation.ValuePattern](Find-Control $window $suffix).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)).SetValue($value)
    }
    function Close-Meeting($meeting) {
        [WorkspaceTestWindow]::PostMessage([IntPtr]$meeting.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
        Wait-For { -not (Find-Window 'SmartMeet视频会议系统') } 'Conference did not close'
    }
    Wait-For { Find-Window 'SmartMeet 音视频工作台' } 'Workbench did not appear'
    $workbench=Find-Window 'SmartMeet 音视频工作台'
    if(Find-Window 'SmartMeet视频会议系统') { throw 'Meeting opened before account login' }
    Wait-For { Find-Window '账号与头像' } 'Compact account dialog missing'
    $account=Find-Window '账号与头像'
    if($account.Current.BoundingRectangle.Width -gt 680) { throw 'Account dialog is unnecessarily wide' }
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $account.Current.NativeWindowHandle --output (Join-Path $logs 'workspace-login.png')
    Input $account 'workspaceUsername' $username
    Input $account 'workspacePassword' $password
    Click $account 'workspaceRegisterButton'
    Wait-For { -not (Find-Window '账号与头像') } 'Software login failed'
    Click $workbench 'navProfileButton'
    $account=Find-Window '账号与头像'
    Click $account 'presetAvatar4'
    Wait-For { (Find-Control $account 'workspaceAccountStatus').Current.Name.Contains('头像已保存') } 'Avatar did not save'
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $account.Current.NativeWindowHandle --output (Join-Path $logs 'workspace-profile.png')
    [WorkspaceTestWindow]::PostMessage([IntPtr]$account.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 200
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $workbench.Current.NativeWindowHandle --output (Join-Path $logs 'workspace-lobby.png')
    Click $workbench 'navArchivesButton'
    Wait-For { (Find-Control $workbench 'archiveMeetings').Current.IsOffscreen -eq $false } 'Archive page did not appear'
    Click $workbench 'navMeetingButton'
    if(Find-Window 'SmartMeet视频会议系统') { throw 'Lobby navigation opened a conference' }
    Click $workbench 'newMeetingButton'
    Input $workbench 'workspaceRoomEntry' $room
    Click $workbench 'createMeetingButton'
    Wait-For { Find-Window 'SmartMeet视频会议系统' } 'Custom-code create failed'
    $meeting=Find-Window 'SmartMeet视频会议系统'
    Wait-For { [regex]::Matches([string](Get-Content $errorLog -Raw -Encoding Default),'RTC 媒体连接成功').Count -ge 1 } 'RTC did not connect after entering from the lobby'
    Click $meeting 'chatButton'
    Input $meeting 'chatInputEdit' '头像回归消息 <b>正文不是HTML</b>'
    Click $meeting 'sendChatButton'
    Start-Sleep -Milliseconds 300
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $meeting.Current.NativeWindowHandle --output (Join-Path $logs 'workspace-meeting.png')
    if(-not (Find-Window 'SmartMeet 音视频工作台')) { throw 'Conference hid the homepage' }
    Click $workbench 'copyMeetingLinkButton'
    Start-Sleep -Milliseconds 300
    if((Get-Clipboard -Raw).Trim() -ne "smartmeet://join?room=$room") { throw 'Invitation has wrong code' }
    Click $workbench 'navArchivesButton'
    if(-not (Find-Window 'SmartMeet视频会议系统')) { throw 'Archives hid the conference' }
    Wait-For { (Find-Control $workbench 'archiveMeetings').FindAll([System.Windows.Automation.TreeScope]::Children,[System.Windows.Automation.Condition]::TrueCondition).Count -gt 0 } 'Archive list did not load through the software account'
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $workbench.Current.NativeWindowHandle --output (Join-Path $logs 'workspace-archives.png')
    if($LASTEXITCODE -ne 0) { throw 'Screenshot failed' }
    Close-Meeting $meeting
    if((Find-Control $workbench 'navProfileButton').Current.Name.Contains('登录')) { throw 'Closing conference logged out the account' }
    Click $workbench 'navMeetingButton'
    Click $workbench 'newMeetingButton'
    Input $workbench 'workspaceRoomEntry' $room
    Click $workbench 'createMeetingButton'
    Wait-For { Find-Window 'SmartMeet视频会议系统' } 'Recreating the room failed'
    $meeting=Find-Window 'SmartMeet视频会议系统'
    Wait-For { [regex]::Matches([string](Get-Content $errorLog -Raw -Encoding Default),'RTC 媒体连接成功').Count -ge 2 } 'RTC did not reconnect after leaving and recreating the room'
    $invocation=Start-Process -FilePath $executable -ArgumentList 'smartmeet://join?room=654321' -WindowStyle Hidden -PassThru
    if(-not $invocation.WaitForExit(5000) -or $invocation.ExitCode -ne 0) { throw 'URI was not forwarded to the running application' }
    Wait-For { ([System.Windows.Automation.ValuePattern](Find-Control $workbench 'workspaceRoomEntry').GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)).Current.Value -eq '654321' } 'URI did not prefill the lobby'
    if(-not (Find-Window 'SmartMeet视频会议系统')) { throw 'URI interrupted the ongoing conference' }
    Close-Meeting $meeting
    Click $workbench 'navProfileButton'
    $account=Find-Window '账号与头像'
    Click $account 'workspaceLogoutButton'
    Wait-For { (Find-Control $account 'workspaceUsername').Current.IsEnabled } 'Logout did not clear software session'
    [WorkspaceTestWindow]::PostMessage([IntPtr]$account.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
    [WorkspaceTestWindow]::PostMessage([IntPtr]$workbench.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
    if(-not $client.WaitForExit(15000) -or $client.ExitCode -ne 0) { throw 'Application did not exit cleanly' }
    Write-Output "PASS: startup login, lobby, custom room, simultaneous windows, shared archive login, close/recreate, URI forwarding, logout, clean exit. Test scope: $username / $room"
} finally {
    if($client -and -not $client.HasExited) {
        foreach($title in @('账号与头像','SmartMeet视频会议系统','SmartMeet 音视频工作台')) {
            $window=Find-Window $title
            if($window) { [WorkspaceTestWindow]::PostMessage([IntPtr]$window.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null; Start-Sleep -Milliseconds 500 }
        }
        $client.WaitForExit(5000) | Out-Null
    }
    if(-not [string]::IsNullOrEmpty($originalClipboard)) { Set-Clipboard -Value $originalClipboard } else { Add-Type -AssemblyName System.Windows.Forms; [System.Windows.Forms.Clipboard]::Clear() }
    foreach($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name,$saved[$name]) }
}
