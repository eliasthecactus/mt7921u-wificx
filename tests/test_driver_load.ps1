<#
  Loads the packaged driver on a real Windows, without an adapter. Only for a disposable machine where
  test signing is active, such as a GitHub runner: a mistake in the driver stops Windows.

  A simulated device has the hardware ID of an adapter but no USB behind it. Windows therefore loads the
  driver, registers it with NetAdapterCx and WiFiCx and starts it; the first USB access then has to fail
  cleanly. Unloading under Driver Verifier would find memory that the driver did not free.
#>
param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference = 'Stop'
$Package = (Resolve-Path $Package).Path

function Assert([bool]$Condition, [string]$What) {
    if (-not $Condition) { throw "FAILED: $What" }
    "ok: $What"
}

powershell -NoProfile -ExecutionPolicy Bypass -File "$Package\install.ps1"
Assert ($LASTEXITCODE -eq 0) 'install.ps1'
$store = @(Get-ChildItem C:\Windows\System32\DriverStore\FileRepository -Directory -Filter 'mt7921u.inf_*')
$names = @((Get-ChildItem $store.FullName).Name)
Assert (@($names -like 'WIFI_*.bin').Count -eq 4 -and $names -contains 'mt7921u.sys') 'driver and firmware are in the driver store'

# Special pool, forced IRQL checks, pool tracking, I/O, deadlock, security and miscellaneous checks
verifier /volatile /flags 0x93B /adddriver mt7921u.sys
"verifier: $LASTEXITCODE"

Add-Type @'
using System; using System.ComponentModel; using System.Runtime.InteropServices; using System.Text;
public static class Dev {
  [StructLayout(LayoutKind.Sequential)] struct D { public int cb; public Guid g; public int inst; public IntPtr r; }
  const string S = "setupapi.dll";
  [DllImport(S, SetLastError=true)] static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid g, IntPtr h);
  [DllImport(S, SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiCreateDeviceInfoW(IntPtr s, string n, ref Guid g, string d, IntPtr h, int f, ref D i);
  [DllImport(S, SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr s, ref D i, int p, byte[] b, int l);
  [DllImport(S, SetLastError=true)] static extern bool SetupDiCallClassInstaller(int f, IntPtr s, ref D i);
  [DllImport("newdev.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr h, string id, string inf, int f, out bool reboot);
  static void C(bool ok, string w) { int e = Marshal.GetLastWin32Error(); if (!ok) throw new Exception(w + ": 0x" + e.ToString("X8") + " " + new Win32Exception(e).Message); }
  public static void Create(string id) {
    Guid g = new Guid("4d36e972-e325-11ce-bfc1-08002be10318"); D i = new D(); i.cb = Marshal.SizeOf(typeof(D));
    IntPtr s = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero); byte[] b = Encoding.Unicode.GetBytes(id + "\0\0");
    C(SetupDiCreateDeviceInfoW(s, "MT7921UTEST", ref g, null, IntPtr.Zero, 1, ref i), "create device");
    C(SetupDiSetDeviceRegistryPropertyW(s, ref i, 1, b, b.Length), "set hardware ID");
    C(SetupDiCallClassInstaller(0x19, s, ref i), "register device");
  }
  public static void Install(string id, string inf) { bool r; C(UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, id, inf, 1, out r), "install driver"); }
}
'@

$id = 'USB\VID_0E8D&PID_7961'
$etl = Join-Path $env:TEMP 'mt7921u-load.etl'
. "$Package\collect-logs.ps1" -DefineOnly
Start-DriverTrace $etl
[Dev]::Create($id)
[Dev]::Install($id, "$Package\mt7921u.inf")
Start-Sleep 3

$device = @(Get-PnpDevice -InstanceId 'ROOT\MT7921UTEST\*')
$problem = (Get-PnpDeviceProperty -InstanceId $device[0].InstanceId -KeyName DEVPKEY_Device_ProblemCode).Data
$status = (Get-PnpDeviceProperty -InstanceId $device[0].InstanceId -KeyName DEVPKEY_Device_ProblemStatus).Data
"device $($device[0].InstanceId): problem $problem, status 0x$('{0:X8}' -f $status)"
foreach ($d in $device) { pnputil /remove-device $d.InstanceId }
Start-Sleep 2
Stop-DriverTrace
$lines = @(Read-DriverTrace $etl)
$lines

Assert ($device.Count -eq 1 -and $problem -eq 10) 'the driver was loaded and could not start without USB (Code 10)'
Assert ([bool]($lines -match 'Cannot start the adapter')) 'it got as far as the first USB access, and said so'
sc.exe query mt7921u | Select-String STATE
Assert ((Get-CimInstance Win32_SystemDriver -Filter "Name='mt7921u'").State -ne 'Running') 'the driver was unloaded'

powershell -NoProfile -ExecutionPolicy Bypass -File "$Package\uninstall.ps1"
Assert ($LASTEXITCODE -eq 0) 'uninstall.ps1'
$thumbprint = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 "$Package\mt7921u.cer").Thumbprint
$left = @(Get-ChildItem Cert:\LocalMachine\Root, Cert:\LocalMachine\TrustedPublisher | Where-Object Thumbprint -eq $thumbprint)
$left += @(Get-ChildItem C:\Windows\System32\DriverStore\FileRepository -Directory -Filter 'mt7921u.inf_*')
Assert ($left.Count -eq 0) 'nothing is left behind'
