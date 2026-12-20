/** @file
  Lossless damage-region planning for GOP. The renderer first CompareMem's
  every pixel in each 16-row band against the LAST SUCCESSFULLY PRESENTED
  frame. This pure function only groups bands; it never hashes, drops data,
  reads hardware, allocates, or handles network/disk. Fail closed to full BLT.
**/
#ifndef NETCLONE_GUI_DAMAGE_H
#define NETCLONE_GUI_DAMAGE_H
#ifdef NC_GUI_DAMAGE_HOST_TEST
#include <stdint.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint8_t BOOLEAN;
#define TRUE 1
#define FALSE 0
#endif
#define NC_GUI_DAMAGE_BAND_ROWS 16u
#define NC_GUI_DAMAGE_MAX_BANDS 80u
#define NC_GUI_DAMAGE_MAX_REGIONS 12u
typedef struct {
  UINT32 Count;
  UINT32 DirtyRows;
  UINT32 Start[NC_GUI_DAMAGE_MAX_REGIONS];
  UINT32 Rows[NC_GUI_DAMAGE_MAX_REGIONS];
  BOOLEAN Full;
  BOOLEAN Changed;
} NC_GUI_DAMAGE_PLAN;
static inline NC_GUI_DAMAGE_PLAN NcGuiPlanDamage(
  const UINT8 *Dirty, UINT32 Bands, UINT32 Height, BOOLEAN PreviousValid)
{
  NC_GUI_DAMAGE_PLAN P = {0};
  UINT32 I;
  if(!PreviousValid || Dirty==0 || Height==0u ||
     Bands==0u || Bands>NC_GUI_DAMAGE_MAX_BANDS ||
     Bands!=(Height+NC_GUI_DAMAGE_BAND_ROWS-1u)/NC_GUI_DAMAGE_BAND_ROWS)
  {
    P.Full=TRUE;
    P.Changed=TRUE;
    P.DirtyRows=Height;
    return P;
  }
  for(I=0u;I<Bands;I++)
  {
    UINT32 First=I*NC_GUI_DAMAGE_BAND_ROWS;
    UINT32 Rows=Height-First;
    if(Rows>NC_GUI_DAMAGE_BAND_ROWS) Rows=NC_GUI_DAMAGE_BAND_ROWS;
    if(Dirty[I]==0u) continue;
    P.Changed=TRUE;
    P.DirtyRows+=Rows;
    if(P.Count!=0u &&
       P.Start[P.Count-1u]+P.Rows[P.Count-1u]==First)
    {
      P.Rows[P.Count-1u]+=Rows;
    }
    else if(P.Count<NC_GUI_DAMAGE_MAX_REGIONS)
    {
      P.Start[P.Count]=First;
      P.Rows[P.Count]=Rows;
      P.Count++;
    }
    else
    {
      /* Too many GOP calls can be worse than one full buffer transfer. */
      P.Full=TRUE;
      P.Count=0u;
      return P;
    }
  }
  if(P.DirtyRows>Height/2u)
  {
    P.Full=TRUE;
    P.Count=0u;
  }
  return P;
}
static inline UINT32 NcGuiSmoothStep100(UINT32 Frame, UINT32 Count)
{
  /* Deterministic cubic smoothstep, 0..100, with bounded intermediates. */
  UINT32 T;
  if(Count==0u || Frame>=Count) return 100u;
  T=(Frame*100u)/Count;
  return (T*T*(300u-2u*T))/10000u;
}
#endif
