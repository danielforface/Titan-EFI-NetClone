#ifndef NETCLONE_BOOT_AUDIT_CONTRACT_H
#define NETCLONE_BOOT_AUDIT_CONTRACT_H
/* Pure, host-testable, read-only contract. This module never repairs GPT. */
#ifdef NC_BOOT_AUDIT_HOST_TEST
#include <stddef.h>
#include <stdint.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef uint8_t BOOLEAN;
#define TRUE 1
#define FALSE 0
#endif
#define NC_BOOT_AUDIT_MAX_TABLE_BYTES (1024u * 1024u)
#define NC_BOOT_AUDIT_MAX_ENTRIES 4096u
static inline UINT32 NcBootAuditCrc32(const UINT8 *Data, UINTN Length)
{
  UINT32 Crc = 0xFFFFFFFFu;
  UINTN i;
  for (i = 0u; i < Length; ++i)
  {
    UINTN Bit;
    Crc ^= Data[i];
    for (Bit = 0u; Bit < 8u; ++Bit)
      Crc = (Crc >> 1) ^ ((Crc & 1u) ? 0xEDB88320u : 0u);
  }
  return ~Crc;
}
static inline BOOLEAN NcBootAuditTableGeometry(
    UINT64 LastLba, UINT64 TableLba,
    UINT32 Count, UINT32 EntryBytes, UINT32 BlockBytes)
{
  UINT64 Total, Blocks;
  if (BlockBytes < 512u || (BlockBytes & (BlockBytes - 1u)) != 0u ||
      Count == 0u || Count > NC_BOOT_AUDIT_MAX_ENTRIES ||
      EntryBytes < 128u || EntryBytes > 512u ||
      (EntryBytes & 7u) != 0u || TableLba <= 1u ||
      TableLba > LastLba)
    return FALSE;
  Total = (UINT64)Count * EntryBytes;
  if (Total > NC_BOOT_AUDIT_MAX_TABLE_BYTES)
    return FALSE;
  Blocks = (Total + BlockBytes - 1u) / BlockBytes;
  return (BOOLEAN)(Blocks > 0u && Blocks <= LastLba - TableLba + 1u);
}
#endif
