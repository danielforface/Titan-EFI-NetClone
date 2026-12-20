/** @file
  Exact expanded-image-length guard for the NetClone v1.2 multicast stream.

  Legacy 12-byte data frames remain unchanged. Before data sequence zero, the
  server repeats an out-of-band header-only frame:
    [BE u64 expanded_bytes][BE u32 0xFFFFFFFD].

  The sequence field carries image length ONLY for this special marker; it
  is not a data sequence number. This is a safety contract, not a hash,
  authenticated catalog, or a verified reboot certificate.
**/
#ifndef NETCLONE_STREAM_CONTRACT_H
#define NETCLONE_STREAM_CONTRACT_H

#ifdef NC_STREAM_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef uint8_t BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif

#define NC_STREAM_LENGTH_MARKER 0xFFFFFFFDu
/* A v3 unicast GRANT is not a data packet or an authentication signature. */
#define NC_STREAM_GRANT_MARKER 0xFFFFFFFBu
/* Out-of-band exclusive sequence head; never a disk record or ACK. */
#define NC_STREAM_HEAD_MARKER 0xFFFFFFFAu
#define NC_STREAM_GRANT_REPEATS 4u
/* v2 sequenced zero extent: header-only [u64 seq][u32 marker].
 * One packet expands to exactly one MiB zero bytes on the client.
 * This is a regular sequence number: NACK/retransmit is mandatory.
 * Only peers with READY protocol v3 may join such a stream. */
#define NC_STREAM_ZERO_1M_MARKER 0xFFFFFFFCu
#define NC_STREAM_ZERO_1M_BYTES (1024u * 1024u)
/* Calibration and real data reuse the same 64-bit sequence space. Real
 * transfer start may reset the calibration-only reorder state ONCE, never
 * in response to a repeated sequence-0 packet after real bytes were staged.
 * Delayed calibration must not advance the real expected sequence. */
static inline BOOLEAN NcStreamAcceptCalibration(BOOLEAN RealStreamStarted)
{
  return (BOOLEAN)(!RealStreamStarted);
}

static inline BOOLEAN NcStreamMayEnterRealFromCalibration(
    BOOLEAN CalibrationSeen, BOOLEAN RealStreamStarted)
{
  /* Start real streaming even if the initial real Seq0 is dropped: accept
   * the first non-calibration packet and reorder from expected real Seq0.
   * Once real streaming has started the transition is irreversible. */
  return (BOOLEAN)(CalibrationSeen && !RealStreamStarted);
}

#define NC_STREAM_LENGTH_ANNOUNCEMENTS 3u
#define NC_STREAM_LENGTH_GAP_US 10000u

static inline BOOLEAN NcStreamZeroRunFits(
    UINT64 ExpandedBytes, UINT64 ScheduledBytes, UINT64 PendingBytes)
{
  return (BOOLEAN)(ExpandedBytes != 0ull &&
                   ScheduledBytes <= ExpandedBytes &&
                   PendingBytes <= ExpandedBytes - ScheduledBytes &&
                   NC_STREAM_ZERO_1M_BYTES <= ExpandedBytes - ScheduledBytes - PendingBytes);
}

static inline BOOLEAN NcStreamValidExpandedBytes(
    UINT64 ImageBytes, UINT64 DiskCapacityBytes, UINT32 DiskBlockSize)
{
  return (BOOLEAN)(ImageBytes != 0ull &&
                   DiskCapacityBytes != 0ull &&
                   DiskBlockSize != 0u &&
                   ImageBytes <= DiskCapacityBytes &&
                   (ImageBytes % (UINT64)DiskBlockSize) == 0ull);
}

static inline BOOLEAN NcStreamEofHasExactLength(
    UINT64 ExpectedImageBytes, UINT64 ScheduledBytes, UINT64 PendingBytes)
{
  return (BOOLEAN)(ExpectedImageBytes != 0ull &&
                   ScheduledBytes <= ExpectedImageBytes &&
                   PendingBytes <= ExpectedImageBytes - ScheduledBytes &&
                   ScheduledBytes + PendingBytes == ExpectedImageBytes);
}

static inline BOOLEAN NcStreamDiskHasExactLength(
    UINT64 ExpectedImageBytes, UINT64 CommittedDiskBytes)
{
  return (BOOLEAN)(ExpectedImageBytes != 0ull &&
                   ExpectedImageBytes == CommittedDiskBytes);
}

#endif /* NETCLONE_STREAM_CONTRACT_H */
