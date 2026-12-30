# Functions for the setup scripts of drivers whose device does not come from the firmware (Root\...).

function Assert-Administrator {
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'This needs an administrator window. Nothing was changed.'
    }
}

function Assert-Files([string]$Folder, [string[]]$Files) {
    foreach ($file in $Files) {
        if (-not (Test-Path (Join-Path $Folder $file))) { throw "$file is missing. Nothing was changed." }
    }
}

function Get-RootDevice([string]$HardwareId) {
    Get-CimInstance Win32_PnPEntity | Where-Object { $_.HardwareID -contains $HardwareId }
}

function Invoke-PnpUtil {
    pnputil @args
    # 3010 and 1641: it worked, a restart is needed.
    if ($LASTEXITCODE -notin 0, 3010, 1641) { throw "pnputil $args failed with code $LASTEXITCODE." }
}

$rootDriverSource = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class MunchRootDriver {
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

    // For a device that exists.
    public static bool Update(string hardwareId, string inf) {
        bool restart;
        Check(UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, inf, ForceInstall, out restart), "update the driver");
        return restart;
    }

    public static bool Install(string hardwareId, string deviceClass, string inf) {
        Guid cls = new Guid(deviceClass);
        DevInfo data = new DevInfo();
        data.Size = Marshal.SizeOf(typeof(DevInfo));
        IntPtr set = SetupDiCreateDeviceInfoList(ref cls, IntPtr.Zero);
        Check(set != new IntPtr(-1), "create the device list");
        try {
            Check(SetupDiCreateDeviceInfoW(set, hardwareId.Substring(hardwareId.IndexOf('\\') + 1), ref cls, null, IntPtr.Zero, GenerateId, ref data), "create the device");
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

# Installs the driver, or replaces the one that is there.  Folder holds $Name.inf, $Name.sys, $Name.cat and $Name-test.cer.
function Install-RootDriver([string]$Name, [string]$HardwareId, [string]$DeviceClass, [string]$Folder) {
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate (Join-Path $Folder "$Name-test.cer") -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
    Add-Type -TypeDefinition $rootDriverSource
    $inf = Join-Path $Folder "$Name.inf"
    if (@(Get-RootDevice $HardwareId).Count -gt 0) {
        $restart = [MunchRootDriver]::Update($HardwareId, $inf)
    } else {
        $restart = [MunchRootDriver]::Install($HardwareId, $DeviceClass, $inf)
    }
    Get-RootDevice $HardwareId | Format-List Name, Status, ConfigManagerErrorCode
    if ($restart) { Write-Host 'Restart Windows to finish.' }
    Write-Host 'Done. An error code of 0 means the driver is running.'
}

function Remove-RootDriver([string]$Name, [string]$HardwareId) {
    foreach ($device in @(Get-RootDevice $HardwareId)) {
        Invoke-PnpUtil /remove-device $device.PNPDeviceID
    }
    foreach ($driver in @(Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like "*\$Name.inf" })) {
        Invoke-PnpUtil /delete-driver $driver.Driver /uninstall
    }
    foreach ($store in 'Root', 'TrustedPublisher') {
        Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Subject -eq "CN=$Name test" | Remove-Item
    }
    Write-Host 'Removed. Restart Windows to finish.'
}
