/* Deep read-only boot forensics for TITAN EFI.
 * Compare this report between SOURCE and one cloned TARGET. A matching file
 * digest proves only that file's identity, not that the whole disk was cloned.
 * GreenGuard's vendor-private structures and BCD hive internals are NOT
 * parsed or repaired here.
 */
#include <Uefi.h>
#include <Guid/Gpt.h>
#include <Guid/GlobalVariable.h>
#include <Guid/FileInfo.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include "NetCloneBootForensics.h"
#include "NetCloneBootForensicsContract.h"
#include "NetCloneBootAuditContract.h"
#include "NetCloneImageManifest.h"

#pragma pack(push,1)
typedef struct {
 UINT64 Signature;
 UINT32 Revision;
 UINT32 HeaderSize;
 UINT32 HeaderCrc32;
 UINT32 Reserved;
 UINT64 MyLba;
 UINT64 AlternateLba;
 UINT64 FirstUsableLba;
 UINT64 LastUsableLba;
 EFI_GUID DiskGuid;
 UINT64 EntryLba;
 UINT32 EntryCount;
 UINT32 EntrySize;
 UINT32 EntryCrc32;
} NC_F_GPT;
#pragma pack(pop)

STATIC UINTN NcFAlign(EFI_BLOCK_IO_PROTOCOL *Disk)
{
 UINTN A=Disk->Media->IoAlign;
 if(A<EFI_PAGE_SIZE) A=EFI_PAGE_SIZE;
 if(A>65536u || (A&(A-1u))!=0u) return 0u;
 return A;
}
STATIC VOID *NcFAlloc(UINTN Size,UINTN Align)
{
 return AllocateAlignedPages(EFI_SIZE_TO_PAGES(Size),Align);
}
STATIC VOID NcFFree(VOID *Ptr,UINTN Size)
{
 if(Ptr!=NULL) FreeAlignedPages(Ptr,EFI_SIZE_TO_PAGES(Size));
}
STATIC EFI_STATUS NcFRead(EFI_BLOCK_IO_PROTOCOL *Disk,UINT64 Lba,
                         UINTN Bytes,VOID *Buf)
{
 UINTN BlockBytes=Disk->Media->BlockSize;
 if(BlockBytes==0u || Bytes==0u || Bytes%BlockBytes!=0u ||
    !NcForensicsRegionValid(Disk->Media->LastBlock+1ull,
                          Lba,Bytes/BlockBytes))
   return EFI_INVALID_PARAMETER;
 return Disk->ReadBlocks(Disk,Disk->Media->MediaId,Lba,Bytes,Buf);
}
STATIC EFI_STATUS NcFHeader(EFI_BLOCK_IO_PROTOCOL *Disk,UINT64 Lba,
                 UINTN Align,NC_F_GPT *Out)
{
 UINTN Bs=Disk->Media->BlockSize;
 EFI_STATUS St;
 UINT8 *B=NcFAlloc(Bs,Align);
 UINT32 Original;
 if(B==NULL) return EFI_OUT_OF_RESOURCES;
 St=NcFRead(Disk,Lba,Bs,B);
 if(!EFI_ERROR(St))
 {
   NC_F_GPT *H=(NC_F_GPT *)(VOID *)B;
   if(Bs<sizeof(*H) ||
      H->Signature!=SIGNATURE_64('E','F','I',' ','P','A','R','T') ||
      H->MyLba!=Lba ||
      H->HeaderSize<sizeof(*H) || H->HeaderSize>Bs ||
      H->AlternateLba>Disk->Media->LastBlock ||
      H->FirstUsableLba>H->LastUsableLba ||
      H->LastUsableLba>Disk->Media->LastBlock ||
      !NcBootAuditTableGeometry(Disk->Media->LastBlock,H->EntryLba,
              H->EntryCount,H->EntrySize,(UINT32)Bs))
        St=EFI_COMPROMISED_DATA;
   else
   {
     Original=H->HeaderCrc32;
     H->HeaderCrc32=0u;
     if(NcBootAuditCrc32(B,H->HeaderSize)!=Original) St=EFI_CRC_ERROR;
     else CopyMem(Out,H,sizeof(*Out));
   }
 }
 NcFFree(B,Bs);
 return St;
}
STATIC EFI_STATUS NcFRegionHash(EFI_BLOCK_IO_PROTOCOL *Disk,UINT64 Lba,
                  UINT64 Blocks,UINT8 Digest[NC_SHA256_BYTES])
{
 EFI_STATUS St=EFI_SUCCESS;
 NC_SHA256_CONTEXT Ctx;
 UINTN Bs=Disk->Media->BlockSize, Align=NcFAlign(Disk);
 UINTN StepBytes;
 UINT8 *Data;
 if(Align==0u || Bs>65536u || (NC_FORENSICS_CHUNK%Bs)!=0u ||
    !NcForensicsRegionValid(Disk->Media->LastBlock+1ull,Lba,Blocks))
   return EFI_INVALID_PARAMETER;
 Data=NcFAlloc(NC_FORENSICS_CHUNK,Align);
 if(Data==NULL) return EFI_OUT_OF_RESOURCES;
 StepBytes=NC_FORENSICS_CHUNK;
 NcSha256Init(&Ctx);
 while(Blocks>0ull)
 {
   UINT64 ThisBlocks=Blocks;
   if(ThisBlocks>(UINT64)(StepBytes/Bs))
      ThisBlocks=(UINT64)(StepBytes/Bs);
   St=NcFRead(Disk,Lba,(UINTN)ThisBlocks*Bs,Data);
   if(EFI_ERROR(St)) break;
   NcSha256Update(&Ctx,Data,(UINTN)ThisBlocks*Bs);
   Lba+=ThisBlocks;
   Blocks-=ThisBlocks;
 }
 if(!EFI_ERROR(St)) NcSha256Final(&Ctx,Digest);
 NcFFree(Data,NC_FORENSICS_CHUNK);
 return St;
}
STATIC VOID NcFGptMetadata(EFI_BLOCK_IO_PROTOCOL *Disk,
              NC_BOOT_FORENSIC_REPORT *Out,UINTN Align)
{
 NC_F_GPT A,B;
 EFI_STATUS St;
 UINT64 Bytes;
 UINTN Allocation;
 UINT8 *Table;
 UINT32 I;
 St=NcFHeader(Disk,1ull,Align,&A);
 if(!EFI_ERROR(St))
 {
   Out->PrimaryHeaderValid=TRUE;
   Out->PrimaryAlternateLba=A.AlternateLba;
   Out->PrimaryTableLba=A.EntryLba;
   Out->PrimaryTableCrc=A.EntryCrc32;
   Out->PrimaryEntryCount=A.EntryCount;
   Out->PrimaryEntrySize=A.EntrySize;
   Bytes=(UINT64)A.EntryCount*A.EntrySize;
   Allocation=(UINTN)(((Bytes+Disk->Media->BlockSize-1u)/
                       Disk->Media->BlockSize)*Disk->Media->BlockSize);
   Table=NcFAlloc(Allocation,Align);
   if(Table!=NULL)
   {
     St=NcFRead(Disk,A.EntryLba,Allocation,Table);
     if(!EFI_ERROR(St) &&
        NcBootAuditCrc32(Table,(UINTN)Bytes)==A.EntryCrc32)
     {
       for(I=0u;I<A.EntryCount;I++)
       {
         EFI_PARTITION_ENTRY E;
         CopyMem(&E,Table+(UINTN)I*A.EntrySize,sizeof(E));
         if(CompareGuid(&E.PartitionTypeGUID,&gEfiPartTypeUnusedGuid))
           continue;
         if(Out->PartCount<NC_FORENSIC_PARTITION_SLOTS)
         {
           NC_FORENSIC_PART *P=&Out->Parts[Out->PartCount++];
           CopyMem(&P->TypeGuid,&E.PartitionTypeGUID,sizeof(EFI_GUID));
           CopyMem(&P->UniqueGuid,&E.UniquePartitionGUID,sizeof(EFI_GUID));
           P->FirstLba=E.StartingLBA;
           P->LastLba=E.EndingLBA;
           P->Attributes=E.Attributes;
         }
         else Out->PartsTruncated=TRUE;
       }
     }
     NcFFree(Table,Allocation);
   }
 }
 St=NcFHeader(Disk,Disk->Media->LastBlock,Align,&B);
 if(!EFI_ERROR(St))
 {
   Out->BackupHeaderValid=TRUE;
   Out->BackupAlternateLba=B.AlternateLba;
   Out->BackupTableLba=B.EntryLba;
   Out->BackupTableCrc=B.EntryCrc32;
   Out->BackupEntryCount=B.EntryCount;
   Out->BackupEntrySize=B.EntrySize;
 }
}

STATIC VOID NcFPartitionSampleHashes(EFI_BLOCK_IO_PROTOCOL *Disk,
                                 NC_BOOT_FORENSIC_REPORT *Report)
{
 UINTN I;
 UINT64 WindowBlocks=NC_FORENSICS_WINDOW/Disk->Media->BlockSize;
 for(I=0u;I<Report->PartCount;I++)
 {
   NC_FORENSIC_PART *P=&Report->Parts[I];
   EFI_STATUS St;
   UINT64 Count;
   if(P->FirstLba>P->LastLba ||
      P->LastLba>Disk->Media->LastBlock ||
      WindowBlocks==0ull) continue;
   Count=P->LastLba-P->FirstLba+1ull;
   if(Count>WindowBlocks) Count=WindowBlocks;
   St=NcFRegionHash(Disk,P->FirstLba,Count,P->HeadSha256);
   if(!EFI_ERROR(St)) P->HeadHasSha256=TRUE;
   St=NcFRegionHash(Disk,P->LastLba-Count+1ull,Count,P->TailSha256);
   if(!EFI_ERROR(St)) P->TailHasSha256=TRUE;
 }
}
STATIC BOOLEAN NcFDiskPrefix(EFI_HANDLE DiskHandle,EFI_HANDLE PartHandle)
{
 EFI_DEVICE_PATH_PROTOCOL *DiskDp=DevicePathFromHandle(DiskHandle);
 EFI_DEVICE_PATH_PROTOCOL *PartDp=DevicePathFromHandle(PartHandle);
 UINTN A,B;
 if(DiskDp==NULL || PartDp==NULL) return FALSE;
 A=GetDevicePathSize(DiskDp);
 B=GetDevicePathSize(PartDp);
 if(A<=sizeof(EFI_DEVICE_PATH_PROTOCOL) || B<=A) return FALSE;
 return (BOOLEAN)(CompareMem(DiskDp,PartDp,
                   A-sizeof(EFI_DEVICE_PATH_PROTOCOL))==0);
}
STATIC EFI_STATUS NcFHashFile(EFI_FILE_PROTOCOL *Root,
               CONST CHAR16 *Name,NC_FORENSIC_FILE *Out)
{
 EFI_FILE_PROTOCOL *File=NULL;
 EFI_STATUS St;
 UINT8 *Buffer=NULL;
 UINT8 InfoBuffer[1024];
 UINTN InfoBytes=sizeof(InfoBuffer);
 UINT64 FileBytes,Remaining;
 NC_SHA256_CONTEXT Ctx;
 ZeroMem(Out,sizeof(*Out));
 St=Root->Open(Root,&File,(CHAR16 *)Name,EFI_FILE_MODE_READ,0);
 if(EFI_ERROR(St) || File==NULL)
 { Out->Status=St; return St; }
 Out->Seen=TRUE;
 St=File->GetInfo(File,&gEfiFileInfoGuid,&InfoBytes,InfoBuffer);
 if(EFI_ERROR(St) || InfoBytes<OFFSET_OF(EFI_FILE_INFO,FileName))
   goto Done;
 FileBytes=((EFI_FILE_INFO *)(VOID *)InfoBuffer)->FileSize;
 Out->Size=FileBytes;
 if(((EFI_FILE_INFO *)(VOID *)InfoBuffer)->Attribute&EFI_FILE_DIRECTORY)
 { St=EFI_UNSUPPORTED; goto Done; }
 if(!NcForensicsFileSizeAllowed(FileBytes))
 { St=EFI_BAD_BUFFER_SIZE; goto Done; }
 Buffer=AllocatePool(NC_FORENSICS_CHUNK);
 if(Buffer==NULL) { St=EFI_OUT_OF_RESOURCES; goto Done; }
 NcSha256Init(&Ctx);
 Remaining=FileBytes;
 while(Remaining>0ull)
 {
   UINTN Size=(Remaining>NC_FORENSICS_CHUNK)?
               NC_FORENSICS_CHUNK:(UINTN)Remaining;
   UINTN Got=Size;
   St=File->Read(File,&Got,Buffer);
   if(EFI_ERROR(St) || Got!=Size)
   { St=EFI_COMPROMISED_DATA; goto Done; }
   NcSha256Update(&Ctx,Buffer,Got);
   Remaining-=Got;
 }
 NcSha256Final(&Ctx,Out->Sha256);
 Out->HasSha256=TRUE;
 St=EFI_SUCCESS;
Done:
 if(Buffer!=NULL) FreePool(Buffer);
 if(File!=NULL) (VOID)File->Close(File);
 Out->Status=St;
 return St;
}
STATIC VOID NcFEnumerateEfiDirs(EFI_FILE_PROTOCOL *Root,
                       NC_BOOT_FORENSIC_REPORT *Report)
{
 EFI_STATUS St;
 EFI_FILE_PROTOCOL *Dir=NULL;
 UINTN Reads=0u;
 St=Root->Open(Root,&Dir,L"\\EFI",EFI_FILE_MODE_READ,0);
 if(EFI_ERROR(St) || Dir==NULL) return;
 while(Reads++<128u)
 {
   UINT8 Data[1024];
   EFI_FILE_INFO *Info=(EFI_FILE_INFO *)(VOID *)Data;
   UINTN Bytes=sizeof(Data),MaxChars,I;
   St=Dir->Read(Dir,&Bytes,Data);
   if(EFI_ERROR(St) || Bytes==0u) break;
   if(Bytes<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16) ||
      (Info->Attribute&EFI_FILE_DIRECTORY)==0ull) continue;
   MaxChars=(Bytes-OFFSET_OF(EFI_FILE_INFO,FileName))/sizeof(CHAR16);
   for(I=0u;I<MaxChars && I<32u && Info->FileName[I]!=L'\0';I++) {}
   if(I==0u || I>=32u || I==MaxChars) continue;
   if((I==1u && Info->FileName[0]==L'.') ||
      (I==2u && Info->FileName[0]==L'.' && Info->FileName[1]==L'.'))
      continue;
   if(Report->VendorDirCount<NC_FORENSIC_VENDOR_DIR_SLOTS)
   {
     CHAR16 *Dst=Report->VendorDirs[Report->VendorDirCount++];
     CopyMem(Dst,Info->FileName,I*sizeof(CHAR16));
     Dst[I]=L'\0';
   }
   else Report->VendorDirsTruncated=TRUE;
 }
 (VOID)Dir->Close(Dir);
}
STATIC VOID NcFEspFileEvidence(EFI_HANDLE DiskHandle,
                       NC_BOOT_FORENSIC_REPORT *Report)
{
 EFI_HANDLE *Handles=NULL;
 UINTN Count=0u,I;
 EFI_STATUS St=gBS->LocateHandleBuffer(ByProtocol,
                 &gEfiSimpleFileSystemProtocolGuid,NULL,&Count,&Handles);
 if(EFI_ERROR(St)) return;
 for(I=0u;I<Count;I++)
 {
   EFI_PARTITION_INFO_PROTOCOL *Part=NULL;
   EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs=NULL;
   EFI_FILE_PROTOCOL *Root=NULL;
   if(!NcFDiskPrefix(DiskHandle,Handles[I])) continue;
   if(EFI_ERROR(gBS->HandleProtocol(Handles[I],
           &gEfiPartitionInfoProtocolGuid,(VOID **)&Part)) ||
       Part==NULL || Part->Type!=PARTITION_TYPE_GPT ||
       !CompareGuid(&Part->Info.Gpt.PartitionTypeGUID,&gEfiPartTypeSystemPartGuid))
     continue;
   Report->EspFound=TRUE;
   if(EFI_ERROR(gBS->HandleProtocol(Handles[I],
           &gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs)) ||
       Fs==NULL || EFI_ERROR(Fs->OpenVolume(Fs,&Root)) || Root==NULL)
     continue;
   Report->EspMounted=TRUE;
   NcFHashFile(Root,L"\\EFI\\Microsoft\\Boot\\BCD",
                  &Report->Files[NC_FORENSIC_FILE_BCD]);
   NcFHashFile(Root,L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                  &Report->Files[NC_FORENSIC_FILE_BOOTMGFW]);
   NcFHashFile(Root,L"\\EFI\\Boot\\bootx64.efi",
                  &Report->Files[NC_FORENSIC_FILE_FALLBACK]);
   NcFEnumerateEfiDirs(Root,Report);
   (VOID)Root->Close(Root);
   break;
 }
 if(Handles!=NULL) FreePool(Handles);
}
STATIC VOID NcFBootVariables(NC_BOOT_FORENSIC_REPORT *R)
{
 UINT16 Order[256];
 UINTN Bytes=sizeof(Order),I;
 EFI_STATUS St=gRT->GetVariable(L"BootOrder",
           &gEfiGlobalVariableGuid,NULL,&Bytes,Order);
 if(EFI_ERROR(St) || Bytes%2u!=0u) return;
 R->BootOrderReadable=TRUE;
 if(Bytes/2u>NC_FORENSIC_BOOT_SLOTS)
   R->BootTruncated=TRUE;
 R->BootCount=(Bytes/2u<NC_FORENSIC_BOOT_SLOTS)?
           Bytes/2u:NC_FORENSIC_BOOT_SLOTS;
 for(I=0u;I<R->BootCount;I++)
 {
   CHAR16 Name[12];
   UINT8 *Data=AllocatePool(8192u);
   UINTN Size=8192u;
   NC_SHA256_CONTEXT Ctx;
   NC_FORENSIC_BOOT_OPTION *O=&R->Boot[I];
   O->Number=Order[I];
   if(Data==NULL) continue;
   UnicodeSPrint(Name,sizeof(Name),L"Boot%04x",(UINT32)Order[I]);
   St=gRT->GetVariable(Name,&gEfiGlobalVariableGuid,NULL,&Size,Data);
   if(!EFI_ERROR(St))
   {
     O->Present=TRUE;
     O->Bytes=Size;
     NcSha256Init(&Ctx);
     NcSha256Update(&Ctx,Data,Size);
     NcSha256Final(&Ctx,O->Sha256);
   }
   FreePool(Data);
 }
}
EFI_STATUS NcBootForensicsReadOnly(
    EFI_HANDLE DiskHandle,EFI_BLOCK_IO_PROTOCOL *Disk,
    NC_BOOT_FORENSIC_REPORT *Out)
{
 UINT64 Blocks;
 UINTN A,I;
 EFI_STATUS St;
 if(DiskHandle==NULL || Disk==NULL || Disk->Media==NULL || Out==NULL)
   return EFI_INVALID_PARAMETER;
 ZeroMem(Out,sizeof(*Out));
 /* An unchecked file is UNKNOWN/NOT_FOUND, never report Success. */
 for(I=0u;I<NC_FORENSIC_FILE_SLOTS;I++)
   Out->Files[I].Status=EFI_NOT_FOUND;
 Out->BlockBytes=Disk->Media->BlockSize;
 Out->LastBlock=Disk->Media->LastBlock;
 A=NcFAlign(Disk);
 if(!Disk->Media->MediaPresent || Disk->Media->LogicalPartition ||
    A==0u || Out->BlockBytes<512u || Out->BlockBytes>65536u ||
    (NC_FORENSICS_WINDOW%Out->BlockBytes)!=0u ||
    Disk->Media->LastBlock==~(UINT64)0)
 {
   Out->Status=EFI_UNSUPPORTED;
   return Out->Status;
 }
 Blocks=NC_FORENSICS_WINDOW/Out->BlockBytes;
 if(Disk->Media->LastBlock+1ull<Blocks*2ull)
 { Out->Status=EFI_UNSUPPORTED; return Out->Status; }
 St=NcFRegionHash(Disk,0ull,Blocks,Out->HeadSha256);
 if(!EFI_ERROR(St)) Out->HeadHasSha256=TRUE;
 else { Out->Status=St; return St; }
 St=NcFRegionHash(Disk,(Disk->Media->LastBlock+1ull)-Blocks,
                   Blocks,Out->TailSha256);
 if(!EFI_ERROR(St)) Out->TailHasSha256=TRUE;
 else { Out->Status=St; return St; }
 NcFGptMetadata(Disk,Out,A);
 NcFPartitionSampleHashes(Disk,Out);
 NcFEspFileEvidence(DiskHandle,Out);
 NcFBootVariables(Out);
 Out->Status=EFI_SUCCESS;
 return EFI_SUCCESS;
}


#define NC_FORENSIC_RANGE_BYTES (4ull * 1024ull * 1024ull * 1024ull)
#define NC_FORENSIC_FULL_SCAN_BUFFER (1024u * 1024u)
/* The operator explicitly requested a complete read of physical bytes.
 * This does not interpret GreenGuard's snapshot chains or prove Windows can
 * boot; it proves a bitwise comparison of source/target at observation time
 * only when the capacity AND complete SHA match independently.
 */
EFI_STATUS NcBootForensicsFullDiskHashReadOnly(
    EFI_BLOCK_IO_PROTOCOL *Disk,
    UINT8 Digest[32],
    NC_FORENSIC_HASH_PROGRESS Progress,
    VOID *Context)
{
  EFI_STATUS St=EFI_INVALID_PARAMETER;
  NC_SHA256_CONTEXT All,Range;
  UINT64 TotalBlocks,TotalBytes,Lba,Remaining,RangeBytes,RangeStartLba;
  UINTN Bs,A;
  UINT32 OriginalMediaId;
  UINT8 *Buffer;
  if(Disk==NULL || Disk->Media==NULL || Digest==NULL)
    return EFI_INVALID_PARAMETER;
  if(!Disk->Media->MediaPresent || Disk->Media->LogicalPartition ||
     Disk->Media->LastBlock==~(UINT64)0)
    return EFI_UNSUPPORTED;
  Bs=Disk->Media->BlockSize;
  A=NcFAlign(Disk);
  if(A==0u || Bs<512u || Bs>65536u ||
     (Bs&(Bs-1u))!=0u || NC_FORENSIC_FULL_SCAN_BUFFER%Bs!=0u)
    return EFI_UNSUPPORTED;
  TotalBlocks=Disk->Media->LastBlock+1ull;
  if(TotalBlocks==0ull || TotalBlocks>NC_SHA256_MAX_INPUT_BYTES/Bs)
    return EFI_BAD_BUFFER_SIZE;
  TotalBytes=TotalBlocks*Bs;
  OriginalMediaId=Disk->Media->MediaId;
  Buffer=NcFAlloc(NC_FORENSIC_FULL_SCAN_BUFFER,A);
  if(Buffer==NULL) return EFI_OUT_OF_RESOURCES;
  NcSha256Init(&All);
  NcSha256Init(&Range);
  RangeBytes=0ull;
  RangeStartLba=0ull;
  Lba=0ull;
  Remaining=TotalBlocks;
  if(Progress!=NULL) Progress(0ull,TotalBytes,0ull,0ull,NULL,Context);
  St=EFI_SUCCESS;
  while(Remaining!=0ull)
  {
    UINT64 Chunk=Remaining;
    UINTN NumBytes;
    UINT64 RangeAvailable=(NC_FORENSIC_RANGE_BYTES-RangeBytes)/Bs;
    if(Chunk>NC_FORENSIC_FULL_SCAN_BUFFER/Bs)
      Chunk=NC_FORENSIC_FULL_SCAN_BUFFER/Bs;
    if(Chunk>RangeAvailable) Chunk=RangeAvailable;
    if(Chunk==0ull) { St=EFI_COMPROMISED_DATA; break; }
    NumBytes=(UINTN)(Chunk*Bs);
    if(!Disk->Media->MediaPresent ||
       Disk->Media->MediaId!=OriginalMediaId ||
       Disk->Media->LastBlock+1ull!=TotalBlocks)
    { St=EFI_MEDIA_CHANGED; break; }
    St=Disk->ReadBlocks(Disk,OriginalMediaId,Lba,NumBytes,Buffer);
    if(EFI_ERROR(St)) break;
    NcSha256Update(&All,Buffer,NumBytes);
    NcSha256Update(&Range,Buffer,NumBytes);
    Lba+=Chunk;
    Remaining-=Chunk;
    RangeBytes+=NumBytes;
    if(RangeBytes==NC_FORENSIC_RANGE_BYTES || Remaining==0ull)
    {
      UINT8 PartDigest[32];
      NcSha256Final(&Range,PartDigest);
      if(Progress!=NULL)
        Progress(Lba*Bs,TotalBytes,RangeStartLba,RangeBytes,
                 PartDigest,Context);
      NcSha256Init(&Range);
      RangeStartLba=Lba;
      RangeBytes=0ull;
    }
    /* ESC cancels only this diagnostic, not any cloning operation. */
    if((Lba*Bs)%(64ull*1024ull*1024ull)==0ull &&
       gST!=NULL && gST->ConIn!=NULL)
    {
      EFI_INPUT_KEY K;
      if(!EFI_ERROR(gST->ConIn->ReadKeyStroke(gST->ConIn,&K)) &&
         K.ScanCode==SCAN_ESC)
      { St=EFI_ABORTED; break; }
    }
  }
  if(!EFI_ERROR(St))
  {
    if(!Disk->Media->MediaPresent || Disk->Media->MediaId!=OriginalMediaId ||
       Disk->Media->LastBlock+1ull!=TotalBlocks)
      St=EFI_MEDIA_CHANGED;
    else
      NcSha256Final(&All,Digest);
  }
  NcFFree(Buffer,NC_FORENSIC_FULL_SCAN_BUFFER);
  return St;
}
