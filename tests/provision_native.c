#define NC_PROVISION_HOST_TEST
#include "../NetClonePkg/NetCloneProvision.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void copy_name(UINT8 dst[16], const char *src) {
  memset(dst,0,16);
  memcpy(dst,src,strlen(src));
}
int main(void) {
  UINT8 name[16],out[16],wire[24],job[28],bad[28];
  copy_name(name,"LAB-01");
  assert(NcProvValidName(name));
  assert(NcProvMakeFrame(wire,name));
  assert(NcProvParseFrame(wire,24,out));
  assert(!memcmp(out,name,16));
  assert(NcProvMakeJob(job,name));
  assert(NcProvParseJob(job,28,out));
  assert(!memcmp(out,name,16));
  memcpy(bad,job,28);bad[10]^=1;
  assert(!NcProvParseJob(bad,28,out));
  assert(!NcProvParseJob(job,27,out));
  assert(!NcProvParseFrame(wire,23,out));
  wire[0]=0;assert(!NcProvParseFrame(wire,24,out));
  copy_name(name,"A");assert(NcProvValidName(name));
  copy_name(name,"123456");assert(!NcProvValidName(name));
  copy_name(name,"-LAB");assert(!NcProvValidName(name));
  copy_name(name,"LAB-");assert(!NcProvValidName(name));
  copy_name(name,"lab-01");assert(!NcProvValidName(name));
  copy_name(name,"LAB_01");assert(!NcProvValidName(name));
  copy_name(name,"123456789012345");assert(!NcProvValidName(name));
  copy_name(name,"12345678901234A");assert(NcProvValidName(name));
  copy_name(name,"LAB");name[8]='A';assert(!NcProvValidName(name));
  printf("NETCLONE_PROVISION_HOSTNAME_CONTRACT_PASS\n");
  return 0;
}
