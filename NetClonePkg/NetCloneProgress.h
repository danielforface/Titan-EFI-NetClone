/** @file
  NetClone fleet progress mathematics, independent of UEFI and compiler ABI.
  All progress is reported by a receiver. Never infer per-client progress
  from the multicast sender's bytes sent, or treat flush as hash verification.
**/
#ifndef NETCLONE_PROGRESS_H
#define NETCLONE_PROGRESS_H

#ifdef NC_PROGRESS_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif

#define NC_PROGRESS_V2_VERSION 2u
#define NC_PROGRESS_V2_BYTES 36u
#define NC_PROGRESS_V3_VERSION 3u
#define NC_PROGRESS_V3_BYTES 40u
#define NC_PROGRESS_FLUSHED 1u
#define NC_PROGRESS_PAGE_SIZE 8u
#define NC_PROGRESS_PAGE_MS 5000u

/* UINT64-overflow-safe floor(committed * 100 / total). Displays 0..100. */
static inline UINT32 NcProgressPercent(UINT64 CommittedBytes, UINT64 TotalBytes)
{
  UINT32 Percent;
  UINT64 Whole, Fraction;
  if (TotalBytes == 0)
    return 0u;
  if (CommittedBytes >= TotalBytes)
    return 100u;
  Whole = TotalBytes / 100ull;
  Fraction = TotalBytes % 100ull;
  for (Percent = 1u; Percent < 100u; Percent++) {
    UINT64 Threshold = (Whole * (UINT64)Percent) +
        ((Fraction * (UINT64)Percent + 99ull) / 100ull);
    if (CommittedBytes < Threshold)
      return Percent - 1u;
  }
  return 99u;
}

/* 100% means written; only FLUSHED means durable, neither means SHA verified. */
static inline UINT32 NcProgressIsFlushed(UINT64 CommittedBytes,
                                         UINT64 TotalBytes, UINT32 Flags)
{
  return TotalBytes != 0 && CommittedBytes >= TotalBytes &&
         (Flags & NC_PROGRESS_FLUSHED) != 0u;
}

/* Progress pages change automatically, without requiring keyboard servicing
 * inside a long multicast send loop. 0 peers -> page 0. */
static inline UINT32 NcProgressPage(UINT32 ActiveClients, UINT32 NowMs)
{
  UINT32 Pages = (ActiveClients + NC_PROGRESS_PAGE_SIZE - 1u) /
                 NC_PROGRESS_PAGE_SIZE;
  if (Pages == 0u)
    return 0u;
  return (NowMs / NC_PROGRESS_PAGE_MS) % Pages;
}

#endif /* NETCLONE_PROGRESS_H */
