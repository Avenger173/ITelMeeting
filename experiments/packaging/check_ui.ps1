param([Parameter(Mandatory=$true)][string]$Executable, [Parameter(Mandatory=$true)][string]$WorkDirectory)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PackageTestWindow {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr handle, uint message, IntPtr first, IntPtr second);
}
'@
$start = New-Object System.Diagnostics.ProcessStartInfo
$start.FileName = $Executable
$start.WorkingDirectory = $WorkDirectory
$start.UseShellExecute = $false
$client = [System.Diagnostics.Process]::Start($start)
$null = $client.Handle
try {
    function Parent-Window($element) {
        $current = $element
        while ($current -and $current.Current.ControlType -ne [System.Windows.Automation.ControlType]::Window) {
            $current = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($current)
        }
        return $current
    }
    $account = $null
    $workbench = $null
    $condition = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $client.Id)
    for ($attempt = 0; $attempt -lt 100; $attempt++) {
        if ($client.HasExited) { throw "Packaged client exited early: $($client.ExitCode)" }
        $windows = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, $condition)
        foreach ($window in $windows) {
            foreach ($element in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)) {
                if ($element.Current.AutomationId.EndsWith('.workspaceUsername')) { $account = Parent-Window $element }
                if ($element.Current.AutomationId.EndsWith('.navProfileButton')) { $workbench = Parent-Window $element }
            }
        }
        if ($account -and $workbench) { break }
        Start-Sleep -Milliseconds 200
    }
    if (-not $account -or -not $workbench) { throw 'Packaged workbench or account dialog did not appear' }
    $accountWidth = $account.Current.BoundingRectangle.Width
    $workbenchWidth = $workbench.Current.BoundingRectangle.Width
    if ($accountWidth -gt $workbenchWidth * 0.8) { throw 'Account dialog layout regressed' }
    $root = [IO.Path]::GetDirectoryName($Executable)
    $modules = @($client.Modules | ForEach-Object { $_.FileName })
    foreach ($module in $modules) {
        if ($module -match '^D:\\(QT4\.9\.0|Opencv|lib)\\' -or ($module -match '^D:\\QTcoding\\SmartMeet\\' -and -not $module.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase))) {
            throw 'Client loaded a development runtime outside the package'
        }
        if ([IO.Path]::GetFileName($module) -match '^(VCRUNTIME140.*|MSVCP140.*|CONCRT140)\.dll$' -and -not $module.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Client used a machine-installed CRT instead of the packaged runtime'
        }
    }
    [PackageTestWindow]::PostMessage([IntPtr]$account.Current.NativeWindowHandle, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 300
    [PackageTestWindow]::PostMessage([IntPtr]$workbench.Current.NativeWindowHandle, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $client.WaitForExit(10000)) { throw 'Packaged client did not exit normally' }
    if ($client.ExitCode -ne 0) { throw "Packaged client failed during shutdown: $($client.ExitCode)" }
    @{workbench=$true; compact_account=$true; account_width=$accountWidth; workbench_width=$workbenchWidth; no_developer_dlls=$true; app_local_crt=$true; normal_exit=$true; loaded_modules=$modules} | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $WorkDirectory 'ui.json') -Encoding UTF8
    Write-Output 'Packaged workbench startup and shutdown passed'
} finally {
    if (-not $client.HasExited) { $client.Kill(); $client.WaitForExit() }
    $client.Dispose()
}
