/** @file
  Titan NetClone GOP cockpit: bounded CPU renderer. No GOP callback or event
  owns frame memory. Network/Disk I/O is entirely controlled by NetCloneApp.
  Draw only from the server main loop (TPL_APPLICATION), never receive IRQ/TPL.
**/
#include "NetCloneServerGui.h"
#include <Library/UefiBootServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BaseLib.h>

typedef struct { CHAR8 C; UINT8 Rows[7]; } NC_GUI_GLYPH;
static const NC_GUI_GLYPH mFont[] = {
{'A',{14,17,17,31,17,17,17}}, {'B',{30,17,17,30,17,17,30}},
{'C',{15,16,16,16,16,16,15}}, {'D',{30,17,17,17,17,17,30}},
{'E',{31,16,16,30,16,16,31}}, {'F',{31,16,16,30,16,16,16}},
{'G',{15,16,16,19,17,17,15}}, {'H',{17,17,17,31,17,17,17}},
{'I',{31,4,4,4,4,4,31}}, {'J',{7,2,2,2,18,18,12}},
{'K',{17,18,20,24,20,18,17}}, {'L',{16,16,16,16,16,16,31}},
{'M',{17,27,21,21,17,17,17}}, {'N',{17,25,21,19,17,17,17}},
{'O',{14,17,17,17,17,17,14}}, {'P',{30,17,17,30,16,16,16}},
{'Q',{14,17,17,17,21,18,13}}, {'R',{30,17,17,30,20,18,17}},
{'S',{15,16,16,14,1,1,30}}, {'T',{31,4,4,4,4,4,4}},
{'U',{17,17,17,17,17,17,14}}, {'V',{17,17,17,17,17,10,4}},
{'W',{17,17,17,21,21,21,10}}, {'X',{17,17,10,4,10,17,17}},
{'Y',{17,17,10,4,4,4,4}}, {'Z',{31,1,2,4,8,16,31}},
{'0',{14,17,19,21,25,17,14}}, {'1',{4,12,4,4,4,4,14}},
{'2',{14,17,1,2,4,8,31}}, {'3',{30,1,1,14,1,1,30}},
{'4',{2,6,10,18,31,2,2}}, {'5',{31,16,30,1,1,17,14}},
{'6',{7,8,16,30,17,17,14}}, {'7',{31,1,2,4,8,8,8}},
{'8',{14,17,17,14,17,17,14}}, {'9',{14,17,17,15,1,2,28}},
{' ',{0,0,0,0,0,0,0}}, {'-',{0,0,0,31,0,0,0}},
{'.',{0,0,0,0,0,12,12}}, {':',{0,12,12,0,12,12,0}},
{'/',{1,2,2,4,8,8,16}}, {'%',{17,18,2,4,8,9,17}},
{'=',{0,0,31,0,31,0,0}}, {'+', {0,4,4,31,4,4,0}},
{'_',{0,0,0,0,0,0,31}}, {'[',{14,8,8,8,8,8,14}},
{']',{14,2,2,2,2,2,14}}, {'#',{10,31,10,10,31,10,0}},
{'?',{14,17,1,2,4,0,4}}, {'(',{2,4,8,8,8,4,2}},
{')',{8,4,2,2,2,4,8}}, {'\\',{16,8,8,4,2,2,1}},
{'*',{0,10,4,31,4,10,0}}, {',',{0,0,0,0,12,12,8}}
};
#define NC_COLOR(R,G,B) (((UINT32)(R)<<16)|((UINT32)(G)<<8)|(UINT32)(B))
#define NC_BG NC_COLOR(6,12,23)
#define NC_SURFACE NC_COLOR(15,25,42)
#define NC_SURFACE2 NC_COLOR(21,34,56)
#define NC_BORDER NC_COLOR(38,58,83)
#define NC_MUTED NC_COLOR(139,160,181)
#define NC_TEXT NC_COLOR(233,246,251)
#define NC_CYAN NC_COLOR(87,224,217)
#define NC_GREEN NC_COLOR(82,223,153)
#define NC_AMBER NC_COLOR(250,187,92)
#define NC_RED NC_COLOR(250,113,123)

static VOID NcPut(NC_SERVER_GUI *G, INT32 X, INT32 Y, UINT32 C)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *P;
  if (X < 0 || Y < 0 || (UINT32)X >= G->Width || (UINT32)Y >= G->Height) return;
  P = &G->Pixels[(UINTN)Y * (UINTN)G->Width + (UINTN)X];
  P->Red = (UINT8)(C >> 16);
  P->Green = (UINT8)(C >> 8);
  P->Blue = (UINT8)C;
  P->Reserved = 0;
}
static VOID NcRect(NC_SERVER_GUI *G, INT32 X, INT32 Y,
                   INT32 W, INT32 H, UINT32 C)
{
  INT32 XX, YY, EndX = X + W, EndY = Y + H;
  if (W <= 0 || H <= 0 || X >= (INT32)G->Width || Y >= (INT32)G->Height) return;
  if (X < 0) X = 0;
  if (Y < 0) Y = 0;
  if (EndX > (INT32)G->Width) EndX = (INT32)G->Width;
  if (EndY > (INT32)G->Height) EndY = (INT32)G->Height;
  for (YY = Y; YY < EndY; YY++)
  {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL *P =
       G->Pixels + ((UINTN)YY * (UINTN)G->Width + (UINTN)X);
    for (XX = X; XX < EndX; XX++, P++)
    {
      P->Red = (UINT8)(C >> 16);
      P->Green = (UINT8)(C >> 8);
      P->Blue = (UINT8)C;
      P->Reserved = 0;
    }
  }
}
static VOID NcOutline(NC_SERVER_GUI *G, INT32 X, INT32 Y, INT32 W, INT32 H, UINT32 C)
{
  NcRect(G,X,Y,W,1,C); NcRect(G,X,Y+H-1,W,1,C);
  NcRect(G,X,Y,1,H,C); NcRect(G,X+W-1,Y,1,H,C);
}

/* Small, explicit software design system: no GPU assumptions, no floating
 * point, no heap allocations during drawing, and no HII font dependency. */
#define NC_VIOLET NC_COLOR(174,145,255)
#define NC_SHADOW NC_COLOR(4,8,17)
#define NC_HOVER NC_COLOR(26,44,67)
static UINT32 NcMix(UINT32 A, UINT32 B, UINT32 Weight)
{
  UINT32 AR=(A>>16)&255u,AG=(A>>8)&255u,AB=A&255u;
  UINT32 BR=(B>>16)&255u,BG=(B>>8)&255u,BB=B&255u;
  if(Weight>256u) Weight=256u;
  return NC_COLOR((AR*(256u-Weight)+BR*Weight)>>8,
                  (AG*(256u-Weight)+BG*Weight)>>8,
                  (AB*(256u-Weight)+BB*Weight)>>8);
}
static VOID NcRoundRect(NC_SERVER_GUI *G, INT32 X, INT32 Y,
                        INT32 W, INT32 H, INT32 Radius, UINT32 Color)
{
  INT32 I,R,Inset;
  if(W<=0 || H<=0) return;
  R=Radius;
  if(R>W/2) R=W/2;
  if(R>H/2) R=H/2;
  if(R<=1) { NcRect(G,X,Y,W,H,Color); return; }
  NcRect(G,X,Y+R,W,H-2*R,Color);
  for(I=0;I<R;I++)
  {
    INT32 D=R-1-I;
    Inset=0;
    while(Inset<R && (R-Inset-1)*(R-Inset-1)+D*D>R*R)
      Inset++;
    NcRect(G,X+Inset,Y+I,W-Inset*2,1,Color);
    NcRect(G,X+Inset,Y+H-1-I,W-Inset*2,1,Color);
  }
}
static VOID NcCard(NC_SERVER_GUI *G,INT32 X,INT32 Y,INT32 W,INT32 H)
{
  if(W<=8 || H<=8) return;
  NcRoundRect(G,X+1,Y+4,W,H,12,NC_SHADOW);
  NcRoundRect(G,X,Y,W,H,12,NC_BORDER);
  NcRoundRect(G,X+1,Y+1,W-2,H-2,11,NC_SURFACE);
  NcRect(G,X+15,Y+1,W-30,1,NC_HOVER);
}
static VOID NcBackdrop(NC_SERVER_GUI *G,UINT32 Accent)
{
  INT32 H=(INT32)G->Height,Y;
  /* Eight-row bands: subdued top illumination, never a moving decoration. */
  for(Y=0;Y<H;Y+=8)
  {
    UINT32 Light=Y<300 ? (UINT32)((300-Y)*52/300) : 0u;
    NcRect(G,0,Y,(INT32)G->Width,8,
           NcMix(NC_BG,NcMix(NC_SURFACE,Accent,40u),Light));
  }
  NcRect(G,0,0,(INT32)G->Width,3,Accent);
}
static VOID NcStatusDot(NC_SERVER_GUI *G,INT32 X,INT32 Y,UINT32 Color)
{
  NcRoundRect(G,X-5,Y-5,10,10,5,NcMix(NC_SURFACE,Color,45));
  NcRoundRect(G,X-3,Y-3,6,6,3,Color);
}


static VOID NcBlendPixel(NC_SERVER_GUI *G, INT32 X, INT32 Y,
                         UINT32 C, UINT32 A)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *P;
  if(X<0||Y<0||(UINT32)X>=G->Width||(UINT32)Y>=G->Height) return;
  if(A>256u) A=256u;
  P=&G->Pixels[(UINTN)Y*(UINTN)G->Width+(UINTN)X];
  P->Red=(UINT8)((P->Red*(256u-A)+((C>>16)&255u)*A)>>8);
  P->Green=(UINT8)((P->Green*(256u-A)+((C>>8)&255u)*A)>>8);
  P->Blue=(UINT8)((P->Blue*(256u-A)+(C&255u)*A)>>8);
}

static CONST UINT8 *NcGlyph(CHAR8 Ch)
{
  UINTN I;
  if (Ch >= 'a' && Ch <= 'z') Ch = (CHAR8)(Ch - 'a' + 'A');
  for (I = 0; I < sizeof(mFont)/sizeof(mFont[0]); I++)
    if (mFont[I].C == Ch) return mFont[I].Rows;
  return mFont[sizeof(mFont)/sizeof(mFont[0])-6u].Rows; /* ? */
}
static VOID NcText(NC_SERVER_GUI *G, INT32 X, INT32 Y, INT32 Scale,
                   CONST CHAR8 *Str, UINT32 Color, UINTN Limit)
{
  UINTN I; INT32 Col,Row,DX,DY;
  if (Str == NULL || Scale <= 0) return;
  for (I = 0; I < Limit && Str[I] != '\0'; I++)
  {
    CONST UINT8 *Glyph = NcGlyph(Str[I]);
    INT32 CharX = X + (INT32)I * (6 * Scale);
    if (CharX >= (INT32)G->Width) break;
    for (Row=0; Row<7; Row++)
      for (Col=0; Col<5; Col++)
        if ((Glyph[Row] & (UINT8)(1u<<(4-Col))) != 0u)
        {
          /* One-pixel coverage fringe, only on *empty* neighboring glyph
           * cells. Preserves crisp scale-1 metadata and avoids large fonts
           * looking like square nearest-neighbor pixels. */
          if(Scale>=2)
          {
            if(Col==0 || (Glyph[Row]&(UINT8)(1u<<(5-Col)))==0u)
              for(DY=0;DY<Scale;DY++)
                NcBlendPixel(G,CharX+Col*Scale-1,Y+Row*Scale+DY,Color,60u);
            if(Col==4 || (Glyph[Row]&(UINT8)(1u<<(3-Col)))==0u)
              for(DY=0;DY<Scale;DY++)
                NcBlendPixel(G,CharX+(Col+1)*Scale,Y+Row*Scale+DY,Color,60u);
            if(Row==0 || (Glyph[Row-1]&(UINT8)(1u<<(4-Col)))==0u)
              for(DX=0;DX<Scale;DX++)
                NcBlendPixel(G,CharX+Col*Scale+DX,Y+Row*Scale-1,Color,60u);
            if(Row==6 || (Glyph[Row+1]&(UINT8)(1u<<(4-Col)))==0u)
              for(DX=0;DX<Scale;DX++)
                NcBlendPixel(G,CharX+Col*Scale+DX,Y+(Row+1)*Scale,Color,60u);
          }
          for (DY=0; DY<Scale; DY++)
            for (DX=0; DX<Scale; DX++)
              NcPut(G, CharX + Col*Scale+DX, Y+Row*Scale+DY, Color);
        }
  }
}

static VOID NcTextFit(NC_SERVER_GUI *G,INT32 X,INT32 Y,INT32 Wanted,
                      CONST CHAR8 *S,UINT32 Color,INT32 MaxWidth)
{
  UINTN Len;
  INT32 Scale;
  if(S==NULL || MaxWidth<=0) return;
  Len=AsciiStrLen(S);
  Scale=Wanted;
  if(Scale>1 && Len>(UINTN)(MaxWidth/(6*Scale)))
    Scale=1;
  NcText(G,X,Y,Scale,S,Color,(UINTN)(MaxWidth/(6*Scale)));
}

static VOID NcNumber(CHAR8 *Buf, UINTN Cap, UINT64 N)
{
  CHAR8 Tmp[24]; UINTN Len=0, I;
  if (Buf==NULL || Cap==0) return;
  do { Tmp[Len++] = (CHAR8)('0' + (N%10u)); N/=10u; } while (N!=0 && Len<sizeof(Tmp));
  if (Len >= Cap) Len = Cap-1u;
  for (I=0; I<Len; I++) Buf[I]=Tmp[Len-1u-I];
  Buf[Len]=0;
}
static VOID NcMetric(NC_SERVER_GUI *G, INT32 X, INT32 Y, INT32 W,
                     CONST CHAR8 *Label, UINT64 Value, CONST CHAR8 *Units,
                     UINT32 Accent)
{
  CHAR8 Buf[24];
  NcCard(G,X,Y,W,94);
  NcRoundRect(G,X+14,Y+14,4,22,2,Accent);
  NcTextFit(G,X+28,Y+16,2,Label,NC_MUTED,W-40);
  NcNumber(Buf,sizeof(Buf),Value);
  NcText(G,X+16,Y+45,2,Buf,NC_TEXT,12);
  NcText(G,X+W-72,Y+65,1,Units,Accent,10);
}
static VOID NcLine(NC_SERVER_GUI *G, INT32 X1,INT32 Y1,INT32 X2,INT32 Y2,UINT32 C)
{
  INT32 Dx = X2>X1 ? X2-X1 : X1-X2;
  INT32 Dy = Y2>Y1 ? Y1-Y2 : Y2-Y1;
  INT32 Sx = X1<X2 ? 1:-1, Sy=Y1<Y2 ? 1:-1, Err=Dx+Dy;
  for (;;)
  {
    INT32 E2;
    NcPut(G,X1,Y1,C);
    if (X1==X2 && Y1==Y2) break;
    E2=2*Err;
    if (E2>=Dy) { Err+=Dy; X1+=Sx; }
    if (E2<=Dx) { Err+=Dx; Y1+=Sy; }
  }
}
static VOID NcIpString(CHAR8 *Out, UINTN Cap, UINT32 IP)
{
  UINTN O=0,I; CHAR8 Buf[24]; UINT32 Octets[4] = {
    (IP>>24)&255u,(IP>>16)&255u,(IP>>8)&255u,IP&255u
  };
  if (Cap == 0) return;
  for (I=0; I<4; I++)
  {
    UINTN J;
    NcNumber(Buf,sizeof(Buf),Octets[I]);
    for (J=0; Buf[J] && O+1u<Cap; J++) Out[O++]=Buf[J];
    if (I!=3u && O+1u<Cap) Out[O++]='.';
  }
  Out[O]=0;
}
EFI_STATUS NcServerGuiOpen(OUT NC_SERVER_GUI *G)
{
  EFI_STATUS S;
  UINTN Count;
  if (G==NULL) return EFI_INVALID_PARAMETER;
  ZeroMem(G,sizeof(*G));
  S=gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid,NULL,(VOID**)&G->Gop);
  if (EFI_ERROR(S) || G->Gop==NULL || G->Gop->Mode==NULL ||
      G->Gop->Mode->Info==NULL || G->Gop->Blt==NULL)
    return EFI_UNSUPPORTED;
  G->Width=G->Gop->Mode->Info->HorizontalResolution;
  G->Height=G->Gop->Mode->Info->VerticalResolution;
  if (!NcGuiValidSurface(G->Width,G->Height)) return EFI_UNSUPPORTED;
  Count=(UINTN)G->Width*(UINTN)G->Height;
  if (Count > (~(UINTN)0) / sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL))
    return EFI_OUT_OF_RESOURCES;
  G->Pixels=AllocateZeroPool(Count*sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (G->Pixels==NULL) return EFI_OUT_OF_RESOURCES;
  /* Second buffer is an optimization, never a requirement. Low-memory
   * firmware simply receives full-screen GOP BLTs as before. */
  G->PresentedPixels=AllocatePool(Count*sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  G->PresentedValid=FALSE;
  G->NavFromY=115u;
  G->NavToY=115u;
  /* Keyboard-only policy: don't poll vendor HID firmware drivers from
   * the 1ms PXE/network main loop. No pointer is required or sampled. */
  G->Pointer=NULL;G->Touch=NULL;
  G->MouseX=0u;G->MouseY=0u;
  G->Enabled=TRUE;
  return EFI_SUCCESS;
}
VOID NcServerGuiClose(IN OUT NC_SERVER_GUI *G)
{
  if (G==NULL) return;
  G->Enabled=FALSE;
  if (G->PresentedPixels!=NULL) FreePool(G->PresentedPixels);
  if (G->Pixels!=NULL) FreePool(G->Pixels);
  ZeroMem(G,sizeof(*G));
}

/* Presentation is exact (CompareMem), not lossy hashing. All BLT operations
 * use the correct full-frame Delta. No allocations or timers during render.
 * A rejected partial BLT immediately retries as a full frame. */
STATIC EFI_STATUS NcGuiPresent(NC_SERVER_GUI *G)
{
  UINT8 Changed[NC_GUI_DAMAGE_MAX_BANDS];
  UINT32 N,I;
  UINTN Pitch,Bytes;
  EFI_STATUS S=EFI_SUCCESS;
  NC_GUI_DAMAGE_PLAN Plan;
  if(G==NULL || G->Gop==NULL || G->Pixels==NULL) return EFI_NOT_READY;
  Pitch=(UINTN)G->Width*sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  Bytes=Pitch*(UINTN)G->Height;
  N=(G->Height+NC_GUI_DAMAGE_BAND_ROWS-1u)/NC_GUI_DAMAGE_BAND_ROWS;
  ZeroMem(Changed,sizeof(Changed));
  /* Text-mode Print() can update the UEFI console *behind* GOP without
   * notifying this renderer. Periodically reassert the full known-good
   * framebuffer even if an otherwise identical frame was requested. */
  if((G->RenderedFrames+G->SkippedFrames)%16u==0u)
    G->PresentedValid=FALSE;
  if(G->PresentedPixels!=NULL && G->PresentedValid)
  {
    for(I=0u;I<N;I++)
    {
      UINTN Y=(UINTN)I*NC_GUI_DAMAGE_BAND_ROWS;
      UINTN Rows=(UINTN)G->Height-Y;
      if(Rows>NC_GUI_DAMAGE_BAND_ROWS) Rows=NC_GUI_DAMAGE_BAND_ROWS;
      Changed[I]=(UINT8)(CompareMem(
        (CONST UINT8*)G->Pixels+Y*Pitch,
        (CONST UINT8*)G->PresentedPixels+Y*Pitch,
        Rows*Pitch)!=0);
    }
  }
  Plan=NcGuiPlanDamage(Changed,N,G->Height,G->PresentedValid);
  G->LastBlitCalls=0u;G->LastBlitRows=0u;
  if(!Plan.Changed)
  {
    G->SkippedFrames++;
    return EFI_SUCCESS;
  }
  if(G->PresentedPixels==NULL) Plan.Full=TRUE;
  if(!Plan.Full)
  {
    for(I=0u;I<Plan.Count;I++)
    {
      S=G->Gop->Blt(G->Gop,G->Pixels,EfiBltBufferToVideo,
                    0,Plan.Start[I],0,Plan.Start[I],
                    G->Width,Plan.Rows[I],Pitch);
      if(EFI_ERROR(S)) break;
      G->LastBlitCalls++;
      G->LastBlitRows+=Plan.Rows[I];
    }
    if(EFI_ERROR(S))
    {
      /* Invalidating the history is essential on partial-GOP failure;
       * otherwise a later skip could leave genuinely stale screen pixels. */
      G->PresentedValid=FALSE;
      Plan.Full=TRUE;
    }
  }
  if(Plan.Full)
  {
    S=G->Gop->Blt(G->Gop,G->Pixels,EfiBltBufferToVideo,
                  0,0,0,0,G->Width,G->Height,Pitch);
    if(EFI_ERROR(S))
    {
      G->PresentedValid=FALSE;
      return S;
    }
    G->LastBlitCalls++;
    G->LastBlitRows=G->Height;
  }
  if(G->PresentedPixels!=NULL)
  {
    CopyMem(G->PresentedPixels,G->Pixels,Bytes);
    G->PresentedValid=TRUE;
  }
  G->RenderedFrames++;
  return EFI_SUCCESS;
}
VOID NcServerGuiSetTab(IN OUT NC_SERVER_GUI *G, IN UINT32 Tab)
{
  if(G==NULL || Tab>4u || Tab==G->Tab) return;
  /* The position moves over four nonblocking 70ms main-loop ticks. */
  G->NavFromY=G->NavAnimating ?
    (UINT32)((INT32)G->NavFromY+
        (((INT32)G->NavToY-(INT32)G->NavFromY)*
         (INT32)NcGuiSmoothStep100(G->NavStep,4u))/100) :
    (123u+44u*G->Tab-8u);
  G->NavToY=123u+44u*Tab-8u;
  G->Tab=Tab;
  G->NavStep=G->ReducedMotion?4u:0u;
  G->NavAnimating=(BOOLEAN)!G->ReducedMotion;
}
BOOLEAN NcServerGuiHasMotion(IN CONST NC_SERVER_GUI *G)
{
  return (BOOLEAN)(G!=NULL && G->Enabled && G->NavAnimating);
}

static VOID NcGraph(NC_SERVER_GUI *G, INT32 X, INT32 Y, INT32 W, INT32 H)
{
  UINT32 K, MaxRate=1u; INT32 LastX=0,LastY=0;
  if (G->HistoryCount<2u) return;
  for (K=0;K<G->HistoryCount;K++)
  {
    UINT32 V=G->Rates[(G->HistoryIndex+NC_GUI_GRAPH_SAMPLES-G->HistoryCount+K)%NC_GUI_GRAPH_SAMPLES];
    if (V>MaxRate) MaxRate=V;
  }
  for (K=0;K<G->HistoryCount;K++)
  {
    UINT32 V=G->Rates[(G->HistoryIndex+NC_GUI_GRAPH_SAMPLES-G->HistoryCount+K)%NC_GUI_GRAPH_SAMPLES];
    INT32 Px=X+(INT32)((UINT64)K*(UINT64)(W-1)/(NC_GUI_GRAPH_SAMPLES-1u));
    INT32 Py=Y+H-1-(INT32)((UINT64)V*(UINT64)(H-6)/(UINT64)MaxRate);
    if (K!=0u) NcLine(G,LastX,LastY,Px,Py,NC_CYAN);
    LastX=Px;LastY=Py;
  }
}

/* Each tab renders only live server facts. No controls here can launch a
 * destructive write or change the data source. */
STATIC VOID NcGuiValue(NC_SERVER_GUI *G, INT32 X, INT32 Y,
                       CONST CHAR8 *Name, UINT64 Value, UINT32 Accent)
{
  CHAR8 Buf[24];
  NcText(G,X,Y,1,Name,NC_MUTED,36);
  NcNumber(Buf,sizeof(Buf),Value);
  NcText(G,X+175,Y,1,Buf,Accent,16);
}
STATIC VOID NcGuiCatalog(NC_SERVER_GUI *G, CONST NC_GUI_SNAPSHOT *S,
                         INT32 X, INT32 Y, INT32 W, INT32 H)
{
  UINT32 Page=NcGuiClampPage(G->Page,S->ImageCount);
  UINTN I;
  INT32 Step=(H-101)/8;
  CHAR8 Num[24];
  if(Step<12) Step=12;
  if(Step>24) Step=24;
  NcCard(G,X,Y,W,H);
  NcOutline(G,X,Y,W,H,NC_BORDER);
  NcTextFit(G,X+12,Y+10,2,"IMAGE LIBRARY - READ ONLY",NC_TEXT,W-25);
  NcText(G,X+12,Y+30,1,"METADATA ONLY: NO SHA256 VERIFICATION",NC_AMBER,45);
  NcText(G,X+12,Y+48,1,"FILE",NC_MUTED,8);
  NcText(G,X+W/2,Y+48,1,"FIRST MIB",NC_MUTED,15);
  NcText(G,X+(W*3)/4,Y+48,1,"EXPANDED MIB",NC_MUTED,18);
  if(S->ImageCount==0u) NcText(G,X+12,Y+79,1,"NO IMAGE FOUND IN ROOT",NC_AMBER,40);
  for(I=0u;I<NC_GUI_MAX_VISIBLE;I++)
  {
    UINT32 Index=Page*NC_GUI_MAX_VISIBLE+(UINT32)I;
    CONST NC_GUI_IMAGE *Entry;
    INT32 Row=Y+67+(INT32)I*Step;
    if(Index>=S->ImageCount || Row+10>=Y+H-23) break;
    Entry=&S->Images[Index];
    if(Entry->Selected)
      NcRoundRect(G,X+8,Row-3,W-16,Step-1,5,NC_SURFACE2);
    NcText(G,X+13,Row,1,Entry->Name,Entry->Selected?NC_CYAN:NC_TEXT,
           (UINTN)(W>250?(W/2-26)/6:20));
    NcNumber(Num,sizeof(Num),Entry->FirstPartBytes>>20);
    NcText(G,X+W/2,Row,1,Num,NC_MUTED,13);
    if(Entry->MetadataOk)
    {
      NcNumber(Num,sizeof(Num),Entry->ExpandedBytes>>20);
      NcText(G,X+(W*3)/4,Row,1,Num,NC_GREEN,14);
    }
    else
      NcText(G,X+(W*3)/4,Row,1,"INVALID",NC_RED,10);
  }
  if(S->CatalogTruncated)
    NcText(G,X+12,Y+H-16,1,"CATALOG LIMIT REACHED - SEE CLI",NC_AMBER,42);
  else
    NcText(G,X+12,Y+H-16,1,"METADATA SIZES / NOT DISK UTILIZATION",NC_MUTED,46);
}
STATIC VOID NcGuiNetworkPanel(NC_SERVER_GUI *G, CONST NC_GUI_SNAPSHOT *S,
                              INT32 X, INT32 Y, INT32 W, INT32 H)
{
  NcCard(G,X,Y,W,H);
  NcTextFit(G,X+16,Y+12,2,"PXE NETWORK / REAL COUNTERS",NC_TEXT,W-30);
  NcGuiValue(G,X+20,Y+51,"DHCP RX",S->DhcpRequests,NC_CYAN);
  NcGuiValue(G,X+20,Y+75,"DHCP OFFERS",S->DhcpOffers,NC_CYAN);
  NcGuiValue(G,X+20,Y+99,"PROXY REQUESTS",S->ProxyRequests,NC_CYAN);
  NcGuiValue(G,X+20,Y+123,"TFTP RRQ",S->TftpRequests,NC_CYAN);
  NcGuiValue(G,X+W/2,Y+51,"TFTP COMPLETE",S->TftpDone,NC_GREEN);
  NcGuiValue(G,X+W/2,Y+75,"TFTP ERRORS",S->TftpErrors,NC_AMBER);
  NcGuiValue(G,X+W/2,Y+99,"NACK RX",S->NackRequests,NC_AMBER);
  NcGuiValue(G,X+W/2,Y+123,"CACHE MISS",S->NackCacheMiss,NC_RED);
  NcGuiValue(G,X+20,Y+147,"REAL TX KIB/S",S->RealWireKiBps,NC_GREEN);
  NcGuiValue(G,X+W/2,Y+147,"PACER KBPS",S->FlowKbps,NC_AMBER);
  NcText(G,X+20,Y+H-25,1,"PXE SERVICES CONTINUE WHILE UI IS OPEN",NC_MUTED,58);
}
STATIC VOID NcGuiOperationsPanel(NC_SERVER_GUI *G, CONST NC_GUI_SNAPSHOT *S,
                                 INT32 X, INT32 Y, INT32 W, INT32 H)
{
  NcCard(G,X,Y,W,H);
  NcTextFit(G,X+16,Y+12,2,"OPERATIONS / CONTROL POLICY",NC_TEXT,W-30);
  NcText(G,X+16,Y+47,1,"SOURCE HASH POLICY",NC_MUTED,32);
  NcText(G,X+248,Y+47,1,S->VerifySource?"VERIFY":"FAST",S->VerifySource?NC_GREEN:NC_AMBER,18);
  NcText(G,X+16,Y+73,1,"MULTICAST SEND",NC_MUTED,32);
  NcText(G,X+248,Y+73,1,S->Sending?"ACTIVE":S->Preflight?"HASHING":"IDLE",S->Sending?NC_GREEN:NC_AMBER,18);
  NcGuiValue(G,X+16,Y+100,"REQUIRED READY",S->Required,NC_CYAN);
  NcGuiValue(G,X+16,Y+123,"ACTIVE READY",S->Ready,S->Ready>=S->Required?NC_GREEN:NC_AMBER);
  NcGuiValue(G,X+16,Y+146,"RETRANSMITTED",S->RetxPackets,NC_AMBER);
  NcText(G,X+16,Y+H-40,1,"S = EXISTING READY-GATED SEND  /  N = COHORT",NC_TEXT,68);
  NcText(G,X+16,Y+H-24,1,"FLUSHED != VERIFIED. NO ONE-CLICK CLONE.",NC_AMBER,60);
}


/* Always present: a single context-sensitive fixed position key strip.
 * All command labels are produced from the host-tested NcGuiContextCommands
 * mapping, not a decorative list that might disagree with actual controls. */
STATIC VOID NcGuiCommandBar(NC_SERVER_GUI *G, NC_GUI_SCOPE Scope,
                           UINT32 Choices, UINT32 Ready, UINT32 Required,
                           UINT32 Accent)
{
  NC_GUI_COMMAND Actions[NC_GUI_COMMAND_CAP];
  UINTN Count = NcGuiContextCommands(Scope,Choices,Ready,Required,Actions);
  UINTN I;
  INT32 W=(INT32)G->Width,H=(INT32)G->Height;
  INT32 Slot,Cols,BaseX,Row,Y,CardWidth,KeyW;
  NcRect(G,0,H-108,W,108,NC_SHADOW);
  NcRect(G,0,H-108,W,2,NcMix(NC_BORDER,Accent,90u));
  NcText(G,24,H-99,1,"ACTIVE KEYS",NC_TEXT,28);
  NcStatusDot(G,W-27,H-91,Accent);
  for(I=0u;I<Count;I++)
  {
    Row=(INT32)(I/5u);
    Cols=(INT32)((Count-(UINTN)Row*5u)>5u ? 5u : (Count-(UINTN)Row*5u));
    Slot=(INT32)(I%5u);
    CardWidth=(W-48-(Cols-1)*9)/Cols;
    BaseX=24+Slot*(CardWidth+9);
    Y=H-78+Row*35;
    NcRoundRect(G,BaseX,Y,CardWidth,30,7,
                Actions[I].Enabled?NC_HOVER:NC_SURFACE);
    NcRoundRect(G,BaseX+1,Y+1,CardWidth-2,28,6,
                Actions[I].Enabled?NC_SURFACE2:NC_BG);
    KeyW=(INT32)AsciiStrLen(Actions[I].Key)*6+16;
    if(KeyW>CardWidth/2) KeyW=CardWidth/2;
    NcRoundRect(G,BaseX+4,Y+4,KeyW,22,5,
                Actions[I].Enabled?Accent:NC_BORDER);
    NcText(G,BaseX+12,Y+11,1,Actions[I].Key,
           Actions[I].Enabled?NC_BG:NC_MUTED,(UINTN)((KeyW-8)/6));
    NcText(G,BaseX+KeyW+10,Y+11,1,Actions[I].Label,
           Actions[I].Enabled?NC_TEXT:NC_MUTED,
           (UINTN)((CardWidth-KeyW-14)/6));
  }
}
static VOID NcGuiThinBar(NC_SERVER_GUI *G,INT32 X,INT32 Y,INT32 W,
                         UINT32 Percent,UINT32 Accent)
{
  NcRoundRect(G,X,Y,W,12,6,NC_BORDER);
  if(Percent!=0u)
  {
    INT32 Filled=(INT32)((UINT64)W*NcGuiBoundPercent(Percent)/100ull);
    if(Filled<4) Filled=4;
    NcRoundRect(G,X,Y,Filled,12,6,Accent);
  }
}
EFI_STATUS NcGuiRenderOperator(NC_SERVER_GUI *G,
                                CONST NC_GUI_FLOW_SCREEN *S)
{
  UINT32 I,Shown,Progress;
  INT32 W,H,X,PanelW,PanelY,RowY,RowH;
  UINT32 Accent=S!=NULL && S->Scope==NcGuiScopeAuthorize ?
                NC_RED : (S!=NULL && S->IsServer ? NC_CYAN : NC_VIOLET);
  CHAR8 Num[24];
  if(G==NULL||S==NULL||!G->Enabled||G->Pixels==NULL) return EFI_NOT_READY;
  W=(INT32)G->Width;H=(INT32)G->Height;
  NcBackdrop(G,Accent);
  NcRoundRect(G,22,27,6,47,3,Accent);
  NcText(G,43,24,2,
         S->Scope==NcGuiScopeLauncher?"TITAN / NETCLONE":
         S->IsServer?"TITAN / SERVER":"TITAN / CLIENT",NC_TEXT,28);
  NcText(G,44,56,1,S->Scope==NcGuiScopeLauncher ?
          "BOOT / SELECT ROLE" :
          S->IsServer?"SERVER / SOURCE AND SAFETY":
                      "CLIENT / CAPTURE AND RESTORE",NC_MUTED,50);
  NcRoundRect(G,W-150,24,121,29,9,NC_SURFACE2);
  NcText(G,W-139,33,1,S->Scope==NcGuiScopeLauncher?"BOOT MODE":"KEYBOARD",Accent,20);
  X=28;PanelW=W-56;PanelY=103;
  NcCard(G,X,PanelY,PanelW,H-PanelY-129);
  NcText(G,X+24,PanelY+19,3,S->Title?S->Title:"SELECT ACTION",NC_TEXT,40);
  NcTextFit(G,X+24,PanelY+54,2,S->Subtitle?S->Subtitle:"",
            Accent,PanelW-50);
  if(S->Description && S->Description[0]!=0)
    NcTextFit(G,X+24,PanelY+75,2,S->Description,
              S->Warning?NC_AMBER:NC_MUTED,PanelW-50);
  RowY=PanelY+105;
  Shown=S->ItemCount>10u?10u:S->ItemCount;
  RowH=(INT32)NcGuiFitChoiceRowHeight(G->Height,Shown);
  for(I=0;I<Shown;I++)
  {
    INT32 Y=RowY+(INT32)I*RowH;
    const NC_GUI_FLOW_ITEM *E=&S->Items[I];
    CHAR8 Index[4];
    if(Y+RowH>H-125) break;
    Index[0]=(CHAR8)NcGuiChoiceDisplayKey(S->Scope,I);Index[1]=0;
    NcRoundRect(G,X+20,Y,PanelW-40,RowH-4,7,
                (I&1u)?NC_SURFACE:NC_SURFACE2);
    NcRoundRect(G,X+26,Y+7,24,22,5,NcMix(NC_BORDER,Accent,65u));
    NcText(G,X+35,Y+13,1,Index,NC_TEXT,2);
    NcTextFit(G,X+62,Y+(RowH<=30?2:6),RowH>=42?2:1,
              E->Title,NC_TEXT,PanelW-260);
    NcTextFit(G,X+62,Y+(RowH<=30?15:RowH>=42?26:20),1,
              E->Description,NC_MUTED,PanelW-240);
    NcText(G,X+PanelW-154,Y+(RowH<=30?2:7),1,E->Meta,Accent,24);
  }
  if(S->TotalBytes!=0ull)
  {
    INT32 PBarY=H-168;
    Progress=NcGuiPercent(S->CommittedBytes,S->TotalBytes);
    NcRoundRect(G,X+25,PBarY-28,PanelW-50,58,10,NC_SURFACE2);
    NcText(G,X+38,PBarY-17,1,
           S->Scope==NcGuiScopeClientCopy?"COPY BYTES PROCESSED / FLUSH PENDING":
                                            "DISK WRITES RETURNED",
           NC_MUTED,42);
    NcGuiThinBar(G,X+38,PBarY+2,PanelW-150,Progress,Accent);
    NcNumber(Num,sizeof(Num),Progress);
    NcText(G,X+PanelW-92,PBarY,2,Num,NC_TEXT,6);
    NcText(G,X+PanelW-50,PBarY+5,1,"%",Accent,2);
  }
  NcGuiCommandBar(G,S->Scope,S->ItemCount,0u,0u,Accent);
  return NcGuiPresent(G);
}


EFI_STATUS NcServerGuiRender(IN OUT NC_SERVER_GUI *G, IN CONST NC_GUI_SNAPSHOT *S)
{
  INT32 W,H,BX,BW,CardW,TableW,TX,TY,Rows,Row,ChartY;
  BOOLEAN Compact;
  UINT32 Count,Page;
  CHAR8 Num[24],Ip[20];
  UINTN I;
  if (G==NULL || S==NULL || !G->Enabled || G->Pixels==NULL)
    return EFI_NOT_READY;
  W=(INT32)G->Width; H=(INT32)G->Height;
  BX=206; BW=W-BX-22; CardW=(BW-24)/3;
  TableW=BW*2/3; if (TableW < 380) TableW=380;
  NcBackdrop(G,NC_CYAN);
  NcRoundRect(G,8,8,180,H-124,13,NC_SURFACE);
  NcRect(G,188,20,1,H-152,NC_BORDER);
  NcText(G,22,28,3,"TITAN",NC_TEXT,10);
  NcText(G,22,62,1,"EFI / NETCLONE",NC_CYAN,20);
  NcRect(G,16,98,156,1,NC_BORDER);
  {
    static const CHAR8 *Tabs[]={"OVERVIEW","FLEET","NETWORK","IMAGES","OPERATIONS"};
    for(I=0;I<5;I++)
    {
      INT32 YY=123+(INT32)I*44;
      if (G->Tab==I) NcRoundRect(G,12,YY-8,164,35,8,NC_SURFACE2);
      NcText(G,20,YY,1,(I==0u?"1":I==1u?"2":I==2u?"3":I==3u?"4":"5"),
             G->Tab==I?NC_CYAN:NC_MUTED,2);
      NcText(G,39,YY,2,Tabs[I],G->Tab==I?NC_TEXT:NC_MUTED,12);
    }
    {
      INT32 Pos=(INT32)G->NavToY;
      if(G->ReducedMotion)
      {
        G->NavAnimating=FALSE;
        G->NavStep=4u;
      }
      if(G->NavAnimating)
      {
        UINT32 P;
        if(G->NavStep<4u) G->NavStep++;
        P=NcGuiSmoothStep100(G->NavStep,4u);
        Pos=(INT32)G->NavFromY+
             (((INT32)G->NavToY-(INT32)G->NavFromY)*(INT32)P)/100;
        if(G->NavStep>=4u) G->NavAnimating=FALSE;
      }
      NcRoundRect(G,12,Pos,4,35,2,NC_CYAN);
    }
  }
  NcText(G,22,H-162,1,"SYSTEM",NC_MUTED,10);
  NcStatusDot(G,28,H-136,S->TransferFailed?NC_RED:
              S->Sending?NC_CYAN:(S->Ready>=S->Required?NC_GREEN:NC_AMBER));
  NcText(G,41,H-140,1,S->TransferFailed?"TX FAILED":
           S->Sending?"STREAMING":
           (S->Ready>=S->Required?"READY":"AWAITING READY"),
           NC_TEXT,22);
  NcText(G,BX,22,2,"SERVER OPERATIONS",NC_TEXT,32);
  NcTextFit(G,BX,52,2,"UEFI NATIVE  /  ISOLATED LAN  /  PXE",
            NC_MUTED,BW-178);
  NcRoundRect(G,W-178,21,154,26,9,
              S->TransferFailed?NC_RED:S->Sending?NC_CYAN:(S->Preflight?NC_AMBER:NC_SURFACE2));
  NcText(G,W-167,29,1,S->TransferFailed?"TX FAILED":
          S->Sending?"STREAMING":S->Preflight?"HASHING":"STANDBY",
          S->TransferFailed||S->Sending||S->Preflight?NC_BG:NC_TEXT,20);
  NcMetric(G,BX,88,CardW,S->Sending?"NEXT WAVE":"RECEIVERS READY",
            S->Sending?S->WaitingCount:S->Ready,"NODES",NC_CYAN);
  NcMetric(G,BX+CardW+12,88,CardW,"REAL TX",S->RealWireKiBps,"KIB/S",NC_GREEN);
  NcMetric(G,BX+2*(CardW+12),88,CardW,"DATA TX",S->WireBytes>>20,"MIB",NC_AMBER);
  NcRoundRect(G,BX,198,BW,30,8,NC_SURFACE);
  NcText(G,BX+12,208,1,"IMAGE",NC_CYAN,8);
  NcText(G,BX+64,208,1,S->ImageName[0]?S->ImageName:"NOT SELECTED",NC_TEXT,(UINTN)(BW>160?(BW-80)/6:10));
  Compact=(BOOLEAN)(H<720);
  TY=240; ChartY=Compact?H-150:H-237;
  if(G->Tab<=1u)
  {
    NcCard(G,BX,TY,TableW,ChartY-TY-10);
    NcText(G,BX+14,TY+14,2,"FLEET / DISK COMMIT",NC_TEXT,35);
    Count = S->FleetCount > NC_GUI_MAX_STATIONS ? NC_GUI_MAX_STATIONS : S->FleetCount;
    Page=NcGuiClampPage(G->Page,Count);
    NcNumber(Num,sizeof(Num),(UINT64)(Page+1u));
    NcText(G,BX+TableW-98,TY+14,1,"PAGE",NC_MUTED,5);
    NcText(G,BX+TableW-58,TY+14,1,Num,NC_CYAN,3);
    NcText(G,BX+TableW-37,TY+14,1,"< >",NC_MUTED,4);
    NcRect(G,BX+12,TY+38,TableW-24,1,NC_BORDER);
    NcText(G,BX+16,TY+49,1,"CLIENT IP",NC_MUTED,16);
    NcText(G,BX+TableW-142,TY+49,1,"PROGRESS",NC_MUTED,16);
    /* 800x600 must show all eight fleet entries on each page. */
    Rows=(ChartY-TY-72)/17;
    if(Rows>8) Rows=8;
    if(Rows<1) Rows=1;
    for(Row=0;Row<Rows;Row++)
    {
      UINT32 Idx=(UINT32)Page*NC_GUI_MAX_VISIBLE+(UINT32)Row;
      CONST NC_GUI_STATION *P;
      INT32 Y=TY+65+Row*17, BarX=BX+TableW-146;
      UINT32 Percent,Accent;
      if(Idx>=Count) break;
      P=&S->Fleet[Idx];
      NcIpString(Ip,sizeof(Ip),P->Ipv4);
      Percent=NcGuiBoundPercent(P->Percent);
      Accent=P->Stage==NC_GUI_STAGE_FLUSHED?NC_GREEN:
             P->Stage==NC_GUI_STAGE_UNCONFIRMED?NC_RED:
             P->Stage==NC_GUI_STAGE_STALE?NC_RED:
             P->Stage==NC_GUI_STAGE_WRITING?NC_CYAN:NC_AMBER;
      NcText(G,BX+15,Y,1,Ip,NC_TEXT,19);
      NcRoundRect(G,BarX,Y+1,82,9,4,NC_BORDER);
      if(Percent!=0u)
        NcRoundRect(G,BarX,Y+1,(INT32)(82u*Percent/100u),9,4,Accent);
      NcNumber(Num,sizeof(Num),Percent);
      NcText(G,BarX+89,Y,1,Num,Accent,3);
      NcText(G,BX+15,Y+8,1,P->Name[0]?P->Name:"UNNAMED",NC_CYAN,15);
      NcText(G,BX+114,Y+8,1,P->Stage==NC_GUI_STAGE_FLUSHED?"FLUSHED":
            P->Stage==NC_GUI_STAGE_UNCONFIRMED?"UNCONFIRMED":
            P->Stage==NC_GUI_STAGE_STALE?"STALE":
            P->Stage==NC_GUI_STAGE_WRITING?"WRITING":"WAITING",NC_MUTED,12);
    }
    TX=BX+TableW+12;
    NcCard(G,TX,TY,BW-TableW-12,ChartY-TY-10);
    NcText(G,TX+11,TY+15,1,"TRANSFER HEALTH",NC_TEXT,24);
    NcText(G,TX+11,TY+48,1,"REQUIRED",NC_MUTED,12);
    NcNumber(Num,sizeof(Num),S->Required);
    NcText(G,TX+11,TY+62,2,Num,NC_TEXT,9);
    NcText(G,TX+11,TY+101,1,"RAM PRESSURE",NC_MUTED,17);
    NcGuiThinBar(G,TX+11,TY+117,BW-TableW-34,
                 S->PeakBufferPct,S->PeakBufferPct>85?NC_RED:NC_GREEN);
    NcText(G,TX+11,TY+145,1,"NACK REQUESTS",NC_MUTED,19);
    NcNumber(Num,sizeof(Num),S->NackRequests);
    NcText(G,TX+11,TY+161,2,Num,NC_AMBER,12);
    NcText(G,TX+11,TY+197,1,"FLUSH IS NOT",NC_MUTED,21);
    NcText(G,TX+11,TY+212,1,"SHA VERIFIED",NC_MUTED,21);
    /* This is the active governor state, not a theoretical link speed.
     * Show it directly in GOP: operator need not interrupt a 20-hour run
     * or depend on UEFI keyboard support to diagnose the 20ms clamp. */
    if(ChartY-TY-10>=360)
    {
      INT32 Half=(BW-TableW-12)/2;
      NcText(G,TX+11,TY+239,1,"GOV DELAY US",NC_MUTED,20);
      NcNumber(Num,sizeof(Num),S->GovDelayUs);
      NcText(G,TX+11,TY+254,2,Num,
             S->GovDelayUs>=20000u?NC_RED:NC_GREEN,12);
      NcText(G,TX+Half,TY+239,1,"BURST",NC_MUTED,9);
      NcNumber(Num,sizeof(Num),S->GovBurst);
      NcText(G,TX+Half,TY+254,2,Num,NC_TEXT,9);
      NcText(G,TX+11,TY+280,1,"FRESH PEERS",NC_MUTED,20);
      NcNumber(Num,sizeof(Num),S->GovReporting);
      NcText(G,TX+11,TY+296,2,Num,NC_TEXT,10);
      NcText(G,TX+Half,TY+280,1,"STALE",NC_MUTED,9);
      NcNumber(Num,sizeof(Num),S->StaleClients);
      NcText(G,TX+Half,TY+296,2,Num,
             S->StaleClients?NC_RED:NC_GREEN,10);
      NcText(G,TX+11,TY+325,1,"NACK / SECOND",NC_MUTED,22);
      NcNumber(Num,sizeof(Num),S->NacksPerSec);
      NcText(G,TX+11,TY+340,2,Num,NC_AMBER,12);
      NcText(G,TX+Half,TY+325,1,"CACHE MISS/S",NC_MUTED,18);
      NcNumber(Num,sizeof(Num),S->CacheMissPerSec);
      NcText(G,TX+Half,TY+340,2,Num,NC_RED,10);
      if(ChartY-TY-10>=425)
      {
        NcText(G,TX+11,TY+366,1,"REPEAT NACKS",NC_MUTED,22);
        NcNumber(Num,sizeof(Num),S->RepeatedNacks);
        NcText(G,TX+11,TY+380,2,Num,NC_AMBER,13);
        NcText(G,TX+Half,TY+366,1,"LOSS /1000",NC_MUTED,18);
        NcNumber(Num,sizeof(Num),S->WorstLossPm);
        NcText(G,TX+Half,TY+380,2,Num,NC_TEXT,10);
      }
    }
    if(!Compact)
    {
      NcCard(G,BX,ChartY+8,BW,83);
      NcText(G,BX+12,ChartY+17,1,"PACING ESTIMATE / KBPS",NC_MUTED,39);
    }
    G->Rates[G->HistoryIndex]=S->FlowKbps;
    G->HistoryIndex=(G->HistoryIndex+1u)%NC_GUI_GRAPH_SAMPLES;
    if(G->HistoryCount<NC_GUI_GRAPH_SAMPLES) G->HistoryCount++;
    if(!Compact) NcGraph(G,BX+18,ChartY+36,BW-36,43);

  }
  else if(G->Tab==2u)
    NcGuiNetworkPanel(G,S,BX,TY,BW,H-TY-161);
  else if(G->Tab==3u)
    NcGuiCatalog(G,S,BX,TY,BW,H-TY-161);
  else
    NcGuiOperationsPanel(G,S,BX,TY,BW,H-TY-161);
  if (S->EditingCount)
  {
    CHAR8 Value[24];
    INT32 CX=BX+BW/6, CY=TY+20, CW=BW*2/3, CH=160;
    NcRoundRect(G,CX+3,CY+7,CW,CH,14,NC_SHADOW);
    NcRoundRect(G,CX,CY,CW,CH,14,NC_CYAN);
    NcRoundRect(G,CX+1,CY+1,CW-2,CH-2,13,NC_SURFACE2);
    NcText(G,CX+18,CY+18,2,"REQUIRED CLIENTS",NC_TEXT,29);
    NcText(G,CX+18,CY+55,1,"TYPE 1..128  /  ENTER TO APPLY",NC_CYAN,48);
    NcText(G,CX+18,CY+75,1,"ESC CANCELS WITHOUT CHANGING COHORT",NC_MUTED,52);
    NcNumber(Value,sizeof(Value),S->ProposedCount);
    NcText(G,CX+20,CY+102,3,Value,NC_TEXT,8);
  }
  NcText(G,BX,H-130,1,"LIVE STATUS",NC_CYAN,13);
  NcText(G,BX+92,H-130,1,S->EventText,NC_TEXT,(UINTN)((BW-95)/6));
  NcGuiCommandBar(G,S->Sending?NcGuiScopeServerSending:
                    (S->EditingCount?NcGuiScopeServerCount:NcGuiScopeServerIdle),
                  0u,S->Ready,S->Required,NC_CYAN);
  /* Keyboard-first interface; no mouse is required or shown. */
  return NcGuiPresent(G);
}
NC_GUI_ACTION NcServerGuiPollInput(IN OUT NC_SERVER_GUI *G, IN UINT32 Count)
{
  /* Stateless keyboard-first UI: no vendor mouse driver is touched during
   * receive/READY polling. Key handling remains with NetCloneApp. */
  (VOID)G;
  (VOID)Count;
  return NcGuiNoAction;
}
