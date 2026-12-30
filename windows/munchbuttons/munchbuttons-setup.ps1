# Installs or removes munchbuttons, the volume keys. Run in an administrator PowerShell, in the folder with the driver files:
#   powershell -ExecutionPolicy Bypass -File munchbuttons-setup.ps1 install
#   powershell -ExecutionPolicy Bypass -File munchbuttons-setup.ps1 remove
param([Parameter(Mandatory)][ValidateSet('install', 'remove')][string]$Action)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'root-driver.ps1')

$name = 'munchbuttons'
$hardwareId = 'Root\MunchButtons'
$systemClass = '4D36E97D-E325-11CE-BFC1-08002BE10318'

Assert-Administrator
if ($Action -eq 'remove') {
    Remove-RootDriver $name $hardwareId
} else {
    Assert-Files $PSScriptRoot "$name.inf", "$name.sys", "$name.cat", "$name-test.cer"
    Install-RootDriver $name $hardwareId $systemClass $PSScriptRoot
}
