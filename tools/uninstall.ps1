<#
  Removes what install.ps1 added. Run it elevated from the package directory:

    powershell -ExecutionPolicy Bypass -File .\uninstall.ps1 -DisableTestSigning
#>
param(
    [string]$Package = $PSScriptRoot,
    [switch]$DisableTestSigning # leave it out if you use other test-signed drivers
)
$ErrorActionPreference = 'Stop'

$me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'STOP: Open PowerShell with "Run as administrator" and start this script again.' -ForegroundColor Red
    exit 1
}

$failed = $false
$infs = @(Get-ChildItem C:\Windows\INF\oem*.inf | Where-Object { Select-String -Path $_ -Pattern '^\s*CatalogFile\s*=\s*mt7921u\.cat' -Quiet })
foreach ($inf in $infs) {
    pnputil /delete-driver $inf.Name /uninstall
    if ($LASTEXITCODE -notin 0, 3010) { $failed = $true }
}
if (-not $infs) { Write-Host 'No mt7921u package is installed.' }

$cer = Join-Path $Package 'mt7921u.cer'
if (Test-Path $cer) {
    $thumbprint = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $cer).Thumbprint
    foreach ($store in 'Root', 'TrustedPublisher') {
        if (Test-Path "Cert:\LocalMachine\$store\$thumbprint") {
            certutil -delstore $store $thumbprint | Out-Null
            if ($LASTEXITCODE) { $failed = $true } else { Write-Host "Test certificate removed from $store." }
        }
    }
} else {
    Write-Host "mt7921u.cer is not in $Package, so the test certificate stays. Remove it with certlm.msc." -ForegroundColor Yellow
    $failed = $true
}

# Only if Driver Verifier watches nothing else
$mm = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management'
if ("$($mm.VerifyDrivers)".Trim() -eq 'mt7921u.sys') {
    verifier /reset | Out-Null
    Write-Host 'Driver Verifier turned off.'
}
if ($DisableTestSigning) {
    bcdedit /set testsigning off
    if ($LASTEXITCODE) { $failed = $true }
}

if ($failed) {
    Write-Host 'Not everything could be removed, see above.' -ForegroundColor Red
    exit 1
}
Write-Host 'Done. Restart Windows. You can turn Secure Boot on again if test signing is off.' -ForegroundColor Green
