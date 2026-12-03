#ifndef NETCLONE_BOOT_AUDIT_H
#define NETCLONE_BOOT_AUDIT_H
#include <Uefi.h>
#include <Protocol/BlockIo.h>
/* A diagnostic verdict is not transfer verification and not Windows boot proof. */
typedef struct {
  BOOLEAN PrimaryValid;
  BOOLEAN BackupValid;
  BOOLEAN GptTableCrcValid;
  BOOLEAN BackupTableCrcValid;
  BOOLEAN CrossHeadersAgree;
  BOOLEAN EspPresent;
  BOOLEAN EspMounted;
  BOOLEAN WindowsBootManagerFound;
  BOOLEAN WindowsBcdFound;
  BOOLEAN FallbackEfiFound;
  BOOLEAN BootOrderReadable;
  BOOLEAN DuplicateDiskGuid;
  UINT32 PartitionCount;
  UINT32 BootOrderEntries;
  EFI_GUID DiskGuid;
  EFI_STATUS Error;
} NC_BOOT_AUDIT_REPORT;
/* Strictly read-only: no WriteBlocks, no SetVariable, no EFI_FILE_MODE_WRITE. */
EFI_STATUS NcBootAuditDiskReadOnly(
    EFI_HANDLE PhysicalDiskHandle, EFI_BLOCK_IO_PROTOCOL *PhysicalDisk,
    NC_BOOT_AUDIT_REPORT *OutReport);
#endif
