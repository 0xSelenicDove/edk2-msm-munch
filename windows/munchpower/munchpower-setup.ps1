# Installs or removes munchpower. Run in an administrator PowerShell, in the folder with the driver files:
#   powershell -ExecutionPolicy Bypass -File munchpower-setup.ps1 install
#   powershell -ExecutionPolicy Bypass -File munchpower-setup.ps1 remove
param([Parameter(Mandatory)][ValidateSet('install', 'remove')][string]$Action)

$ErrorActionPreference = 'Stop'
$hardwareId = 'Root\MunchPower'
$certSubject = 'CN=munchpower test'

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'This needs an administrator window. Nothing was changed.'
}

function Get-MunchPowerDevice {
    Get-CimInstance Win32_PnPEntity | Where-Object { $_.HardwareID -contains $hardwareId }
}

function Invoke-PnpUtil {
    pnputil @args
    # 3010 and 1641: it worked, a restart is needed.
    if ($LASTEXITCODE -notin 0, 3010, 1641) { throw "pnputil $args failed with code $LASTEXITCODE." }
}

function Remove-MunchPower {
    foreach ($device in @(Get-MunchPowerDevice)) {
        Invoke-PnpUtil /remove-device $device.PNPDeviceID
    }
    foreach ($driver in @(Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like '*\munchpower.inf' })) {
        Invoke-PnpUtil /delete-driver $driver.Driver /uninstall
    }
    foreach ($store in 'Root', 'TrustedPublisher') {
        Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Subject -eq $certSubject | Remove-Item
    }
    Write-Host 'Removed. Restart Windows to finish.'
}

$source = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class MunchPowerSetup {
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
        Guid system = new Guid("4D36E97D-E325-11CE-BFC1-08002BE10318");
        DevInfo data = new DevInfo();
        data.Size = Marshal.SizeOf(typeof(DevInfo));
        IntPtr set = SetupDiCreateDeviceInfoList(ref system, IntPtr.Zero);
        Check(set != new IntPtr(-1), "create the device list");
        try {
            Check(SetupDiCreateDeviceInfoW(set, "MunchPower", ref system, null, IntPtr.Zero, GenerateId, ref data), "create the device");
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
    Remove-MunchPower
    exit 0
}

if (@(Get-MunchPowerDevice).Count -gt 0) {
    throw 'munchpower is already installed. Run this with "remove" first and restart Windows.'
}
foreach ($file in 'munchpower.inf', 'munchpower.sys', 'munchpower.cat', 'munchpower-test.cer') {
    if (-not (Test-Path (Join-Path $PSScriptRoot $file))) { throw "$file is missing. Nothing was changed." }
}
foreach ($store in 'Root', 'TrustedPublisher') {
    Import-Certificate (Join-Path $PSScriptRoot 'munchpower-test.cer') -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
}
Add-Type -TypeDefinition $source
$restart = [MunchPowerSetup]::Install($hardwareId, (Join-Path $PSScriptRoot 'munchpower.inf'))
Get-MunchPowerDevice | Format-List Name, Status, ConfigManagerErrorCode
if ($restart) { Write-Host 'Restart Windows to finish.' }
Write-Host 'Done. An error code of 0 means the driver is running.'
