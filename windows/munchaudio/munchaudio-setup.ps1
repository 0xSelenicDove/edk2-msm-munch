# Installs or removes munchaudio, the built-in speakers. Needs the phone's own adsp.mdt and adsp.b00... in a folder
# "adsp" next to this file. Run in an administrator PowerShell, in the folder with the driver files:
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 install
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 remove
# If a start ended in a crash, the driver does not try again by itself. This allows another try:
#   powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 retry
param([Parameter(Mandatory)][ValidateSet('install', 'remove', 'retry')][string]$Action)

$ErrorActionPreference = 'Stop'
$hardwareId = 'Root\MunchAudio'
$certSubject = 'CN=munchaudio test'
$firmware = Join-Path $env:SystemRoot 'System32\drivers\munch-audio'
$serviceKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\munchaudio'

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'This needs an administrator window. Nothing was changed.'
}

function Get-MunchAudioDevice {
    Get-CimInstance Win32_PnPEntity | Where-Object { $_.HardwareID -contains $hardwareId }
}

function Invoke-PnpUtil {
    pnputil @args
    # 3010 and 1641: it worked, a restart is needed.
    if ($LASTEXITCODE -notin 0, 3010, 1641) { throw "pnputil $args failed with code $LASTEXITCODE." }
}

function Remove-MunchAudio {
    foreach ($device in @(Get-MunchAudioDevice)) {
        Invoke-PnpUtil /remove-device $device.PNPDeviceID
    }
    foreach ($driver in @(Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like '*\munchaudio.inf' })) {
        Invoke-PnpUtil /delete-driver $driver.Driver /uninstall
    }
    foreach ($store in 'Root', 'TrustedPublisher') {
        Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Subject -eq $certSubject | Remove-Item
    }
    if (Test-Path $firmware) { Remove-Item $firmware -Recurse }
    Write-Host 'Removed. Restart Windows to finish.'
}

$source = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class MunchAudioSetup {
    [StructLayout(LayoutKind.Sequential)]
    struct DevInfo { public int Size; public Guid Class; public int Instance; public IntPtr Reserved; }

    const int GenerateId = 1, HardwareIdProperty = 1, RegisterDevice = 0x19, RemoveDevice = 5, ForceInstall = 1;

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid cls, IntPtr parent);
    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetupDiCreateDeviceInfoW(IntPtr set, string name, ref Guid cls, string description, IntPtr parent, int flags, ref DevInfo data);
    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr set, ref DevInfo data, int property, byte[] buffer, int size);
    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiCallClassInstaller(int function, IntPtr set, ref DevInfo data);
    [DllImport("setupapi.dll")]
    static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr parent, string hardwareId, string inf, int flags, out bool restart);

    static void Check(bool ok, string step) {
        if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error(), step + ": " + new Win32Exception(Marshal.GetLastWin32Error()).Message);
    }

    public static bool Install(string hardwareId, string inf) {
        Guid media = new Guid("4D36E96C-E325-11CE-BFC1-08002BE10318");
        DevInfo data = new DevInfo();
        data.Size = Marshal.SizeOf(typeof(DevInfo));
        IntPtr set = SetupDiCreateDeviceInfoList(ref media, IntPtr.Zero);
        Check(set != new IntPtr(-1), "create the device list");
        try {
            Check(SetupDiCreateDeviceInfoW(set, "MunchAudio", ref media, null, IntPtr.Zero, GenerateId, ref data), "create the device");
            byte[] ids = Encoding.Unicode.GetBytes(hardwareId + "\0\0");
            Check(SetupDiSetDeviceRegistryPropertyW(set, ref data, HardwareIdProperty, ids, ids.Length), "set the hardware ID");
            Check(SetupDiCallClassInstaller(RegisterDevice, set, ref data), "register the device");
            bool restart;
            if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, inf, ForceInstall, out restart)) {
                int error = Marshal.GetLastWin32Error();
                SetupDiCallClassInstaller(RemoveDevice, set, ref data);
                throw new Win32Exception(error, "install the driver: " + new Win32Exception(error).Message);
            }
            return restart;
        } finally {
            SetupDiDestroyDeviceInfoList(set);
        }
    }
}
'@

if ($Action -eq 'remove') {
    Remove-MunchAudio
    exit 0
}

if ($Action -eq 'retry') {
    if (@(Get-MunchAudioDevice).Count -eq 0) { throw 'munchaudio is not installed. Nothing was changed.' }
    Set-ItemProperty $serviceKey -Name StartPending -Value 0 -Type DWord
    foreach ($device in @(Get-MunchAudioDevice)) { Invoke-PnpUtil /restart-device $device.PNPDeviceID }
    Get-MunchAudioDevice | Format-List Name, Status, ConfigManagerErrorCode
    exit 0
}

if (@(Get-MunchAudioDevice).Count -gt 0) {
    throw 'munchaudio is already installed. Run this with "remove" first and restart Windows.'
}
foreach ($file in 'munchaudio.inf', 'munchaudio.sys', 'munchaudio.cat', 'munchaudio-test.cer', 'adsp\adsp.mdt') {
    if (-not (Test-Path (Join-Path $PSScriptRoot $file))) { throw "$file is missing. Nothing was changed." }
}
New-Item -ItemType Directory -Force $firmware | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'adsp\adsp.*') $firmware
Write-VolumeCache -DriveLetter $env:SystemDrive[0]
foreach ($store in 'Root', 'TrustedPublisher') {
    Import-Certificate (Join-Path $PSScriptRoot 'munchaudio-test.cer') -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
}
Add-Type -TypeDefinition $source
$restart = [MunchAudioSetup]::Install($hardwareId, (Join-Path $PSScriptRoot 'munchaudio.inf'))
Get-MunchAudioDevice | Format-List Name, Status, ConfigManagerErrorCode
if ($restart) { Write-Host 'Restart Windows to finish.' }
Write-Host 'Done. An error code of 0 means the driver is running.'
