param([string]$BuildDirectory='build/webrtc/qt-main-debug',[switch]$WithMedia)
$ErrorActionPreference='Stop'
$projectDirectory=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$executable=Join-Path (Join-Path $projectDirectory $BuildDirectory) 'SmartMeet.exe'
Add-Type -AssemblyName UIAutomationClient
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WorkbenchTestWindow {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr handle, uint message, IntPtr first, IntPtr second);
}
'@
$previousPath=$env:PATH
$previousConfig=$env:SMARTMEET_CONFIG
$previousProfile=$env:SMARTMEET_PROFILE
$previousLogging=$env:QT_FORCE_STDERR_LOGGING
$client=$null
$preferences=@{}
$preferenceKey='Software\SmartMeet\SmartMeet\auth'
if ($WithMedia) {
    $savedKey=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($preferenceKey)
    if ($savedKey) {
        foreach($name in @('remember_user','last_user','last_room')) {
            if ($savedKey.GetValueNames() -contains $name) { $preferences[$name]=@($savedKey.GetValue($name),$savedKey.GetValueKind($name)) }
        }
        $savedKey.Dispose()
    }
}
$testUser='rtc_smoke_'+[Guid]::NewGuid().ToString('N').Substring(0,8)+'a'
$testPassword=[Guid]::NewGuid().ToString('N')
$testRoom=[string](Get-Random -Minimum 100000 -Maximum 999999)
try {
    $env:PATH='D:\QT4.9.0\6.9.0\msvc2022_64\bin;D:\Opencv\opencv-4.8.0-windows\opencv\build\x64\vc16\bin;'+$env:PATH
    $env:SMARTMEET_CONFIG=Join-Path $projectDirectory 'rtc/smartmeet.local.ini'
    $env:SMARTMEET_PROFILE='local'
    $env:QT_FORCE_STDERR_LOGGING='1'
    $logs=Join-Path $projectDirectory 'build/webrtc'
    $client=Start-Process -FilePath $executable -WorkingDirectory (Split-Path -Parent $executable) -PassThru -RedirectStandardError (Join-Path $logs 'workbench-navigation.err.log') -RedirectStandardOutput (Join-Path $logs 'workbench-navigation.out.log')
    $null=$client.Handle
    function Find-Window([string]$title) {
        $processCondition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,$client.Id)
        $windows=[System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$processCondition)
        foreach($window in $windows) { if ($window.Current.Name -eq $title -and -not $window.Current.IsOffscreen) { return $window } }
        return $null
    }
    function Wait-Window([string]$title) {
        for($attempt=0;$attempt -lt 80;$attempt++) { $window=Find-Window $title; if($window) { return $window }; Start-Sleep -Milliseconds 200 }
        throw "Window did not appear: $title"
    }
    function Find-Control($window,[string]$suffix) {
        $elements=$window.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
        foreach($element in $elements) { if ($element.Current.AutomationId.EndsWith('.'+$suffix)) { return $element } }
        throw "Control did not appear: $suffix"
    }
    function Invoke-Control($control) {
        $pattern=[System.Windows.Automation.InvokePattern]$control.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
        $pattern.Invoke()
    }
    function Set-Input($window,[string]$suffix,[string]$value) {
        $pattern=[System.Windows.Automation.ValuePattern](Find-Control $window $suffix).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
        $pattern.SetValue($value)
    }
    $workbench=Wait-Window 'SmartMeet 音视频工作台'
    $workbenchHandle=[IntPtr]$workbench.Current.NativeWindowHandle
    if ([string](Get-Content (Join-Path $logs 'workbench-navigation.err.log') -Raw -ErrorAction SilentlyContinue) -match '\[Config\] loaded') { throw 'Meeting was created before entering its module' }
    $directory=(Find-Control $workbench 'recordingPath').Current.Name
    if ($directory -notmatch '^D:[\\/]') { throw "Unexpected recording directory: $directory" }
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $workbench.Current.NativeWindowHandle --output (Join-Path $logs 'workbench-home.png')
    if ($LASTEXITCODE -ne 0) { throw 'Home screenshot failed' }
    $transform=[System.Windows.Automation.TransformPattern]$workbench.GetCurrentPattern([System.Windows.Automation.TransformPattern]::Pattern)
    $transform.Resize(800,600)
    Start-Sleep -Milliseconds 300
    & python (Join-Path $PSScriptRoot 'capture_window.py') --handle $workbench.Current.NativeWindowHandle --output (Join-Path $logs 'workbench-compact.png')
    if ($LASTEXITCODE -ne 0) { throw 'Compact screenshot failed' }
    for($cycle=0;$cycle -lt 3;$cycle++) {
        Invoke-Control (Find-Control $workbench 'enterMeetingButton')
        $meeting=Wait-Window 'SmartMeet视频会议系统'
        if ($WithMedia -and $cycle -lt 2) {
            Set-Input $meeting 'loginUserEdit' $testUser
            Set-Input $meeting 'loginPasswordEdit' $testPassword
            Set-Input $meeting 'loginRoomEdit' $testRoom
            if ($cycle -eq 0) { Invoke-Control (Find-Control $meeting 'loginRegisterButton') }
            else { Invoke-Control (Find-Control $meeting 'loginLoginButton') }
            $connected=$false
            for($attempt=0;$attempt -lt 80;$attempt++) {
                $messages=[string](Get-Content (Join-Path $logs 'workbench-navigation.err.log') -Raw -Encoding Default)
                if ([regex]::Matches($messages,'RTC 媒体连接成功').Count -gt $cycle) { $connected=$true; break }
                Start-Sleep -Milliseconds 200
            }
            if (-not $connected) { throw 'RTC did not connect after entering/re-entering the module' }
            Invoke-Control (Find-Control $meeting 'startMeetingButton')
            $published=$false
            for($attempt=0;$attempt -lt 80;$attempt++) {
                if ((Find-Control $meeting 'meetingStatsLabel').Current.Name.Contains('音视频已发布')) { $published=$true; break }
                Start-Sleep -Milliseconds 200
            }
            if (-not $published) { throw 'RTC media did not publish' }
            Start-Sleep -Milliseconds 800
            Write-Output "Media cycle $cycle published successfully."
        }
        if ($cycle -eq 0) {
            $items=$meeting.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
            $back=$null
            foreach($item in $items) { if($item.Current.Name -eq '返回首页') { $back=$item; break } }
            if (-not $back) { throw 'Return-to-home action missing' }
            Invoke-Control $back
        } elseif ($cycle -eq 1) {
            [WorkbenchTestWindow]::PostMessage([IntPtr]$meeting.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
        } else {
            [WorkbenchTestWindow]::PostMessage($workbenchHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
        }
        if ($cycle -lt 2) { $workbench=Wait-Window 'SmartMeet 音视频工作台'; if($client.HasExited) { throw 'Returning home quit the application' } }
    }
    if (-not $client.WaitForExit(15000)) { throw 'Workbench did not shut down its meeting window' }
    if ($client.ExitCode -ne 0) { throw "Application crashed: $($client.ExitCode)" }
    Write-Output 'PASS: lazy meeting creation, D-drive path, menu return, window-close return, repeated entry and application shutdown.'
    if ($WithMedia) { Write-Output "PASS: real audio/video publishing survives module destruction and re-entry. Temporary account: $testUser" }
} finally {
    if ($client -and -not $client.HasExited) {
        $processCondition=New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty,$client.Id)
        $windows=[System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$processCondition)
        foreach($window in $windows) {
            if ($window.Current.Name -eq 'SmartMeet 音视频工作台') {
                [WorkbenchTestWindow]::PostMessage([IntPtr]$window.Current.NativeWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
                break
            }
        }
        $client.WaitForExit(15000) | Out-Null
    }
    $env:PATH=$previousPath
    $env:SMARTMEET_CONFIG=$previousConfig
    $env:SMARTMEET_PROFILE=$previousProfile
    $env:QT_FORCE_STDERR_LOGGING=$previousLogging
    if ($WithMedia) {
        $savedKey=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($preferenceKey)
        foreach($name in @('remember_user','last_user','last_room')) {
            if ($preferences.ContainsKey($name)) { $savedKey.SetValue($name,$preferences[$name][0],$preferences[$name][1]) }
            else { $savedKey.DeleteValue($name,$false) }
        }
        $savedKey.Dispose()
    }
}
