# Checks tools/collect-logs.ps1 on Windows without an adapter. Needs administrator rights.
$ErrorActionPreference = 'Stop'
$tools = Join-Path $PSScriptRoot '..\tools'
$tmp = Join-Path $env:TEMP 'mt7921u-tools-test'
Remove-Item $tmp -Recurse -ErrorAction SilentlyContinue
New-Item -ItemType Directory $tmp | Out-Null

function Assert([bool]$Condition, [string]$What) {
    if (-not $Condition) { throw "FAILED: $What" }
    "ok: $What"
}

# 1. Messages written the way the driver writes them come out as text again
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Etw {
    [DllImport("advapi32.dll")] public static extern uint EventRegister(ref Guid id, IntPtr cb, IntPtr ctx, out long h);
    [DllImport("advapi32.dll")] public static extern uint EventUnregister(long h);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    public static extern uint EventWriteString(long h, byte level, long keyword, string text);
}
'@
. (Join-Path $tools 'collect-logs.ps1') -DefineOnly
$source = Get-Content (Join-Path $tools '..\src\wificx\trace.c') -Raw
Assert ($source.Contains($Provider)) 'driver and script name the same provider'
$bytes = [regex]::Matches(($source -split 'Mt7921uTraceProvider =')[1].Split(';')[0], '0x([0-9a-f]+)') | ForEach-Object { $_.Groups[1].Value }
Assert ((-join $bytes) -eq ($Provider -replace '[{}-]', '')) 'the GUID in trace.c has the bytes that its comment says'

$etl = Join-Path $tmp 'test.etl'
$id = [Guid]$Provider
$handle = 0L
Start-DriverTrace $etl
Assert ([Etw]::EventRegister([ref]$id, [IntPtr]::Zero, [IntPtr]::Zero, [ref]$handle) -eq 0) 'provider registered'
[void][Etw]::EventWriteString($handle, 4, 0, 'Read the chip ID: ok')
[void][Etw]::EventWriteString($handle, 2, 0, 'Wait for power: failed, 0xC00000B5')
[void][Etw]::EventUnregister($handle)
Stop-DriverTrace
$lines = @(Read-DriverTrace $etl)
$lines
Assert ($lines.Count -eq 2) 'two messages recorded'
Assert ($lines[0] -match '^\d\d:\d\d:\d\d\.\d{3}  info   Read the chip ID: ok$') 'first message is readable'
Assert ($lines[1] -match 'ERROR  Wait for power: failed, 0xC00000B5$') 'second message is readable'

# 2. Personal data is taken out
$clean = "SSID 1 : My Home", "    BSSID 2         : a0:b1:c2:d3:e4:f5", "at $env:COMPUTERNAME by $env:USERNAME, 11-22-33-44-55-66", 'Signal : 80%' | Remove-PersonalData
$clean
Assert (-not ($clean -match "My Home|a0:b1|11-22|$([regex]::Escape($env:COMPUTERNAME))")) 'names and addresses are gone'
Assert ($clean[3] -eq 'Signal : 80%') 'other text stays'

# 3. The whole script runs and makes a report
powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'collect-logs.ps1') -OutDir $tmp -Seconds 2
Assert ($LASTEXITCODE -eq 0) 'collect-logs.ps1 ends without an error'
$zip = @(Get-ChildItem $tmp -Filter '*.zip')
Assert ($zip.Count -eq 1) 'one report written'
Expand-Archive $zip[0].FullName (Join-Path $tmp 'report')
foreach ($f in 'driver', 'system', 'usb', 'networks', 'adapters', 'setupapi', 'events', 'crash-dumps') {
    Assert (Test-Path (Join-Path $tmp "report\$f.txt")) "$f.txt is in the report"
}
Get-Content (Join-Path $tmp 'report\system.txt')
Remove-Item $tmp -Recurse
