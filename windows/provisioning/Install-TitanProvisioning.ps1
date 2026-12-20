# Run elevated ONCE on CLEAN SOURCE before image capture. Windows PowerShell 5.1.
#Requires -RunAsAdministrator
$ErrorActionPreference='Stop'
$root=Join-Path $env:ProgramData 'TitanNetClone'
New-Item -ItemType Directory -Force -Path $root | Out-Null
$src=Join-Path $PSScriptRoot 'Apply-TitanIdentity.ps1'
if(!(Test-Path -LiteralPath $src)){throw "Missing $src"}
$dst=Join-Path $root 'Apply-TitanIdentity.ps1'
Copy-Item -LiteralPath $src -Destination $dst -Force
icacls $root /inheritance:r /grant:r '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' | Out-Null
$action=New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -Argument ('-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "{0}"' -f $dst)
$trigger=New-ScheduledTaskTrigger -AtStartup
$principal=New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$settings=New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Minutes 10) -StartWhenAvailable -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName 'TitanNetClone-ApplyIdentity' -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
Write-Host 'TITAN_PROVISIONING_AGENT_INSTALLED'
Write-Host 'Image capture must be performed AFTER installing this task.'
Get-ScheduledTask -TaskName 'TitanNetClone-ApplyIdentity' | Select-Object TaskName,State
