/* EDK II storage adapter for the imported NEXT indexed codec.
 * No alternative EFI launcher; all consumers use the existing MP reader. */
#ifndef NETCLONE_INDEXED_READER_H
#define NETCLONE_INDEXED_READER_H
#include "NetCloneIndexedImage.h"
typedef struct {
 EFI_FILE_PROTOCOL *Directory,*Part;
 UINT8 *Index,*Encoded,*Raw;
 UINTN IndexBytes;UINT32 PartNumber;UINT64 PartPosition;
 NC_IX_MANIFEST Manifest;NC_IX_STREAM Stream;
} NC_IX_READER;
static BOOLEAN NcIxManifestPath(CONST CHAR16 *Path){
 STATIC CONST CHAR16 Suffix[]=L"\\manifest.tix";
 UINTN N,M,I;
 if(Path==NULL)return FALSE;
 N=StrLen(Path);M=StrLen(Suffix);
 if(N<=M)return FALSE;
 for(I=0;I<M;I++){
  CHAR16 A=Path[N-M+I];if(A>=L'A'&&A<=L'Z')A=(CHAR16)(A-L'A'+L'a');
  if(A!=Suffix[I])return FALSE;
 }
 return TRUE;
}
static EFI_STATUS NcIxFileInfo(EFI_FILE_PROTOCOL *F,EFI_FILE_INFO **Info){
 UINTN N=0;EFI_STATUS S;*Info=NULL;
 S=F->GetInfo(F,&gEfiFileInfoGuid,&N,NULL);
 if(S!=EFI_BUFFER_TOO_SMALL||N<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16)||N>65536u)
  return EFI_COMPROMISED_DATA;
 *Info=AllocateZeroPool(N);if(!*Info)return EFI_OUT_OF_RESOURCES;
 S=F->GetInfo(F,&gEfiFileInfoGuid,&N,*Info);
 if(EFI_ERROR(S)||N<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16)){
  FreePool(*Info);*Info=NULL;return EFI_ERROR(S)?S:EFI_COMPROMISED_DATA;
 }
 return EFI_SUCCESS;
}
static VOID NcIxPartName(CHAR16 Name[18],UINT32 Part){
 UINTN I;
 CopyMem(Name,L"part-00000000.bin",sizeof(L"part-00000000.bin"));
 for(I=0;I<8u;I++){Name[12u-I]=(CHAR16)(L'0'+Part%10u);Part/=10u;}
}
static EFI_STATUS NcIxCheckPart(EFI_FILE_PROTOCOL *Dir,UINT32 Part,UINT64 Bytes){
 CHAR16 Name[18];EFI_FILE_PROTOCOL *F=NULL;EFI_FILE_INFO *Info=NULL;EFI_STATUS S,C;
 NcIxPartName(Name,Part);S=Dir->Open(Dir,&F,Name,EFI_FILE_MODE_READ,0);
 if(S==EFI_NOT_FOUND&&Bytes==0)return EFI_SUCCESS;
 if(EFI_ERROR(S))return S;
 S=NcIxFileInfo(F,&Info);
 if(!EFI_ERROR(S)&&((Info->Attribute&EFI_FILE_DIRECTORY)||!Bytes||Info->FileSize!=Bytes))S=EFI_COMPROMISED_DATA;
 if(Info)FreePool(Info);
 C=F->Close(F);return EFI_ERROR(S)?S:C;
}
static CHAR16 NcIxLower(CHAR16 C){return C>=L'A'&&C<=L'Z'?(CHAR16)(C-L'A'+L'a'):C;}
static EFI_STATUS NcIxCheckDirectory(EFI_FILE_PROTOCOL *Dir,UINT32 Parts){
 EFI_STATUS S;UINTN N,I,Max,Len,Scanned=0;UINT32 Seen=0;
 /* Aligned storage for variable EFI_FILE_INFO. Directory read never
  * follows an unbounded name, and never silently accepts partial lists. */
 UINT64 Buffer[512];EFI_FILE_INFO *Info=(EFI_FILE_INFO *)Buffer;
 S=Dir->SetPosition(Dir,0);if(EFI_ERROR(S))return S;
 for(;;){
  UINT32 Part=0;
  N=sizeof(Buffer);S=Dir->Read(Dir,&N,Info);
  if(EFI_ERROR(S))return S;
  if(!N)break;
  if(++Scanned>1000000u||N>sizeof(Buffer)||N<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16))return EFI_COMPROMISED_DATA;
  Max=(N-OFFSET_OF(EFI_FILE_INFO,FileName))/sizeof(CHAR16);
  for(Len=0;Len<Max&&Info->FileName[Len];Len++){}
  if(Len==Max)return EFI_COMPROMISED_DATA;
  if(Len<5u||NcIxLower(Info->FileName[0])!=L'p'||NcIxLower(Info->FileName[1])!=L'a'||
     NcIxLower(Info->FileName[2])!=L'r'||NcIxLower(Info->FileName[3])!=L't'||Info->FileName[4]!=L'-')continue;
  if(Len!=17u||(Info->Attribute&EFI_FILE_DIRECTORY))return EFI_COMPROMISED_DATA;
  for(I=5u;I<13u;I++){
   CHAR16 C=Info->FileName[I];if(C<L'0'||C>L'9')return EFI_COMPROMISED_DATA;
   Part=Part*10u+(UINT32)(C-L'0');
  }
  if(Info->FileName[13]!=L'.'||NcIxLower(Info->FileName[14])!=L'b'||
     NcIxLower(Info->FileName[15])!=L'i'||NcIxLower(Info->FileName[16])!=L'n'||
     Part>=Parts)return EFI_COMPROMISED_DATA;
  if(++Seen>Parts)return EFI_COMPROMISED_DATA;
 }
 return Seen==Parts?EFI_SUCCESS:EFI_COMPROMISED_DATA;
}
static VOID NcIxClose(NC_IX_READER *R){
 if(!R)return;
 if(R->Part)(VOID)R->Part->Close(R->Part);
 if(R->Directory)(VOID)R->Directory->Close(R->Directory);
 if(R->Raw)FreePool(R->Raw);
 if(R->Encoded)FreePool(R->Encoded);
 if(R->Index)FreePool(R->Index);
 FreePool(R);
}
static int NcIxLoad(VOID *Context,UINT32 Part,UINT64 Offset,UINT8 *Out,UINTN Bytes){
 NC_IX_READER *R=(NC_IX_READER *)Context;EFI_STATUS S;UINTN N=Bytes;CHAR16 Name[18];
 if(!R->Part||R->PartNumber!=Part){
  if(R->Part){S=R->Part->Close(R->Part);R->Part=NULL;if(EFI_ERROR(S))return -1;}
  NcIxPartName(Name,Part);S=R->Directory->Open(R->Directory,&R->Part,Name,EFI_FILE_MODE_READ,0);
  if(EFI_ERROR(S))return -1;
  R->PartNumber=Part;R->PartPosition=0;
 }
 if(R->PartPosition!=Offset){
  S=R->Part->SetPosition(R->Part,Offset);if(EFI_ERROR(S))return -1;
 }
 S=R->Part->Read(R->Part,&N,Out);
 if(EFI_ERROR(S)||N!=Bytes)return -1;
 R->PartPosition=Offset+Bytes;return 0;
}
static EFI_STATUS NcIxOpen(EFI_FILE_PROTOCOL *Root,CONST CHAR16 *Path,NC_IX_READER **Out){
 NC_IX_READER *R=NULL;EFI_FILE_PROTOCOL *F=NULL;EFI_FILE_INFO *Info=NULL;
 CHAR16 *Parent=NULL;UINTN N,Read;EFI_STATUS S=EFI_COMPROMISED_DATA,C;
 UINT32 Part=0;UINT64 End=0,I;
 *Out=NULL;
 if(!Root||!NcIxManifestPath(Path))return EFI_INVALID_PARAMETER;
 N=StrLen(Path)-StrLen(L"\\manifest.tix");
 if(N>1024u)return EFI_INVALID_PARAMETER;
 Parent=AllocateZeroPool((N+1)*sizeof(CHAR16));R=AllocateZeroPool(sizeof(*R));
 if(!Parent||!R){S=EFI_OUT_OF_RESOURCES;goto Done;}
 CopyMem(Parent,Path,N*sizeof(CHAR16));
 S=Root->Open(Root,&R->Directory,Parent,EFI_FILE_MODE_READ,0);if(EFI_ERROR(S))goto Done;
 S=R->Directory->Open(R->Directory,&F,L"manifest.tix",EFI_FILE_MODE_READ,0);if(EFI_ERROR(S))goto Done;
 S=NcIxFileInfo(F,&Info);if(EFI_ERROR(S))goto Done;
 if((Info->Attribute&EFI_FILE_DIRECTORY)||Info->FileSize<128ull||Info->FileSize>NC_IX_INDEX_MAX+128ull){S=EFI_COMPROMISED_DATA;goto Done;}
 R->IndexBytes=(UINTN)Info->FileSize;R->Index=AllocatePool(R->IndexBytes);
 if(!R->Index){S=EFI_OUT_OF_RESOURCES;goto Done;}
 Read=R->IndexBytes;S=F->Read(F,&Read,R->Index);
 if(EFI_ERROR(S)||Read!=R->IndexBytes||NcIxManifestOpen(&R->Manifest,R->Index,R->IndexBytes)){S=EFI_COMPROMISED_DATA;goto Done;}
 for(I=0;I<R->Manifest.count;I++){
  NC_IX_OBJECT O;
  if(NcIxManifestAt(&R->Manifest,I,&O)){S=EFI_COMPROMISED_DATA;goto Done;}
  if(O.part!=Part){
   S=NcIxCheckPart(R->Directory,Part,End);if(EFI_ERROR(S))goto Done;
   Part=O.part;End=0;
  }
  End=O.offset+O.stored;
 }
 S=NcIxCheckPart(R->Directory,Part,End);if(EFI_ERROR(S))goto Done;
 S=NcIxCheckDirectory(R->Directory,End?Part+1u:0u);if(EFI_ERROR(S))goto Done;
 R->Encoded=AllocatePool((UINTN)R->Manifest.chunk);R->Raw=AllocatePool((UINTN)R->Manifest.chunk);
 if(!R->Encoded||!R->Raw){S=EFI_OUT_OF_RESOURCES;goto Done;}
 if(NcIxStreamInit(&R->Stream,&R->Manifest,NcIxLoad,R,R->Encoded,R->Raw,(UINTN)R->Manifest.chunk)){S=EFI_COMPROMISED_DATA;goto Done;}
 S=EFI_SUCCESS;
Done:
 if(Info)FreePool(Info);
 if(F){C=F->Close(F);if(!EFI_ERROR(S))S=C;}
 if(Parent)FreePool(Parent);
 if(EFI_ERROR(S)){NcIxClose(R);return S;}
 *Out=R;return EFI_SUCCESS;
}
static EFI_STATUS NcIxReset(NC_IX_READER *R){
 if(R->Part){EFI_STATUS S=R->Part->Close(R->Part);R->Part=NULL;if(EFI_ERROR(S))return S;}
 R->PartPosition=0;NcIxStreamReset(&R->Stream);return EFI_SUCCESS;
}
static EFI_STATUS NcIxRead(NC_IX_READER *R,UINTN *Size,VOID *Buffer){
 return NcIxStreamRead(&R->Stream,Size,Buffer)?EFI_COMPROMISED_DATA:EFI_SUCCESS;
}
/* Return an allocated relative catalogue path for a directory with a final
 * manifest, including invalid manifests (shown blocked at preflight).
 * Ordinary .img handling stays unchanged. */
static CHAR16 *NcIxCatalogPath(EFI_FILE_PROTOCOL *Root,CONST EFI_FILE_INFO *Info,UINTN Bytes){
 UINTN Max,N;CHAR16 *Path;EFI_FILE_PROTOCOL *F=NULL;EFI_STATUS S;
 if(Bytes<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16))return NULL;
 Max=(Bytes-OFFSET_OF(EFI_FILE_INFO,FileName))/sizeof(CHAR16);
 for(N=0;N<Max&&Info->FileName[N];N++){
  CHAR16 C=Info->FileName[N];if(C==L'\\'||C==L'/'||C==L':'||C<32)return NULL;
 }
 if(!N||N>=Max||N>255u||!(Info->Attribute&EFI_FILE_DIRECTORY))return NULL;
 if(Info->FileName[0]==L'.'&&(N==1u||(N==2u&&Info->FileName[1]==L'.')))return NULL;
 Path=AllocateZeroPool((N+1+StrLen(L"\\manifest.tix")+1)*sizeof(CHAR16));
 if(!Path)return NULL;
 Path[0]=L'\\';CopyMem(Path+1,Info->FileName,N*sizeof(CHAR16));
 CopyMem(Path+1+N,L"\\manifest.tix",sizeof(L"\\manifest.tix"));
 S=Root->Open(Root,&F,Path,EFI_FILE_MODE_READ,0);
 if(EFI_ERROR(S)){FreePool(Path);return NULL;}
 (VOID)F->Close(F);return Path;
}
#endif
