#requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

# Restore only the existing VMware services and VMnet8 DHCP lease. Preserve
# VMnet configuration, physical NICs, firewall rules and all virtual machines.
foreach ($serviceName in @('VMnetDHCP', 'VMware NAT Service')) {
    Set-Service -Name $serviceName -StartupType Automatic
    Start-Service -Name $serviceName
}
$adapterName = 'VMware Network Adapter VMnet8'
$adapter = Get-NetAdapter -Name $adapterName -ErrorAction Stop
if ($adapter.Status -ne 'Up') {
    throw 'VMnet8 is not connected. Open VMware and check its virtual network adapter.'
}
$address = Get-NetIPAddress -InterfaceAlias $adapterName -AddressFamily IPv4 -ErrorAction SilentlyContinue |
    Where-Object { $_.IPAddress -notlike '169.254.*' }
if (-not $address) {
    & ipconfig.exe /renew $adapterName
    if ($LASTEXITCODE -ne 0) { throw 'VMnet8 address renewal failed; check VMware Virtual Network Editor.' }
}
Get-Service -Name 'VMnetDHCP', 'VMware NAT Service' |
    Select-Object Name, Status, StartType | Format-Table -AutoSize
Get-NetIPAddress -InterfaceAlias $adapterName -AddressFamily IPv4 |
    Select-Object InterfaceAlias, IPAddress | Format-Table -AutoSize
Write-Output 'VMware services enabled for automatic startup. Keep Ubuntu running.'
