param(
  [Parameter(Mandatory=$true)]
  [string]$IfaceIp,

  [Parameter(Mandatory=$true)]
  [string]$Netmask,

  [Parameter(Mandatory=$true)]
  [string]$Router,

  [Parameter(Mandatory=$true)]
  [string]$PoolStart,

  [Parameter(Mandatory=$true)]
  [string]$PoolEnd,

  [string]$Image = '',

  [string]$TftpRoot = (Join-Path $PSScriptRoot 'tftp-root'),

  [string]$BootFile = 'EFI/BOOT/BOOTX64.EFI'
)

$ErrorActionPreference = 'Stop'

# Create TFTP root and copy the built EFI.
New-Item -ItemType Directory -Force -Path (Join-Path $TftpRoot 'EFI\BOOT') | Out-Null

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot '..')
$efiSrc   = Join-Path $repoRoot 'NetCloneApp.efi'
$efiDst   = Join-Path $TftpRoot ($BootFile -replace '/', '\\')

if (-not (Test-Path $efiSrc)) {
  throw "NetCloneApp.efi not found at $efiSrc. Build first (build.cmd VS2019)."
}

Copy-Item -Force $efiSrc $efiDst
Write-Host "Copied EFI: $efiSrc -> $efiDst"

Write-Host "\nStarting PXE server (DHCP+TFTP). Run this as Administrator." -ForegroundColor Yellow

$argsList = @(
  (Join-Path $PSScriptRoot 'pxe_netclone_server.py'),
  '--iface-ip', $IfaceIp,
  '--netmask', $Netmask,
  '--router', $Router,
  '--pool-start', $PoolStart,
  '--pool-end', $PoolEnd,
  '--tftp-root', $TftpRoot,
  '--bootfile', $BootFile
)

if ($Image -and $Image.Trim().Length -gt 0) {
  Write-Host "PXE server will also multicast-send image: $Image" -ForegroundColor Yellow
  $argsList += @('--image', $Image)
}

py -3 @argsList
