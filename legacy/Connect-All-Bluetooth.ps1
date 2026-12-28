param(
    [switch]$DryRun,
    [int]$WaitSeconds = 4
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public static class BthAll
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

    [DllImport("bthprops.cpl", SetLastError = true)]
    public static extern uint BluetoothEnumerateInstalledServices(IntPtr hRadio, ref BLUETOOTH_DEVICE_INFO pbtdi, ref uint pcServiceInout, [MarshalAs(UnmanagedType.LPArray)] Guid[] pGuidServices);
}
"@

$A2DP_GUID = [Guid]'0000110B-0000-1000-8000-00805F9B34FB'
$SERVICE_ENABLE = [uint32]0x00000001
$SERVICE_DISABLE = [uint32]0x00000000
$ERROR_MORE_DATA = [uint32]234

function Find-Radio {
    $rf = New-Object BthAll+BLUETOOTH_FIND_RADIO_PARAMS
    $rf.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'BthAll+BLUETOOTH_FIND_RADIO_PARAMS')
    $hRadio = [IntPtr]::Zero
    $hFind = [BthAll]::BluetoothFindFirstRadio([ref]$rf, [ref]$hRadio)
    if ($hFind -eq [IntPtr]::Zero -or $hRadio -eq [IntPtr]::Zero) {
        return @{ Find = [IntPtr]::Zero; Radio = [IntPtr]::Zero }
    }
    return @{ Find = $hFind; Radio = $hRadio }
}

function Get-PairedDevices([IntPtr]$hRadio) {
    $list = New-Object System.Collections.ArrayList
    $sp = New-Object BthAll+BLUETOOTH_DEVICE_SEARCH_PARAMS
    $sp.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'BthAll+BLUETOOTH_DEVICE_SEARCH_PARAMS')
    $sp.fReturnAuthenticated = $true
    $sp.fReturnRemembered = $true
    $sp.fReturnUnknown = $false
    $sp.fReturnConnected = $true
    $sp.fIssueInquiry = $false
    $sp.cTimeoutMultiplier = 1
    $sp.hRadio = $hRadio

    $di = New-Object BthAll+BLUETOOTH_DEVICE_INFO
    $di.dwSize = [uint32][System.Runtime.InteropServices.Marshal]::SizeOf([type]'BthAll+BLUETOOTH_DEVICE_INFO')
    $di.szName = ''

    $hFind = [BthAll]::BluetoothFindFirstDevice([ref]$sp, [ref]$di)
    if ($hFind -eq [IntPtr]::Zero) {
        return $list
    }
    try {
        do {
            $copy = $di
            [void]$list.Add([pscustomobject]@{
                Name = $copy.szName
                Address = ('{0:X12}' -f $copy.Address)
                Connected = $copy.fConnected
                Info = $copy
            })
        } while ([BthAll]::BluetoothFindNextDevice($hFind, [ref]$di))
    } finally {
        [BthAll]::BluetoothFindDeviceClose($hFind) | Out-Null
    }
    return $list
}

function Test-IsAudioDevice($entry) {
    $info = $entry.Info
    $cod = [uint32]$info.ulClassofDevice
    $major = ($cod -shr 8) -band 0x1F
    return ($major -eq 0x04)
}

$radio = Find-Radio
$hRadio = $radio.Radio
$hRadioFind = $radio.Find
if ($hRadio -eq [IntPtr]::Zero) {
    Write-Output 'ERROR: Bluetooth adapter not found (is Bluetooth turned off?).'
    exit 1
}

try {
    $devices = Get-PairedDevices $hRadio
    if ($devices.Count -eq 0) {
        Write-Output 'No paired Bluetooth devices found.'
        exit 0
    }

    Write-Output ('Paired devices: ' + $devices.Count)
    Write-Output ''

    $entries = New-Object System.Collections.ArrayList
    foreach ($dev in $devices) {
        $name = $dev.Name
        if (-not $name) { $name = '(unnamed)' }
        $addr = $dev.Address

        if ($dev.Connected) {
            Write-Output ('[already connected] ' + $name)
            [void]$entries.Add([pscustomobject]@{ Name = $name; Address = $addr; State = 'connected' })
            continue
        }

        if (-not (Test-IsAudioDevice $dev)) {
            Write-Output ('[skip: not an audio device] ' + $name)
            [void]$entries.Add([pscustomobject]@{ Name = $name; Address = $addr; State = 'skip' })
            continue
        }

        if ($DryRun) {
            Write-Output ('[dry-run: would connect] ' + $name)
            [void]$entries.Add([pscustomobject]@{ Name = $name; Address = $addr; State = 'dryrun' })
            continue
        }

        $info = $dev.Info
        $null = [BthAll]::BluetoothGetDeviceInfo($hRadio, [ref]$info)
        $null = [BthAll]::BluetoothSetServiceState($hRadio, [ref]$info, [ref]$A2DP_GUID, $SERVICE_DISABLE)
        $rc = [BthAll]::BluetoothSetServiceState($hRadio, [ref]$info, [ref]$A2DP_GUID, $SERVICE_ENABLE)
        if ($rc -eq 0) {
            Write-Output ('[requested] ' + $name)
            [void]$entries.Add([pscustomobject]@{ Name = $name; Address = $addr; State = 'requested' })
        } else {
            $msg = 'error ' + $rc + ' (0x' + ('{0:X}' -f $rc) + ')'
            if ($rc -eq 5) { $msg = $msg + ' - access denied; run as administrator once' }
            Write-Output ('[failed] ' + $name + ' : ' + $msg)
            [void]$entries.Add([pscustomobject]@{ Name = $name; Address = $addr; State = 'failed' })
        }
    }

    if (-not $DryRun) {
        Write-Output ''
        Write-Output ('Waiting ' + $WaitSeconds + ' seconds for connections...')
        Start-Sleep -Seconds $WaitSeconds

        $after = Get-PairedDevices $hRadio
        $stateByAddr = @{}
        foreach ($d in $after) { $stateByAddr[$d.Address] = $d.Connected }

        Write-Output ''
        Write-Output '==== Result ===='
        $ok = 0; $wait = 0; $skipN = 0; $fail = 0
        foreach ($e in $entries) {
            switch ($e.State) {
                'connected' {
                    Write-Output ('  connected      : ' + $e.Name)
                    $ok++
                }
                'requested' {
                    if ($stateByAddr.ContainsKey($e.Address) -and $stateByAddr[$e.Address]) {
                        Write-Output ('  connected now  : ' + $e.Name)
                        $ok++
                    } else {
                        Write-Output ('  not in range   : ' + $e.Name)
                        $wait++
                    }
                }
                'skip' {
                    Write-Output ('  not audio dev  : ' + $e.Name)
                    $skipN++
                }
                'failed' {
                    Write-Output ('  failed         : ' + $e.Name)
                    $fail++
                }
                'dryrun' {
                    Write-Output ('  dryrun         : ' + $e.Name)
                }
            }
        }
        Write-Output ''
        Write-Output ('Summary: ' + $ok + ' connected, ' + $wait + ' not in range, ' + $skipN + ' not audio, ' + $fail + ' failed')
        if ($fail -gt 0) { exit 2 }
    }
} finally {
    if ($hRadioFind -ne [IntPtr]::Zero) {
        [BthAll]::BluetoothFindRadioClose($hRadioFind) | Out-Null
    }
}
