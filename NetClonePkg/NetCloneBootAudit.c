/* TITAN Boot Integrity Audit V1 — does not modify disk or firmware NVRAM.
 * This diagnostic MUST NOT be interpreted as a post-clone repair or boot test.
 * A protection vendor's private pre-OS boot chain is intentionally unknown.
 */
#include <Uefi.h>
#include <Guid/Gpt.h>
#include <Guid/GlobalVariable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include "NetCloneBootAudit.h"
#include "NetCloneBootAuditContract.h"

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
} NC_AUDIT_GPT_HEADER;
#pragma pack(pop)

STATIC UINTN NcAuditAlignment(CONST EFI_BLOCK_IO_MEDIA *Media)
{
  UINTN A = (Media->IoAlign > EFI_PAGE_SIZE) ? Media->IoAlign : EFI_PAGE_SIZE;
  if (A > 65536u || (A & (A - 1u)) != 0u)
    return 0u;
  return A;
}
STATIC VOID *NcAuditAllocate(UINTN Bytes, UINTN Align)
{
  return AllocateAlignedPages(EFI_SIZE_TO_PAGES(Bytes), Align);
}
STATIC VOID NcAuditRelease(VOID *Data, UINTN Bytes)
{
  if (Data != NULL) FreeAlignedPages(Data, EFI_SIZE_TO_PAGES(Bytes));
}
STATIC EFI_STATUS NcAuditRead(
    EFI_BLOCK_IO_PROTOCOL *Disk, UINT64 Lba, UINTN Bytes, VOID *Data)
{
  UINTN Bs;
  if (Disk == NULL || Disk->Media == NULL || Data == NULL)
    return EFI_INVALID_PARAMETER;
  Bs = Disk->Media->BlockSize;
  if (Bs == 0u || Bytes == 0u || Bytes % Bs != 0u ||
      Lba > Disk->Media->LastBlock ||
      Bytes / Bs > Disk->Media->LastBlock - Lba + 1ull)
    return EFI_BAD_BUFFER_SIZE;
  return Disk->ReadBlocks(Disk, Disk->Media->MediaId, Lba, Bytes, Data);
}
STATIC EFI_STATUS NcAuditGetHeader(
    EFI_BLOCK_IO_PROTOCOL *Disk, UINT64 Lba,
    UINTN Alignment, NC_AUDIT_GPT_HEADER *Out)
{
  EFI_STATUS Status;
  UINT32 Stored;
  UINT32 Calculated;
  UINT8 *Buffer;
  UINTN Bs = Disk->Media->BlockSize;
  Buffer = NcAuditAllocate(Bs, Alignment);
  if (Buffer == NULL) return EFI_OUT_OF_RESOURCES;
  Status = NcAuditRead(Disk, Lba, Bs, Buffer);
  if (!EFI_ERROR(Status))
  {
    NC_AUDIT_GPT_HEADER *H = (NC_AUDIT_GPT_HEADER *)(VOID *)Buffer;
    if (Bs < sizeof(*H) ||
        H->Signature != SIGNATURE_64('E','F','I',' ','P','A','R','T') ||
        H->HeaderSize < sizeof(*H) || H->HeaderSize > Bs ||
        H->MyLba != Lba || H->AlternateLba > Disk->Media->LastBlock ||
        H->FirstUsableLba > H->LastUsableLba ||
        H->LastUsableLba > Disk->Media->LastBlock ||
        !NcBootAuditTableGeometry(Disk->Media->LastBlock,H->EntryLba,
             H->EntryCount,H->EntrySize,(UINT32)Bs))
      Status = EFI_COMPROMISED_DATA;
    else
    {
      Stored = H->HeaderCrc32;
      H->HeaderCrc32 = 0u;
      Calculated = NcBootAuditCrc32(Buffer,H->HeaderSize);
      H->HeaderCrc32 = Stored;
      if (Stored != Calculated) Status = EFI_CRC_ERROR;
      else CopyMem(Out,H,sizeof(*Out));
    }
  }
  NcAuditRelease(Buffer,Bs);
  return Status;
}
STATIC EFI_STATUS NcAuditGetEntries(
    EFI_BLOCK_IO_PROTOCOL *Disk, CONST NC_AUDIT_GPT_HEADER *Header,
    UINTN Alignment, UINT8 **Out, UINTN *AllocationBytes)
{
  UINT64 Used = (UINT64)Header->EntryCount * Header->EntrySize;
  UINTN Bs = Disk->Media->BlockSize;
  UINTN Rounded = (UINTN)(((Used + Bs - 1u) / Bs) * Bs);
  UINT8 *Buf;
  EFI_STATUS Status;
  *Out = NULL;
  *AllocationBytes = 0u;
  if (!NcBootAuditTableGeometry(Disk->Media->LastBlock,Header->EntryLba,
           Header->EntryCount,Header->EntrySize,(UINT32)Bs))
    return EFI_COMPROMISED_DATA;
  Buf = NcAuditAllocate(Rounded,Alignment);
  if (Buf == NULL) return EFI_OUT_OF_RESOURCES;
  Status = NcAuditRead(Disk,Header->EntryLba,Rounded,Buf);
  if (!EFI_ERROR(Status) &&
      NcBootAuditCrc32(Buf,(UINTN)Used) != Header->EntryCrc32)
    Status = EFI_CRC_ERROR;
  if (EFI_ERROR(Status)) NcAuditRelease(Buf,Rounded);
  else { *Out = Buf; *AllocationBytes = Rounded; }
  return Status;
}
STATIC BOOLEAN NcAuditPathHasDiskPrefix(
    EFI_HANDLE DiskHandle, EFI_HANDLE PartitionHandle)
{
  EFI_DEVICE_PATH_PROTOCOL *DiskDp = DevicePathFromHandle(DiskHandle);
  EFI_DEVICE_PATH_PROTOCOL *PartDp = DevicePathFromHandle(PartitionHandle);
  UINTN DiskLength,PartLength;
  if (DiskDp == NULL || PartDp == NULL) return FALSE;
  DiskLength = GetDevicePathSize(DiskDp);
  PartLength = GetDevicePathSize(PartDp);
  if (DiskLength <= sizeof(EFI_DEVICE_PATH_PROTOCOL) ||
      PartLength <= DiskLength)
    return FALSE;
  DiskLength -= sizeof(EFI_DEVICE_PATH_PROTOCOL);
  return (BOOLEAN)(CompareMem(DiskDp,PartDp,DiskLength) == 0);
}
STATIC BOOLEAN NcAuditExists(EFI_FILE_PROTOCOL *Root, CONST CHAR16 *Path)
{
  EFI_FILE_PROTOCOL *File = NULL;
  EFI_STATUS Status = Root->Open(Root,&File,(CHAR16 *)Path,EFI_FILE_MODE_READ,0);
  if (EFI_ERROR(Status) || File == NULL) return FALSE;
  (VOID)File->Close(File);
  return TRUE;
}
STATIC VOID NcAuditEsp(
    EFI_HANDLE DiskHandle, CONST EFI_GUID *EspGuid,
    NC_BOOT_AUDIT_REPORT *Report)
{
  EFI_HANDLE *Handles = NULL;
  UINTN Count=0u,I;
  EFI_STATUS Status = gBS->LocateHandleBuffer(
       ByProtocol,&gEfiSimpleFileSystemProtocolGuid,NULL,&Count,&Handles);
  if (EFI_ERROR(Status)) return;
  for (I=0u;I<Count;I++)
  {
    EFI_PARTITION_INFO_PROTOCOL *Part=NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs=NULL;
    EFI_FILE_PROTOCOL *Root=NULL;
    if (!NcAuditPathHasDiskPrefix(DiskHandle,Handles[I])) continue;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I],
         &gEfiPartitionInfoProtocolGuid,(VOID **)&Part)) || Part==NULL ||
        Part->Type != PARTITION_TYPE_GPT ||
        !CompareGuid(&Part->Info.Gpt.UniquePartitionGUID,EspGuid))
      continue;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I],
         &gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs)) || Fs == NULL)
      continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs,&Root)) || Root == NULL)
      continue;
    Report->EspMounted = TRUE;
    Report->WindowsBootManagerFound |= NcAuditExists(
       Root,L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
    Report->WindowsBcdFound |= NcAuditExists(
       Root,L"\\EFI\\Microsoft\\Boot\\BCD");
    Report->FallbackEfiFound |= NcAuditExists(
       Root,L"\\EFI\\Boot\\bootx64.efi");
    (VOID)Root->Close(Root);
  }
  if (Handles != NULL) FreePool(Handles);
}
STATIC VOID NcAuditBootOrder(NC_BOOT_AUDIT_REPORT *Report)
{
  UINT16 Order[256];
  UINTN Bytes = sizeof(Order);
  EFI_STATUS Status = gRT->GetVariable(L"BootOrder",
                     &gEfiGlobalVariableGuid,NULL,&Bytes,Order);
  if (!EFI_ERROR(Status) && Bytes % sizeof(UINT16) == 0u)
  {
    Report->BootOrderReadable = TRUE;
    Report->BootOrderEntries = (UINT32)(Bytes / sizeof(UINT16));
  }
  /* BootOrder can reference another disk. Presence is NOT proof of bootability. */
}
STATIC VOID NcAuditDuplicateDiskGuid(
    EFI_HANDLE DiskHandle, EFI_BLOCK_IO_PROTOCOL *Disk,
    UINTN Alignment, CONST EFI_GUID *Guid,
    NC_BOOT_AUDIT_REPORT *Report)
{
  EFI_HANDLE *Handles=NULL;
  UINTN Count=0u,I;
  if (EFI_ERROR(gBS->LocateHandleBuffer(ByProtocol,
                 &gEfiBlockIoProtocolGuid,NULL,&Count,&Handles))) return;
  for (I=0u; I<Count; I++)
  {
    EFI_BLOCK_IO_PROTOCOL *Other=NULL;
    NC_AUDIT_GPT_HEADER H;
    UINTN OtherAlign;
    if (Handles[I] == DiskHandle) continue;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I],
         &gEfiBlockIoProtocolGuid,(VOID **)&Other)) ||
         Other == NULL || Other == Disk || Other->Media == NULL ||
         Other->Media->LogicalPartition || !Other->Media->MediaPresent ||
         Other->Media->BlockSize < 512u) continue;
    OtherAlign = NcAuditAlignment(Other->Media);
    if (OtherAlign == 0u) continue;
    if (!EFI_ERROR(NcAuditGetHeader(Other,1ull,OtherAlign,&H)) &&
        CompareGuid(&H.DiskGuid,Guid))
      Report->DuplicateDiskGuid=TRUE;
  }
  if (Handles != NULL) FreePool(Handles);
  (VOID)Alignment;
}
EFI_STATUS NcBootAuditDiskReadOnly(
    EFI_HANDLE DiskHandle, EFI_BLOCK_IO_PROTOCOL *Disk,
    NC_BOOT_AUDIT_REPORT *Report)
{
  EFI_STATUS Status=EFI_INVALID_PARAMETER,BackupStatus;
  UINTN Align,Bs,PrimaryBytes=0u,BackupBytes=0u,I;
  UINT8 *PrimaryTable=NULL,*BackupTable=NULL;
  NC_AUDIT_GPT_HEADER Primary,Backup;
  EFI_GUID EspGuid;
  BOOLEAN HasEsp=FALSE;
  if (Report == NULL || DiskHandle == NULL || Disk == NULL ||
      Disk->Media == NULL) return EFI_INVALID_PARAMETER;
  ZeroMem(Report,sizeof(*Report));
  Report->Error = EFI_INVALID_PARAMETER;
  if (!Disk->Media->MediaPresent || Disk->Media->LogicalPartition ||
      Disk->Media->LastBlock < 34ull) return EFI_UNSUPPORTED;
  Bs = Disk->Media->BlockSize;
  Align = NcAuditAlignment(Disk->Media);
  if (Align==0u || Bs<512u || Bs>65536u || (Bs & (Bs-1u))!=0u)
    return EFI_UNSUPPORTED;
  Status=NcAuditGetHeader(Disk,1ull,Align,&Primary);
  if (EFI_ERROR(Status)) goto Done;
  Report->PrimaryValid=TRUE;
  CopyMem(&Report->DiskGuid,&Primary.DiskGuid,sizeof(EFI_GUID));
  Report->PartitionCount=Primary.EntryCount;
  Status=NcAuditGetEntries(Disk,&Primary,Align,&PrimaryTable,&PrimaryBytes);
  if (EFI_ERROR(Status)) goto Done;
  Report->GptTableCrcValid=TRUE;
  for (I=0u;I<Primary.EntryCount;I++)
  {
    EFI_PARTITION_ENTRY E;
    CONST UINT8 *P=PrimaryTable+(UINTN)I*Primary.EntrySize;
    CopyMem(&E,P,sizeof(E));
    if (CompareGuid(&E.PartitionTypeGUID,&gEfiPartTypeUnusedGuid)) continue;
    if (E.StartingLBA<Primary.FirstUsableLba ||
        E.EndingLBA>Primary.LastUsableLba ||
        E.StartingLBA>E.EndingLBA)
    { Status=EFI_COMPROMISED_DATA; goto Done; }
    if (CompareGuid(&E.PartitionTypeGUID,&gEfiPartTypeSystemPartGuid))
    {
      if (HasEsp) { Status=EFI_COMPROMISED_DATA; goto Done; }
      CopyMem(&EspGuid,&E.UniquePartitionGUID,sizeof(EFI_GUID));
      HasEsp=TRUE;
      Report->EspPresent=TRUE;
    }
  }
  BackupStatus=NcAuditGetHeader(Disk,Disk->Media->LastBlock,Align,&Backup);
  if (EFI_ERROR(BackupStatus)) { Status=BackupStatus; goto Done; }
  Report->BackupValid=TRUE;
  if (Primary.AlternateLba != Disk->Media->LastBlock ||
      Backup.AlternateLba != 1ull ||
      !CompareGuid(&Primary.DiskGuid,&Backup.DiskGuid) ||
      Primary.EntryCount != Backup.EntryCount ||
      Primary.EntrySize != Backup.EntrySize ||
      Primary.EntryCrc32 != Backup.EntryCrc32)
  { Status=EFI_COMPROMISED_DATA; goto Done; }
  Report->CrossHeadersAgree=TRUE;
  Status=NcAuditGetEntries(Disk,&Backup,Align,&BackupTable,&BackupBytes);
  if (EFI_ERROR(Status)) goto Done;
  Report->BackupTableCrcValid=TRUE;
  if (CompareMem(PrimaryTable,BackupTable,
          (UINTN)Primary.EntryCount*Primary.EntrySize)!=0)
  { Status=EFI_COMPROMISED_DATA; goto Done; }
  if (!HasEsp) { Status=EFI_NOT_FOUND; goto Done; }
  NcAuditBootOrder(Report);
  NcAuditDuplicateDiskGuid(DiskHandle,Disk,Align,&Primary.DiskGuid,Report);
  NcAuditEsp(DiskHandle,&EspGuid,Report);
  /* BCD inspection is presence-only, not parsing or vendor certification. */
  Status=(Report->EspMounted && Report->WindowsBcdFound &&
      Report->WindowsBootManagerFound && !Report->DuplicateDiskGuid) ?
      EFI_SUCCESS : EFI_NOT_READY;
Done:
  if (BackupTable!=NULL) NcAuditRelease(BackupTable,BackupBytes);
  if (PrimaryTable!=NULL) NcAuditRelease(PrimaryTable,PrimaryBytes);
  Report->Error=Status;
  return Status;
}
