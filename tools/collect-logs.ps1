<#
  Records what the mt7921u driver does and puts everything needed for a bug report into one ZIP file.
  Run it elevated, BEFORE you plug in the adapter:

    powershell -ExecutionPolicy Bypass -File .\collect-logs.ps1

  The result contains no network names, MAC addresses, user or computer names and no serial numbers.
  Look through it anyway before you publish it.
#>
param(
    [string]$OutDir = [Environment]::GetFolderPath('Desktop'),
    [int]$Seconds, # record for this long instead of waiting for Enter
    [switch]$DefineOnly # only load the functions (used by the test in CI)
)
$ErrorActionPreference = 'Stop'
$Provider = '{0c5442e2-1d37-485a-95e1-79c2adc0fbbd}' # also in src/wificx/trace.c
$Session = 'mt7921u'

function Start-DriverTrace([string]$Etl) {
    cmd /c "logman stop $Session -ets >nul 2>&1" # left over from an interrupted run
    logman start $Session -p $Provider 0xffffffff 0xff -o $Etl -ets | Out-Null
    if ($LASTEXITCODE) { throw "logman cannot start the recording: $LASTEXITCODE" }
}

function Stop-DriverTrace {
    logman stop $Session -ets | Out-Null
}

# One line per message: time, level, text
function Read-DriverTrace([string]$Etl) {
    $levels = @{ 2 = 'ERROR'; 3 = 'WARN '; 4 = 'info '; 5 = 'trace' }
    Get-WinEvent -Path $Etl -Oldest -ErrorAction SilentlyContinue |
        Where-Object { $_.ProviderId -eq [Guid]$Provider } |
        ForEach-Object {
            $text = $null
            $xml = [xml]$_.ToXml()
            $payload = $xml.SelectSingleNode("//*[local-name()='EventPayload']")
            if ($payload) {
                $hex = $payload.InnerText
                $raw = New-Object byte[] ($hex.Length / 2)
                for ($i = 0; $i -lt $raw.Length; $i++) { $raw[$i] = [Convert]::ToByte($hex.Substring(2 * $i, 2), 16) }
                $text = [Text.Encoding]::Unicode.GetString($raw)
            } elseif ($_.Properties.Count) {
                $text = "$($_.Properties[0].Value)"
            } else {
                $text = $_.Message
            }
            '{0:HH:mm:ss.fff}  {1}  {2}' -f $_.TimeCreated, $levels[[int]$_.Level], "$text".Trim([char]0)
        }
}

function Remove-PersonalData {
    process {
        $line = "$_" -replace '(?i)\b[0-9a-f]{2}([:-][0-9a-f]{2}){5}\b', 'xx:xx:xx:xx:xx:xx'
        $line = $line -replace '^(\s*B?SSID\s*\d*\s*:).*$', '$1 (removed)'
        foreach ($name in $env:USERNAME, $env:COMPUTERNAME) {
            if ($name) { $line = $line -replace "(?i)(?<![\w-])$([regex]::Escape($name))(?![\w-])", '(name)' }
        }
        $line
    }
}

function Get-SystemFacts {
    $cv = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    $control = 'HKLM:\SYSTEM\CurrentControlSet\Control'
    "Windows            $($cv.DisplayVersion), build $($cv.CurrentBuild).$($cv.UBR)"
    "Processor type     $((Get-ItemProperty "$control\Session Manager\Environment").PROCESSOR_ARCHITECTURE)"
    "Secure Boot        $((Get-ItemProperty "$control\SecureBoot\State" -ErrorAction SilentlyContinue).UEFISecureBootEnabled) (must be 0 or empty)"
    "Test signing       $((Get-ItemProperty $control).SystemStartOptions -match 'TESTSIGNING')"
    "Verified drivers   $((Get-ItemProperty "$control\Session Manager\Memory Management").VerifyDrivers)"
    foreach ($f in Get-ChildItem C:\Windows\System32\DriverStore\FileRepository\mt7921u.inf_*\mt7921u.sys -ErrorAction SilentlyContinue) {
        "Installed driver   $((Get-FileHash $f.FullName).Hash.Substring(0, 16)), $($f.Length) bytes, $($f.LastWriteTime.ToString('dd.MM.yyyy HH:mm'))"
    }
}

# Every USB device, because an adapter can turn out to have another chip than advertised
function Get-UsbFacts {
    foreach ($d in Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'USB\VID_*') {
        $p = @{}
        Get-PnpDeviceProperty -InputObject $d -ErrorAction SilentlyContinue | ForEach-Object { $p[$_.KeyName] = $_.Data }
        "$($d.FriendlyName)"
        "    Hardware ID     $(@($p['DEVPKEY_Device_HardwareIds'])[0])"
        "    Compatible IDs  $($p['DEVPKEY_Device_CompatibleIds'] -join ', ')"
        "    USB name        $($p['DEVPKEY_Device_BusReportedDeviceDesc'])"
        "    Class, service  $($d.Class), $($p['DEVPKEY_Device_Service'])"
        "    Driver          $($p['DEVPKEY_Device_DriverInfPath']) $($p['DEVPKEY_Device_DriverVersion'])"
        "    Problem         $([int]$p['DEVPKEY_Device_ProblemCode']), status 0x$('{0:X8}' -f [int]$p['DEVPKEY_Device_ProblemStatus'])"
    }
}

function Get-MatchingAdapter {
    Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object Service -eq 'mt7921u'
}

if ($DefineOnly) { return }

$me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'STOP: Open PowerShell with "Run as administrator" and start this script again.' -ForegroundColor Red
    exit 1
}

$began = Get-Date
$work = Join-Path $env:TEMP "mt7921u-$($began.ToString('yyyyMMdd-HHmmss'))"
New-Item -ItemType Directory $work | Out-Null
$etl = Join-Path $work 'driver.etl'

Start-DriverTrace $etl
try {
    $adapter = @(Get-MatchingAdapter)
    if ($adapter) {
        Write-Host 'The adapter is already plugged in. Restarting it, so that the start is recorded ...'
        foreach ($a in $adapter) { pnputil /restart-device $a.InstanceId | Out-Null }
    } else {
        Write-Host 'Recording. Plug in the adapter now.' -ForegroundColor Yellow
    }
    $wait = if ($Seconds) { $Seconds } else { 60 }
    for ($i = 0; $i -lt $wait -and -not (Get-MatchingAdapter); $i++) { Start-Sleep 1 }
    if (Get-MatchingAdapter) { Start-Sleep 10 } # the driver loads the firmware
    if (Get-MatchingAdapter) {
        Get-MatchingAdapter | Format-Table FriendlyName, Status, Problem -AutoSize | Out-String | Write-Host
    } else {
        Write-Host 'No device uses the mt7921u driver. The report shows which USB devices are there.' -ForegroundColor Yellow
    }
    if ($Seconds) {
        Start-Sleep $Seconds
    } else {
        Write-Host 'Now try what you want to test: look for networks, connect, open a web page.'
        Read-Host 'Press Enter when you are done or when it has failed' | Out-Null
    }
    $networks = netsh wlan show networks mode=bssid
} finally {
    Stop-DriverTrace
}

Read-DriverTrace $etl | Remove-PersonalData | Set-Content "$work\driver.txt" -Encoding UTF8
Get-SystemFacts | Remove-PersonalData | Set-Content "$work\system.txt" -Encoding UTF8
Get-UsbFacts | Remove-PersonalData | Set-Content "$work\usb.txt" -Encoding UTF8
$networks | Remove-PersonalData | Set-Content "$work\networks.txt" -Encoding UTF8
Get-NetAdapter -IncludeHidden:$false | Format-Table Name, InterfaceDescription, Status, LinkSpeed, DriverVersion -AutoSize |
    Out-String -Width 200 | Remove-PersonalData | Set-Content "$work\adapters.txt" -Encoding UTF8

# Windows' own view: installation log, events, crash dumps. Wi-Fi events only as numbers, their text names networks.
$setup = Get-Content C:\Windows\INF\setupapi.dev.log -ErrorAction SilentlyContinue
$section = New-Object Collections.Generic.List[string]
$kept = foreach ($line in $setup) {
    if ($line -like '>>>  `[*') { $section.Clear() }
    $section.Add($line)
    if ($line -like '<<<  `[Exit status*' -and ($section -match 'mt7921u')) { $section.ToArray() }
}
$kept | Select-Object -Last 1500 | Remove-PersonalData | Set-Content "$work\setupapi.txt" -Encoding UTF8
$filters = @(
    @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-PnP', 'Microsoft-Windows-WER-SystemErrorReporting', 'BugCheck' },
    @{ LogName = 'Microsoft-Windows-WLAN-AutoConfig/Operational' }
)
$events = foreach ($f in $filters) {
    $f.StartTime = $began.AddHours(-1)
    Get-WinEvent -FilterHashtable $f -ErrorAction SilentlyContinue | ForEach-Object {
        $text = if ($_.LogName -like '*WLAN*') { '' } else { $_.Message }
        '{0:dd.MM.yyyy HH:mm:ss}  {1}  {2}  {3}' -f $_.TimeCreated, $_.ProviderName, $_.Id, $text
    }
}
$events | Remove-PersonalData | Set-Content "$work\events.txt" -Encoding UTF8
Get-ChildItem C:\Windows\Minidump, C:\Windows\MEMORY.DMP -ErrorAction SilentlyContinue |
    ForEach-Object { '{0:dd.MM.yyyy HH:mm}  {1}  {2} bytes' -f $_.LastWriteTime, $_.FullName, $_.Length } |
    Set-Content "$work\crash-dumps.txt" -Encoding UTF8

Remove-Item $etl
$zip = Join-Path $OutDir "$(Split-Path $work -Leaf).zip"
Compress-Archive "$work\*" $zip -Force
Remove-Item $work -Recurse

Write-Host "Report: $zip" -ForegroundColor Green
