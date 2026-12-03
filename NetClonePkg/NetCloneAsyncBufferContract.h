#ifndef NETCLONE_ASYNC_BUFFER_CONTRACT_H
#define NETCLONE_ASYNC_BUFFER_CONTRACT_H
#include <stdint.h>
static inline int NcAsyncLedgerConsistent(uint64_t scheduled,
                                          uint64_t committed,
                                          uint64_t inflight)
{
  return scheduled >= committed && scheduled - committed == inflight;
}
#endif
