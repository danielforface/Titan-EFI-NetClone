# Titan NetClone fixed first-boot Windows hostname agent. SYSTEM only.
# No arbitrary network commands. Reads strict 28-byte firmware job.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=Join-Path $env:ProgramData 'TitanNetClone'
New-Item -ItemType Directory -Force -Path $root | Out-Null
$log=Join-Path $root 'Provisioning.log'
function Write-Log([string]$message) {
  Add-Content -LiteralPath $log -Encoding UTF8 -Value ("{0:u} {1}" -f (Get-Date),$message)
}
$interop=@'
using System;
using System.Runtime.InteropServices;
public static class TitanFirmwareV1 {
 const uint TOKEN_ADJUST_PRIVILEGES=0x20, TOKEN_QUERY=0x08, SE_PRIVILEGE_ENABLED=2;
 const string Vendor="{E0FA8D33-7B2A-4A9F-9E63-ED213A6A5F16}";
 const string Variable="TitanNetCloneJob";
 [StructLayout(LayoutKind.Sequential)] struct LUID {public uint Low;public int High;}
 [StructLayout(LayoutKind.Sequential)] struct TP {public uint Count;public LUID Luid;public uint Attributes;}
 [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool CloseHandle(IntPtr handle);
 [DllImport("advapi32.dll",SetLastError=true)]
 static extern bool OpenProcessToken(IntPtr process,uint access,out IntPtr token);
 [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
 static extern bool LookupPrivilegeValueW(string machine,string name,out LUID luid);
 [DllImport("advapi32.dll",SetLastError=true)]
 static extern bool AdjustTokenPrivileges(IntPtr token,bool disable,ref TP next,uint len,IntPtr old,IntPtr returned);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,EntryPoint="GetFirmwareEnvironmentVariableExW",SetLastError=true)]
 static extern uint ReadVariable(string name,string guid,byte[] value,uint size,out uint attributes);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,EntryPoint="SetFirmwareEnvironmentVariableExW",SetLastError=true)]
 static extern bool WriteVariable(string name,string guid,IntPtr data,uint size,uint attributes);
 static void Privilege() {
   IntPtr token;
   if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_ADJUST_PRIVILEGES,out token))
     throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
   try {
     LUID luid;
     if(!LookupPrivilegeValueW(null,"SeSystemEnvironmentPrivilege",out luid))
       throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
     TP tp=new TP{Count=1,Luid=luid,Attributes=SE_PRIVILEGE_ENABLED};
     if(!AdjustTokenPrivileges(token,false,ref tp,0,IntPtr.Zero,IntPtr.Zero))
       throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
     if(Marshal.GetLastWin32Error()==1300)
       throw new UnauthorizedAccessException("SeSystemEnvironmentPrivilege unavailable");
   } finally {CloseHandle(token);}
 }
 public static byte[] GetJob() {
   Privilege();
   byte[] b=new byte[128]; uint attributes;
   uint len=ReadVariable(Variable,Vendor,b,(uint)b.Length,out attributes);
   if(len==0) {
     int err=Marshal.GetLastWin32Error();
     if(err==2 || err==203) return null;
     throw new System.ComponentModel.Win32Exception(err,"Cannot read Titan UEFI job");
   }
   Array.Resize(ref b,(int)len);return b;
 }
 public static void ClearJob() {
   Privilege();
   if(!WriteVariable(Variable,Vendor,IntPtr.Zero,0,0)) {
     int err=Marshal.GetLastWin32Error();
     if(err!=2 && err!=203)
       throw new System.ComponentModel.Win32Exception(err,"Cannot clear Titan job");
   }
 }
 public static uint Be32(byte[] b,int i) {
   return ((uint)b[i]<<24)|((uint)b[i+1]<<16)|((uint)b[i+2]<<8)|b[i+3];
 }
 public static uint Crc32(byte[] b,int n) {
   uint c=0xFFFFFFFFu;
   for(int i=0;i<n;i++) {
     c^=b[i];for(int j=0;j<8;j++) c=(c>>1)^((c&1u)!=0u?0xEDB88320u:0u);
   }
   return c^0xFFFFFFFFu;
 }
}
'@
try {
 Add-Type -TypeDefinition $interop -ErrorAction Stop
 $job=[TitanFirmwareV1]::GetJob()
 if($null -eq $job){Write-Log 'NO_JOB';return}
 if($job.Length -ne 28 -or [TitanFirmwareV1]::Be32($job,0) -ne 0x4E434E4D -or
    [TitanFirmwareV1]::Be32($job,4) -ne 1 -or
    [TitanFirmwareV1]::Be32($job,24) -ne [TitanFirmwareV1]::Crc32($job,24)){
    throw 'Invalid length/version/magic/CRC'
 }
 $end=[Array]::IndexOf($job,[byte]0,8,16)
 if($end -lt 9 -or $end -gt 23){throw 'Invalid hostname length'}
 $name=[Text.Encoding]::ASCII.GetString($job,8,$end-8)
 for($i=$end;$i -lt 24;$i++){if($job[$i] -ne 0){throw 'Invalid name padding'}}
 if($name -cnotmatch '^(?=.{1,15}$)(?=.*[A-Z])[A-Z0-9](?:[A-Z0-9-]*[A-Z0-9])?$'){
   throw 'Hostname violates policy'
 }
 $machine=Get-CimInstance Win32_ComputerSystem
 if($machine.PartOfDomain){throw 'DOMAIN_JOINED: refusing unattended rename'}
 if($env:COMPUTERNAME -ieq $name){
   [TitanFirmwareV1]::ClearJob()
   Write-Log ("APPLIED_AND_CLEARED name={0}" -f $name)
   return
 }
 Write-Log ("RENAME_REQUEST old={0} new={1}" -f $env:COMPUTERNAME,$name)
 Rename-Computer -NewName $name -Force -ErrorAction Stop
 Write-Log ("RENAME_QUEUED name={0}, restarting" -f $name)
 Restart-Computer -Force -ErrorAction Stop
} catch {
 Write-Log ("ERROR: {0}" -f $_.Exception.Message)
 throw
}
