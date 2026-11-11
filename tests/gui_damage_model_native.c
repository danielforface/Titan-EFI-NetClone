#define NC_GUI_DAMAGE_HOST_TEST
#include "../NetClonePkg/NetCloneGuiDamage.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
  UINT8 Bands[NC_GUI_DAMAGE_MAX_BANDS];
  NC_GUI_DAMAGE_PLAN P;
  memset(Bands,0,sizeof(Bands));
  P=NcGuiPlanDamage(Bands,50u,800u,FALSE);
  assert(P.Full && P.Changed && P.DirtyRows==800u);
  P=NcGuiPlanDamage(Bands,50u,800u,TRUE);
  assert(!P.Full && !P.Changed && P.Count==0u);
  Bands[0]=1;Bands[1]=1;Bands[49]=1;
  P=NcGuiPlanDamage(Bands,50u,800u,TRUE);
  assert(!P.Full && P.Changed && P.Count==2u);
  assert(P.Start[0]==0u && P.Rows[0]==32u);
  assert(P.Start[1]==784u && P.Rows[1]==16u);
  memset(Bands,0,sizeof(Bands));
  for(unsigned int i=0;i<25u;i++) Bands[i]=1u;
  P=NcGuiPlanDamage(Bands,50u,800u,TRUE);
  assert(!P.Full && P.DirtyRows==400u);
  Bands[25]=1u;
  P=NcGuiPlanDamage(Bands,50u,800u,TRUE);
  assert(P.Full && P.Changed);
  memset(Bands,0,sizeof(Bands));
  for(unsigned int i=0;i<26u;i+=2u) Bands[i]=1u;
  P=NcGuiPlanDamage(Bands,50u,800u,TRUE);
  assert(P.Full && P.Changed);
  memset(Bands,0,sizeof(Bands));Bands[67]=1u;
  P=NcGuiPlanDamage(Bands,68u,1080u,TRUE);
  assert(!P.Full && P.Count==1u && P.Start[0]==1072u && P.Rows[0]==8u);
  P=NcGuiPlanDamage(Bands,0u,1080u,TRUE);
  assert(P.Full);
  assert(NcGuiSmoothStep100(0u,4u)==0u);
  assert(NcGuiSmoothStep100(1u,4u)==15u);
  assert(NcGuiSmoothStep100(2u,4u)==50u);
  assert(NcGuiSmoothStep100(3u,4u)==84u);
  assert(NcGuiSmoothStep100(4u,4u)==100u);
  puts("GUI DAMAGE PLAN: bounded regions, fallback and 4-frame smoothstep PASS");
  return 0;
}
