/** Host/firmware-independent restore completion contract. */
#ifndef NETCLONE_RESTORE_GUARD_H
#define NETCLONE_RESTORE_GUARD_H
#ifdef NC_RESTORE_HOST_TEST
#include <stdint.h>
typedef uint64_t UINT64;
typedef uint32_t UINT32;
typedef uint8_t BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif
static inline BOOLEAN NcRestoreRawSourceComplete(UINT64 PreflightBytes,
                                                    UINT64 WrittenBytes,
                                                    UINT32 SectorBytes)
{
  return (BOOLEAN)(PreflightBytes != 0ull && SectorBytes != 0u &&
                   PreflightBytes % SectorBytes == 0ull &&
                   WrittenBytes == PreflightBytes);
}
static inline BOOLEAN NcRestoreSparseSourceComplete(UINT64 ExpandedBytes,
          UINT64 ReconstructedBytes, UINT64 WrittenBytes,
          UINT32 SectorBytes, UINT32 FinalKind, UINT32 FinalLength)
{
  return (BOOLEAN)(ExpandedBytes != 0ull && SectorBytes != 0u &&
                   ExpandedBytes % SectorBytes == 0ull &&
                   ExpandedBytes == ReconstructedBytes &&
                   ExpandedBytes == WrittenBytes &&
                   FinalKind == 2u && FinalLength == 0u);
}
#endif
