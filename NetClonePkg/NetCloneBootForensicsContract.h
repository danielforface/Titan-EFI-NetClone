#ifndef NC_BOOT_FORENSICS_CONTRACT_H
#define NC_BOOT_FORENSICS_CONTRACT_H
#ifdef NC_FORENSICS_HOST_TEST
#include <stdint.h>
#include <stddef.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef uint8_t BOOLEAN;
#define TRUE 1
#define FALSE 0
#endif
#define NC_FORENSICS_CHUNK (64u*1024u)
#define NC_FORENSICS_WINDOW (1024u*1024u)
#define NC_FORENSICS_FILE_MAX (32u*1024u*1024u)
static inline BOOLEAN NcForensicsRegionValid(UINT64 DiskBlocks,
    UINT64 Lba, UINT64 Count)
{
  return (BOOLEAN)(DiskBlocks>0ull && Count>0ull &&
                  Lba<DiskBlocks && Count<=DiskBlocks-Lba);
}
static inline BOOLEAN NcForensicsFileSizeAllowed(UINT64 Size)
{
  return (BOOLEAN)(Size<=NC_FORENSICS_FILE_MAX);
}
#endif
