/** Host-testable, overflow-safe UEFI server cockpit view model. */
#ifndef NETCLONE_SERVER_GUI_MODEL_H
#define NETCLONE_SERVER_GUI_MODEL_H
#ifdef NC_GUI_MODEL_HOST_TEST
#include <stdint.h>
typedef uint8_t BOOLEAN;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif
#define NC_GUI_MAX_STATIONS 128u
#define NC_GUI_MAX_VISIBLE 8u
#define NC_GUI_GRAPH_SAMPLES 48u
#define NC_GUI_MIN_WIDTH 800u
#define NC_GUI_MIN_HEIGHT 600u
#define NC_GUI_MAX_WIDTH 1920u
#define NC_GUI_MAX_HEIGHT 1080u
#define NC_GUI_MAX_PIXELS 2073600u

static inline UINT32 NcGuiPercent(UINT64 Committed, UINT64 Expected)
{
  UINT64 P;
  if(Expected==0ull) return 0u;
  if(Committed>=Expected) return 100u;
  if(Expected<=((UINT64)~(UINT64)0)/100ull)
    return (UINT32)((Committed*100ull)/Expected);
  /* Avoid overflow on 64-bit input; rounded-down estimate varies <1%. */
  P=Committed/(Expected/100ull);
  return (UINT32)(P>99ull?99ull:P);
}
static inline UINT32 NcGuiPageCount(UINT32 Count)
{
  if(Count>NC_GUI_MAX_STATIONS) Count=NC_GUI_MAX_STATIONS;
  return (Count+NC_GUI_MAX_VISIBLE-1u)/NC_GUI_MAX_VISIBLE;
}
static inline UINT32 NcGuiClampPage(UINT32 Page,UINT32 Count)
{
  UINT32 Total=NcGuiPageCount(Count);
  return Total==0u?0u:(Page>=Total?Total-1u:Page);
}
static inline BOOLEAN NcGuiValidSurface(UINT32 Width,UINT32 Height)
{
  if(Width<NC_GUI_MIN_WIDTH || Height<NC_GUI_MIN_HEIGHT ||
     Width>NC_GUI_MAX_WIDTH || Height>NC_GUI_MAX_HEIGHT)
    return FALSE;
  return (BOOLEAN)((UINT64)Width*(UINT64)Height<=NC_GUI_MAX_PIXELS);
}
static inline UINT32 NcGuiFitChoiceRowHeight(UINT32 Height, UINT32 Choices)
{
  UINT32 Space=(Height>333u)?Height-333u:0u;
  UINT32 Default=(Height>=750u)?48u:35u;
  UINT32 Max;
  if(Choices==0u) return Default;
  Max=Space/Choices;
  return (Max<Default)?Max:Default;
}
static inline UINT32 NcGuiBoundPercent(UINT32 Value)
{
  return Value>100u?100u:Value;
}
#endif
