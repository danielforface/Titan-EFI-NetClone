#define NC_GROUP_REPAIR_HOST_TEST
#include "../NetClonePkg/NetCloneGroupRepair.h"
#include <assert.h>
#include <stdio.h>
static NC_GROUP_REPAIR_STATE S;
int main(void) {
  NcGroupRepairInit(&S);
  assert(NcGroupRepairObserve(&S,500ull,100u,1000u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,100u,1010u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,101u,1020u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,102u,1030u)==NC_GROUP_REPAIR_MULTICAST);
  NcGroupRepairCommit(&S,500ull,1031u,1);
  assert(S.Grouped==1ull);
  assert(NcGroupRepairObserve(&S,500ull,103u,1050u)==NC_GROUP_REPAIR_WAIT);
  assert(S.Suppressed==1ull);
  /* An unreceived grouped replay MUST be requestable again after expiry. */
  assert(NcGroupRepairObserve(&S,500ull,103u,1200u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,104u,1201u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,105u,1202u)==NC_GROUP_REPAIR_MULTICAST);
  NcGroupRepairCommit(&S,500ull,1202u,0);
  assert(S.Fallback==1ull);
  assert(NcGroupRepairObserve(&S,500ull,105u,1203u)==NC_GROUP_REPAIR_MULTICAST);
  assert(NcGroupRepairObserve(&S,501ull,105u,1204u)==NC_GROUP_REPAIR_UNICAST);
  NcGroupRepairInit(&S);
  /* Same cohort, different missing sequences: NO cross-sequence grouping. */
  assert(NcGroupRepairObserve(&S,629ull,200u,1210u)==NC_GROUP_REPAIR_UNICAST);
  assert(NcGroupRepairObserve(&S,500ull,200u,1210u)==NC_GROUP_REPAIR_UNICAST);
  puts("GROUP_REPAIR_27_CLIENTS_DISTINCT_SEQ_QUORUM_FALLBACK_PASS");
  return 0;
}
