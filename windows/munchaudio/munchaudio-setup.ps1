# Installs or removes munchaudio, the built-in speakers. Needs the phone's own adsp.mdt and adsp.b00... in a folder
# "adsp" next to this file. Run in an administrator PowerShell, in the folder with the driver files:
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 install
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 remove
# "install" also updates a driver that is already there; it does not need the folder "adsp" then.
# If a start ended in a crash, the driver does not try again by itself. This allows another try:
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 retry
# Records five seconds with the bottom microphone into C:\Windows\Temp\munch-mic-test.wav and shows the log:
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 mictest
param([Parameter(Mandatory)][ValidateSet('install', 'remove', 'retry', 'mictest')][string]$Action)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'root-driver.ps1')

$name = 'munchaudio'
$hardwareId = 'Root\MunchAudio'
$mediaClass = '4D36E96C-E325-11CE-BFC1-08002BE10318'
$firmware = Join-Path $env:SystemRoot 'System32\drivers\munch-audio'
$serviceKey = "HKLM:\SYSTEM\CurrentControlSet\Services\$name"

# Stores a value for the driver and restarts it.
function Restart-Sound([string]$ValueName, [int]$Value) {
    if (@(Get-RootDevice $hardwareId).Count -eq 0) { throw "$name is not installed. Nothing was changed." }
    Set-ItemProperty $serviceKey -Name $ValueName -Value $Value -Type DWord
    foreach ($device in @(Get-RootDevice $hardwareId)) { Invoke-PnpUtil /restart-device $device.PNPDeviceID }
    Get-RootDevice $hardwareId | Format-List Name, Status, ConfigManagerErrorCode
}

Assert-Administrator
switch ($Action) {
    'install' {
        Assert-Files $PSScriptRoot "$name.inf", "$name.sys", "$name.cat", "$name-test.cer"
        # An update can do without the folder "adsp".
        if (-not (Test-Path (Join-Path $firmware 'adsp.mdt')) -or (Test-Path (Join-Path $PSScriptRoot 'adsp'))) {
            Assert-Files $PSScriptRoot 'adsp\adsp.mdt'
            New-Item -ItemType Directory -Force $firmware | Out-Null
            Copy-Item (Join-Path $PSScriptRoot 'adsp\adsp.*') $firmware
        }
        Write-VolumeCache -DriveLetter $env:SystemDrive[0]
        Install-RootDriver $name $hardwareId $mediaClass $PSScriptRoot
    }
    'remove' {
        Remove-RootDriver $name $hardwareId
        if (Test-Path $firmware) { Remove-Item $firmware -Recurse }
    }
    'retry' { Restart-Sound StartPending 0 }
    'mictest' {
        Write-Host 'Recording 5 seconds with the bottom microphone. Speak now, until the log appears.'
        Restart-Sound MicTest 1
        # The driver takes the value back when it starts the test.
        if ((Get-ItemProperty $serviceKey).MicTest -ne 0) {
            Set-ItemProperty $serviceKey -Name MicTest -Value 0 -Type DWord
            throw 'Nothing was recorded: the sound device is in use. Close everything that plays sound and try again.'
        }
        Get-Content (Join-Path $env:SystemRoot 'Temp\munch-audio-driver.log') -Tail 90
        Write-Host 'The recording is C:\Windows\Temp\munch-mic-test.wav. It stays on this phone; delete it when you like.'
    }
}
