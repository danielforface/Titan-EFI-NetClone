#ifndef NC_BOOT_FORENSICS_H
#define NC_BOOT_FORENSICS_H
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#define NC_FORENSIC_PARTITION_SLOTS 16u
#define NC_FORENSIC_BOOT_SLOTS 16u
#define NC_FORENSIC_VENDOR_DIR_SLOTS 16u
#define NC_FORENSIC_FILE_SLOTS 3u
#define NC_FORENSIC_FILE_BCD 0u
#define NC_FORENSIC_FILE_BOOTMGFW 1u
#define NC_FORENSIC_FILE_FALLBACK 2u
typedef struct {
  EFI_GUID TypeGuid;
  EFI_GUID UniqueGuid;
  UINT64 FirstLba;
  UINT64 LastLba;
  UINT64 Attributes;
  BOOLEAN HeadHasSha256;
  BOOLEAN TailHasSha256;
  UINT8 HeadSha256[32];
  UINT8 TailSha256[32];
} NC_FORENSIC_PART;
typedef struct {
  BOOLEAN Seen;
  BOOLEAN HasSha256;
  EFI_STATUS Status;
  UINT64 Size;
  UINT8 Sha256[32];
} NC_FORENSIC_FILE;
typedef struct {
  UINT16 Number;
  BOOLEAN Present;
  UINTN Bytes;
  UINT8 Sha256[32];
} NC_FORENSIC_BOOT_OPTION;
typedef struct {
  EFI_STATUS Status;
  UINT64 LastBlock;
  UINT32 BlockBytes;
  BOOLEAN HeadHasSha256;
  BOOLEAN TailHasSha256;
  UINT8 HeadSha256[32]; /* first 1 MiB raw disk */
  UINT8 TailSha256[32]; /* last 1 MiB raw disk */
  BOOLEAN PrimaryHeaderValid;
  BOOLEAN BackupHeaderValid;
  UINT64 PrimaryAlternateLba;
  UINT64 BackupAlternateLba;
  UINT64 PrimaryTableLba;
  UINT64 BackupTableLba;
  UINT32 PrimaryTableCrc;
  UINT32 BackupTableCrc;
  UINT32 PrimaryEntryCount;
  UINT32 BackupEntryCount;
  UINT32 PrimaryEntrySize;
  UINT32 BackupEntrySize;
  UINTN PartCount;
  BOOLEAN PartsTruncated;
  NC_FORENSIC_PART Parts[NC_FORENSIC_PARTITION_SLOTS];
  BOOLEAN EspFound;
  BOOLEAN EspMounted;
  NC_FORENSIC_FILE Files[NC_FORENSIC_FILE_SLOTS];
  UINTN VendorDirCount;
  BOOLEAN VendorDirsTruncated;
  CHAR16 VendorDirs[NC_FORENSIC_VENDOR_DIR_SLOTS][32];
  BOOLEAN BootOrderReadable;
  UINTN BootCount;
  NC_FORENSIC_BOOT_OPTION Boot[NC_FORENSIC_BOOT_SLOTS];
  BOOLEAN BootTruncated;
} NC_BOOT_FORENSIC_REPORT;
/* Diagnostic evidence only. All storage and NVRAM access is READ ONLY. */
EFI_STATUS NcBootForensicsReadOnly(
    EFI_HANDLE PhysicalDiskHandle,
    EFI_BLOCK_IO_PROTOCOL *PhysicalDisk,
    NC_BOOT_FORENSIC_REPORT *Out);

typedef VOID (EFIAPI *NC_FORENSIC_HASH_PROGRESS)(
    UINT64 ScannedBytes, UINT64 TotalBytes, UINT64 RangeStartLba,
    UINT64 RangeBytes, CONST UINT8 RangeSha256[32], VOID *Context);

/* Deliberate, potentially long physical scan. SHA covers EVERY logical
 * sector on selected physical disk, in LBA order; never only allocated
 * files, sparse data, or the first/last windows.
 * Reported range digests allow narrowing a mismatch to a 4GiB interval.
 * Return EFI_ABORTED on ESC; never publish a digest for incomplete input.
 */
EFI_STATUS NcBootForensicsFullDiskHashReadOnly(
    EFI_BLOCK_IO_PROTOCOL *Disk,
    UINT8 Digest[32],
    NC_FORENSIC_HASH_PROGRESS Progress,
    VOID *Context);
#endif
