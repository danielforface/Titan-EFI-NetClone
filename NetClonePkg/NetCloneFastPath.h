/** @file
 * TITAN transfer hot-path policy and read-only performance arithmetic.
 * Do not confuse modeled pacing with measured Ethernet link speed.
 */
#ifndef NETCLONE_FAST_PATH_H
#define NETCLONE_FAST_PATH_H
#ifdef NC_FASTPATH_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef unsigned char BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif
#define NC_FASTPATH_CTRL_INTERVAL_PKTS 1ull /* fail-safe serial control polling */
/* Always poll immediately on a signaled RX callback or high RAM pressure.
 * Control is currently invoked on every data packet. An 8-packet
 * optimization was rejected after QEMU #220 returned EFI_DEVICE_ERROR;
 * any future reduction requires independent firmware qualification.
 */
static inline BOOLEAN NcFastpathControlDue(UINT64 PacketCount,
                                             BOOLEAN RxPending,
                                             UINT32 UsedPct)
{
  return (BOOLEAN)(RxPending || UsedPct>=75u ||
                    (PacketCount % NC_FASTPATH_CTRL_INTERVAL_PKTS)==0ull);
}
/* Nominal application-payload rate, excluding UDP4 overhead, firmware
 * scheduling, network link negotiation, retransmissions and storage.
 * Zero delay is unbounded by the explicit pacer, not an infinite NIC.
 */
/* Budget-based pacer: control-plane work already consumes time.
 * Remaining delay must never exceed the unspent target; otherwise UEFI
 * Poll/NACK cost gets added on top and creates an artificial speed ceiling. */
static inline UINT32 NcFastpathPaceRemainingUs(UINT32 BudgetUs,UINT64 ElapsedUs)
{
  return ElapsedUs>=(UINT64)BudgetUs?0u:(UINT32)((UINT64)BudgetUs-ElapsedUs);
}
/* The governor controls the AVERAGE rate. Do not send 16 back-to-back
 * frames at a low average rate and then sleep for several milliseconds:
 * PXE firmware RX descriptors may exhaust during that microburst.
 * At low rate spread every packet, at high rate amortize service in
 * groups of 2 or 4. Rounded-up interval preserves the original cap.
 * A rate transition can move the phase by at most 3 packets.
 */
static inline UINT32 NcFastpathPaceGroup(UINT32 DelayUs,UINT32 Burst)
{
  if(Burst==0u || DelayUs>=80u*Burst)return 1u;
  if(DelayUs>=40u*Burst)return 2u;
  return 4u;
}
static inline UINT32 NcFastpathSpreadBudgetUs(UINT32 DelayUs,UINT32 Burst,
                                               UINT64 PacketCount)
{
  UINT32 Group;
  if(DelayUs==0u || Burst==0u)return 0u;
  Group=NcFastpathPaceGroup(DelayUs,Burst);
  if(PacketCount%Group!=0ull)return 0u;
  return (UINT32)(((UINT64)DelayUs*Group+Burst-1u)/Burst);
}
static inline UINT32 NcFastpathNominalKiBps(UINT32 Payload,
                                             UINT32 Burst,
                                             UINT32 PauseUs)
{
  UINT64 N;
  if(PauseUs==0u || Burst==0u || Payload==0u) return 0u;
  N=((UINT64)Payload*(UINT64)Burst*1000000ull)/(UINT64)PauseUs;
  N/=1024ull;
  return N>0xFFFFFFFFull?0xFFFFFFFFu:(UINT32)N;
}
static inline UINT32 NcFastpathMeasuredKiBps(UINT64 Bytes,UINT64 TimeUs)
{
  UINT64 N;
  if(TimeUs==0ull) return 0u;
  /* Divide before multiplication: huge disk images must not overflow. */
  N=(Bytes/1024ull)*1000000ull/TimeUs;
  return N>0xFFFFFFFFull?0xFFFFFFFFu:(UINT32)N;
}
#endif
