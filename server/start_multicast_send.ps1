param(
  [Parameter(Mandatory=$true)][string]$Image,
  [string]$Group = "239.0.0.1",
  [int]$Port = 9000,
  [int]$Chunk = 1536,
  [int]$Ttl = 16,
  [string]$Iface = "",
  [int]$SleepMs = 0
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = Get-Command py -ErrorAction SilentlyContinue
if (-not $py) {
  throw "Python launcher 'py' not found. Install Python 3.x."
}

$args = @(
  "$scriptDir\multicast_send.py",
  $Image,
  '--group', $Group,
  '--port', "$Port",
  '--chunk', "$Chunk",
  '--ttl', "$Ttl",
  '--sleep-ms', "$SleepMs"
)
if ($Iface -ne "") {
  $args += @('--iface', $Iface)
}

& py -3 @args
