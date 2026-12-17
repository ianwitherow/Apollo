<#
.SYNOPSIS
  Install a staged build of the fork over an existing Apollo install, keeping a backup.

.DESCRIPTION
  Run `scripts/build-fork.sh stage` first (from MSYS2 UCRT64). Then, from an elevated PowerShell:
    scripts\install-fork.ps1
  It refuses while a stream is running (pass -Force to override), backs up the current install
  (config included) to <BackupRoot>\Apollo-<timestamp>, stops ApolloService, copies the staged
  files, starts the service again and runs `apollo doctor`.

  The drivers folder and config are never touched. assets\ is mirrored, so files that came from an
  older build are removed. To roll back: stop ApolloService, copy the backup folder over the
  install, start ApolloService.
#>
[CmdletBinding()]
param(
  [string]$Stage = (Join-Path $PSScriptRoot '..\stage'),
  [string]$Target = 'C:\Program Files\Apollo',
  [string]$BackupRoot = 'D:\Backup',
  [string]$Service = 'ApolloService',
  [switch]$Force
)
$ErrorActionPreference = 'Stop'
$Stage = (Resolve-Path $Stage).Path

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Run this from an elevated PowerShell.'
}
foreach ($f in 'sunshine.exe', 'apollo.exe', 'tools\sunshinesvc.exe', 'assets\web\index.html', 'assets\shaders') {
  if (-not (Test-Path (Join-Path $Stage $f))) { throw "Stage is incomplete, missing $f. Run: scripts/build-fork.sh stage" }
}
if (-not (Test-Path (Join-Path $Target 'config'))) { throw "$Target doesn't look like an Apollo install (no config folder)." }

# A running stream holds the video/audio/control UDP ports (base port + 9..11).
$streaming = Get-NetUDPEndpoint -LocalPort 47998, 47999, 48000 -ErrorAction SilentlyContinue |
  Where-Object { (Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue).Path -like "$Target\*" }
if ($streaming -and -not $Force) { throw 'Someone is streaming right now. Try again later, or pass -Force.' }

$backup = Join-Path $BackupRoot ('Apollo-' + (Get-Date -Format 'yyyy-MM-dd-HHmm'))
Write-Host "Backing up $Target to $backup"
robocopy $Target $backup /E /COPY:DAT /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Backup failed (robocopy $LASTEXITCODE)." }

Write-Host "Stopping $Service"
Stop-Service $Service
$deadline = (Get-Date).AddSeconds(30)
while ((Get-Process sunshine -ErrorAction SilentlyContinue | Where-Object Path -like "$Target\*") -and (Get-Date) -lt $deadline) {
  Start-Sleep -Milliseconds 500
}
if (Get-Process sunshine -ErrorAction SilentlyContinue | Where-Object Path -like "$Target\*") {
  Start-Service $Service
  throw 'Apollo did not exit within 30 s; nothing was changed. The service was started again.'
}

try {
  Write-Host 'Copying the new build'
  Copy-Item (Join-Path $Stage '*.exe'), (Join-Path $Stage '*.dll') $Target -Force
  Copy-Item (Join-Path $Stage 'tools\*') (Join-Path $Target 'tools') -Force
  Copy-Item (Join-Path $Stage 'scripts\*') (Join-Path $Target 'scripts') -Recurse -Force
  robocopy (Join-Path $Stage 'assets') (Join-Path $Target 'assets') /MIR /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
  if ($LASTEXITCODE -ge 8) { throw "Copying assets failed (robocopy $LASTEXITCODE)." }
} catch {
  Write-Warning "Install failed: $_. Restoring the backup."
  robocopy $backup $Target /E /COPY:DAT /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
  Start-Service $Service
  throw
}

Write-Host "Starting $Service"
Start-Service $Service
Start-Sleep -Seconds 8
& (Join-Path $Target 'apollo.exe') doctor
Write-Host ''
Write-Host "Installed. Backup of the previous version: $backup"
