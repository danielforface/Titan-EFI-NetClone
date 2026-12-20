/** Strict sparse EOF contract: same in FAST and VERIFY modes. */
#ifndef NC_SPARSE_EOF_GUARD_H
#define NC_SPARSE_EOF_GUARD_H
#ifdef NC_SPARSE_EOF_HOST_TEST
#include <stdint.h>
typedef uint8_t BOOLEAN;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif
#define NC_SPARSE_EOF_KIND 2u
#define NC_SPARSE_EOF_REREADS 2u
static inline BOOLEAN NcSparseEofAccept(
  UINT32 Kind, UINT32 Length, UINT64 Done, UINT64 Declared)
{
  return (BOOLEAN)(Kind==NC_SPARSE_EOF_KIND && Length==0u &&
                   Declared!=0ull && Done==Declared);
}
#endif
