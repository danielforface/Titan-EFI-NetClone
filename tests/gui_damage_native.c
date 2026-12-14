#define NC_GUI_DAMAGE_HOST_TEST
#include "../NetClonePkg/NetCloneGuiDamage.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void exercise(uint32_t w,uint32_t h)
{
  size_t bytes=(size_t)w*(size_t)h*4u,pitch=(size_t)w*4u;
  unsigned char *old=(unsigned char*)malloc(bytes);
  unsigned char *now=(unsigned char*)malloc(bytes);
  unsigned char *display=(unsigned char*)malloc(bytes);
  uint8_t dirty[NC_GUI_DAMAGE_MAX_BANDS]={0};
  uint32_t bands=(h+NC_GUI_DAMAGE_BAND_ROWS-1u)/NC_GUI_DAMAGE_BAND_ROWS;
  NC_GUI_DAMAGE_PLAN plan;
  assert(old && now && display && bands<=NC_GUI_DAMAGE_MAX_BANDS);
  for(size_t i=0;i<bytes;i++) old[i]=(unsigned char)((i*17u+i/13u)&255u);
  memcpy(now,old,bytes);memcpy(display,old,bytes);
  /* Two disjoint strips with arbitrary content, including row end pixels. */
  for(uint32_t y=100;y<111;y++)
    for(uint32_t x=0;x<w;x++) now[(size_t)y*pitch+(size_t)x*4u]^=0x5au;
  for(uint32_t y=h-23;y<h-10;y++)
    for(uint32_t x=0;x<w;x++) now[(size_t)y*pitch+(size_t)x*4u+2u]^=0xa5u;
  for(uint32_t b=0;b<bands;b++)
  {
    uint32_t y=b*NC_GUI_DAMAGE_BAND_ROWS,rows=h-y;
    if(rows>NC_GUI_DAMAGE_BAND_ROWS)rows=NC_GUI_DAMAGE_BAND_ROWS;
    dirty[b]=(uint8_t)(memcmp(now+(size_t)y*pitch,old+(size_t)y*pitch,
                               (size_t)rows*pitch)!=0);
  }
  plan=NcGuiPlanDamage(dirty,bands,h,TRUE);
  assert(plan.Changed && !plan.Full && plan.Count>=2u);
  for(uint32_t i=0;i<plan.Count;i++)
    memcpy(display+(size_t)plan.Start[i]*pitch,
           now+(size_t)plan.Start[i]*pitch,(size_t)plan.Rows[i]*pitch);
  assert(memcmp(display,now,bytes)==0);
  assert(plan.DirtyRows*10u<h*3u);
  memcpy(old,now,bytes);
  memset(dirty,0,sizeof(dirty));
  for(uint32_t b=0;b<bands;b+=2u) dirty[b]=1u;
  plan=NcGuiPlanDamage(dirty,bands,h,TRUE);
  assert(plan.Full); /* too many calls => one full frame */
  plan=NcGuiPlanDamage(dirty,bands,h,FALSE);
  assert(plan.Full); /* first display or failed partial => full */
  free(display);free(now);free(old);
}
int main(void)
{
  exercise(800u,600u);
  exercise(1280u,800u);
  exercise(1920u,1080u);
  puts("UEFI GOP EXACT DAMAGE: byte-identical partial frames 800/1280/1920 PASS");
  return 0;
}
