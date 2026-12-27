<#
  Installs a test-signed mt7921u package on a test PC. Run it from the package directory, elevated:

    powershell -ExecutionPolicy Bypass -File .\install.ps1 -EnableTestSigning
    (restart Windows)
    powershell -ExecutionPolicy Bypass -File .\install.ps1 -Verifier

  It adds the test certificate of this package to the machine's trusted certificates. Use a spare PC or
  a virtual machine, and run uninstall.ps1 when you are done.
#>
param(
    [string]$Package = $PSScriptRoot,
    [switch]$EnableTestSigning, # turn on test signing if it is off; a restart is needed afterwards
    [switch]$Verifier           # check the driver with Driver Verifier from the next restart on
)
$ErrorActionPreference = 'Stop'

function Stop-Install([string]$Message) {
    Write-Host "STOP: $Message" -ForegroundColor Red
    exit 1
}

$me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Stop-Install 'Open PowerShell with "Run as administrator" and start this script again.'
}
foreach ($f in 'mt7921u.inf', 'mt7921u.sys', 'mt7921u.cat', 'mt7921u.cer') {
    if (-not (Test-Path (Join-Path $Package $f))) { Stop-Install "$f is missing in $Package." }
}
if ([Environment]::OSVersion.Version.Build -lt 22000) { Stop-Install 'This driver needs Windows 11.' }

# The package is built for one processor type
$machine = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').PROCESSOR_ARCHITECTURE
$bytes = [IO.File]::ReadAllBytes((Join-Path $Package 'mt7921u.sys'))
$pe = [BitConverter]::ToUInt16($bytes, [BitConverter]::ToInt32($bytes, 0x3c) + 4)
$built = switch ($pe) { 0xAA64 { 'ARM64' } 0x8664 { 'AMD64' } default { 'unknown' } }
if ($built -ne $machine) { Stop-Install "This package is for $built, but this PC is $machine." }

$secureBoot = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State' -ErrorAction SilentlyContinue).UEFISecureBootEnabled
if ($secureBoot -eq 1) {
    Stop-Install 'Secure Boot is on. Turn it off in the firmware settings (UEFI). If the drive is encrypted, keep the BitLocker recovery key at hand first.'
}

$active = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control').SystemStartOptions -match 'TESTSIGNING'
if (-not $active) {
    if (-not $EnableTestSigning) {
        Stop-Install 'Test signing is not active. Run this script with -EnableTestSigning, then restart Windows.'
    }
    bcdedit /set testsigning on
    if ($LASTEXITCODE) { Stop-Install 'bcdedit failed.' }
    Write-Host 'Test signing is set. Restart Windows and run this script again.' -ForegroundColor Yellow
    exit 0
}

foreach ($store in 'Root', 'TrustedPublisher') {
    certutil -f -addstore $store (Join-Path $Package 'mt7921u.cer') | Out-Null
    if ($LASTEXITCODE) { Stop-Install "certutil cannot write to the store $store." }
}
Write-Host 'Test certificate added.'

pnputil /add-driver (Join-Path $Package 'mt7921u.inf') /install
$result = $LASTEXITCODE
# 259: no adapter needed the driver (none plugged in, or it has this version). 3010: restart needed.
if ($result -notin 0, 259, 3010) {
    Stop-Install "pnputil failed with $result. Details are at the end of C:\Windows\INF\setupapi.dev.log."
}

if ($Verifier) {
    verifier /standard /driver mt7921u.sys | Out-Null
    Write-Host 'Driver Verifier watches mt7921u.sys from the next restart on. A mistake in the driver then stops Windows with a blue screen, on purpose.'
}
if ($result -eq 3010 -or $Verifier) { Write-Host 'Restart Windows now.' -ForegroundColor Yellow }
Write-Host 'Driver installed. Before you plug in the adapter, start collect-logs.ps1.' -ForegroundColor Green
