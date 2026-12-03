param(
    [string]$DeviceName = 'WF-1000XM6',
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public static class Bth
{
    [StructLayout(LayoutKind.Sequential)]
    public struct SYSTEMTIME {
        public ushort wYear; public ushort wMonth; public ushort wDayOfWeek; public ushort wDay;
        public ushort wHour; public ushort wMinute; public ushort wSecond; public ushort wMilliseconds;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct BLUETOOTH_DEVICE_INFO {
        public uint dwSize;
        public ulong Address;
        public uint ulClassofDevice;
        [MarshalAs(UnmanagedType.Bool)] public bool fConnected;
        [MarshalAs(UnmanagedType.Bool)] public bool fRemembered;
        [MarshalAs(UnmanagedType.Bool)] public bool fAuthenticated;
        public SYSTEMTIME stLastSeen;
        public SYSTEMTIME stLastUsed;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 248)] public string szName;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BLUETOOTH_DEVICE_SEARCH_PARAMS {
        public uint dwSize;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnAuthenticated;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnRemembered;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnUnknown;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnConnected;
        [MarshalAs(UnmanagedType.Bool)] public bool fIssueInquiry;
        public byte cTimeoutMultiplier;
        public IntPtr hRadio;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BLUETOOTH_FIND_RADIO_PARAMS {
        public uint dwSize;
    }

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern IntPtr BluetoothFindFirstRadio(ref BLUETOOTH_FIND_RADIO_PARAMS pbtfrp, out IntPtr phRadio);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern IntPtr BluetoothFindFirstDevice(ref BLUETOOTH_DEVICE_SEARCH_PARAMS pbtsp, ref BLUETOOTH_DEVICE_INFO pbtdi);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern bool BluetoothFindNextDevice(IntPtr hFind, ref BLUETOOTH_DEVICE_INFO pbtdi);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern bool BluetoothFindDeviceClose(IntPtr hFind);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern bool BluetoothFindRadioClose(IntPtr hFind);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern uint BluetoothGetDeviceInfo(IntPtr hRadio, ref BLUETOOTH_DEVICE_INFO pbtdi);

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern uint BluetoothSetServiceState(IntPtr hRadio, ref BLUETOOTH_DEVICE_INFO pbtdi, ref Guid pGuidService, uint dwServiceFlags);
}
"@

$A2DP_GUID = [Guid]'0000110B-0000-1000-8000-00805F9B34FB'
$SERVICE_ENABLE = [uint32]0x00000001

$rfind = New-Object Bth+BLUETOOTH_FIND_RADIO_PARAMS
$rfind.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'Bth+BLUETOOTH_FIND_RADIO_PARAMS')
$hRadio = [IntPtr]::Zero
$hRadioFind = [Bth]::BluetoothFindFirstRadio([ref]$rfind, [ref]$hRadio)
if ($hRadioFind -eq [IntPtr]::Zero -or $hRadio -eq [IntPtr]::Zero) {
    Write-Output 'ERROR: Bluetooth adapter not found (Bluetooth may be turned off).'
    exit 1
}

try {
    $sp = New-Object Bth+BLUETOOTH_DEVICE_SEARCH_PARAMS
    $sp.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'Bth+BLUETOOTH_DEVICE_SEARCH_PARAMS')
    $sp.fReturnAuthenticated = $true
    $sp.fReturnRemembered = $true
    $sp.fReturnUnknown = $false
    $sp.fReturnConnected = $true
    $sp.fIssueInquiry = $false
    $sp.cTimeoutMultiplier = 1
    $sp.hRadio = $hRadio

    $di = New-Object Bth+BLUETOOTH_DEVICE_INFO
    $di.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'Bth+BLUETOOTH_DEVICE_INFO')
    $di.szName = ''

    $hFind = [Bth]::BluetoothFindFirstDevice([ref]$sp, [ref]$di)
    if ($hFind -eq [IntPtr]::Zero) {
        Write-Output 'ERROR: Failed to enumerate paired Bluetooth devices.'
        exit 1
    }

    $target = $null
    try {
        do {
            if ($di.szName -and $di.szName -ieq $DeviceName) {
                $target = $di
                break
            }
        } while ([Bth]::BluetoothFindNextDevice($hFind, [ref]$di))
    } finally {
        [Bth]::BluetoothFindDeviceClose($hFind) | Out-Null
    }

    if (-not $target) {
        Write-Output ("ERROR: Paired device not found: " + $DeviceName)
        exit 1
    }

    $addr = ('{0:X12}' -f $target.Address)
    if ($target.fConnected) {
        Write-Output ("Already connected: " + $DeviceName + " (" + $addr + ")")
        return
    }

    if ($DryRun) {
        Write-Output ("DryRun: would enable A2DP to connect " + $DeviceName + " (" + $addr + ")")
        Write-Output ("debug: dwSize=" + $target.dwSize + " structSize=" + [System.Runtime.InteropServices.Marshal]::SizeOf([type]'Bth+BLUETOOTH_DEVICE_INFO'))
        return
    }

    $rcInfo = [Bth]::BluetoothGetDeviceInfo($hRadio, [ref]$target)
    if ($rcInfo -ne 0) {
        Write-Output ("WARN: BluetoothGetDeviceInfo returned " + $rcInfo + ", using enumerated info")
    }

    $null = [Bth]::BluetoothSetServiceState($hRadio, [ref]$target, [ref]$A2DP_GUID, [uint32]0)
    $rc = [Bth]::BluetoothSetServiceState($hRadio, [ref]$target, [ref]$A2DP_GUID, [uint32]1)
    if ($rc -eq 0) {
        Start-Sleep -Seconds 2
        $null = [Bth]::BluetoothGetDeviceInfo($hRadio, [ref]$target)
        if ($target.fConnected) {
            Write-Output ("Connected: " + $DeviceName + " (" + $addr + ")")
        } else {
            Write-Output ("Connection requested: " + $DeviceName + " (" + $addr + "). If it is on, it should connect within a few seconds.")
        }
    } else {
        Write-Output ("FAILED: " + $DeviceName + " (" + $addr + "), error " + $rc + " (0x" + ('{0:X}' -f $rc) + ")")
        if ($rc -eq 5) { Write-Output 'HINT: error 5 = Access denied. Run this shortcut as administrator once.' }
        exit 2
    }
} finally {
    [Bth]::BluetoothFindRadioClose($hRadioFind) | Out-Null
}
