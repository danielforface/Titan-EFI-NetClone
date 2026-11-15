/** @file
 * TITAN fleet provisioning contract v1.
 * This is an isolated-LAN hint, NOT authentication or arbitrary script input.
 * Never let the server or the EFI client execute network-supplied commands.
 * READY v3 stays byte-for-byte unchanged for backward compatibility.
 */
#ifndef NETCLONE_PROVISION_H
#define NETCLONE_PROVISION_H
#ifdef NC_PROVISION_HOST_TEST
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint8_t BOOLEAN;
#define TRUE 1
#define FALSE 0
#endif
#define NC_PROV_MAGIC 0x4E434E4Du /* NCNM */
#define NC_PROV_VERSION 1u
#define NC_PROV_NAME_SIZE 16u /* up to 15 ASCII bytes + NUL */
#define NC_PROV_FRAME_SIZE 24u /* BE32 MAGIC, BE32 VERSION, 16-byte name */
#define NC_PROV_JOB_SIZE 28u /* NCNM frame + BE32 CRC32 */
#define NC_PROV_MAX_CLIENTS 128u

static inline void NcProvPut32(UINT8 *B, UINT32 V)
{
  B[0]=(UINT8)(V>>24); B[1]=(UINT8)(V>>16);
  B[2]=(UINT8)(V>>8); B[3]=(UINT8)V;
}
static inline UINT32 NcProvGet32(const UINT8 *B)
{
  return ((UINT32)B[0]<<24)|((UINT32)B[1]<<16)|
         ((UINT32)B[2]<<8)|B[3];
}
/* Strict Windows/NetBIOS-compatible ASCII subset:
 * 1..15 chars, A-Z, 0-9 or hyphen, never starts/ends with '-',
 * must contain a letter, and padded bytes MUST all be zero.
 */
static inline BOOLEAN NcProvValidName(const UINT8 Name[NC_PROV_NAME_SIZE])
{
  UINT32 I,End=NC_PROV_NAME_SIZE,Alpha=0u;
  if(Name==NULL) return FALSE;
  for(I=0u;I<NC_PROV_NAME_SIZE;I++)
    if(Name[I]==0u) {End=I;break;}
  if(End==0u || End>=NC_PROV_NAME_SIZE) return FALSE;
  if(Name[0]=='-' || Name[End-1u]=='-') return FALSE;
  for(I=0u;I<NC_PROV_NAME_SIZE;I++)
  {
    UINT8 C=Name[I];
    if(I>=End) {if(C!=0u)return FALSE;continue;}
    if(C>='A' && C<='Z') {Alpha++;continue;}
    if((C>='0' && C<='9') || C=='-')continue;
    return FALSE;
  }
  return (BOOLEAN)(Alpha!=0u);
}
static inline UINT32 NcProvCrc32(const UINT8 *Data, UINT32 Length)
{
  UINT32 C=0xFFFFFFFFu,I,J;
  for(I=0u;I<Length;I++)
  {
    C^=Data[I];
    for(J=0;J<8;J++)
      C=(C>>1) ^ (C&1u ? 0xEDB88320u : 0u);
  }
  return C^0xFFFFFFFFu;
}
static inline BOOLEAN NcProvMakeFrame(UINT8 Out[NC_PROV_FRAME_SIZE],
                                    const UINT8 Name[NC_PROV_NAME_SIZE])
{
  UINT32 I;
  if(Out==NULL || !NcProvValidName(Name)) return FALSE;
  NcProvPut32(Out,NC_PROV_MAGIC);
  NcProvPut32(Out+4u,NC_PROV_VERSION);
  for(I=0u;I<NC_PROV_NAME_SIZE;I++)Out[8u+I]=Name[I];
  return TRUE;
}
static inline BOOLEAN NcProvParseFrame(const UINT8 *Frame,UINT32 Size,
                                      UINT8 Name[NC_PROV_NAME_SIZE])
{
  UINT32 I;
  if(Frame==NULL || Name==NULL || Size!=NC_PROV_FRAME_SIZE ||
     NcProvGet32(Frame)!=NC_PROV_MAGIC ||
     NcProvGet32(Frame+4u)!=NC_PROV_VERSION ||
     !NcProvValidName(Frame+8u))return FALSE;
  for(I=0u;I<NC_PROV_NAME_SIZE;I++)Name[I]=Frame[8u+I];
  return TRUE;
}
static inline BOOLEAN NcProvMakeJob(UINT8 Out[NC_PROV_JOB_SIZE],
                                   const UINT8 Name[NC_PROV_NAME_SIZE])
{
  UINT32 I;
  if(Out==NULL || !NcProvMakeFrame(Out,Name))return FALSE;
  NcProvPut32(Out+24u,NcProvCrc32(Out,24u));
  return TRUE;
}
static inline BOOLEAN NcProvParseJob(const UINT8 *Job,UINT32 Size,
                                    UINT8 Name[NC_PROV_NAME_SIZE])
{
  return (BOOLEAN)(Job!=NULL && Size==NC_PROV_JOB_SIZE &&
         NcProvGet32(Job+24u)==NcProvCrc32(Job,24u) &&
         NcProvParseFrame(Job,NC_PROV_FRAME_SIZE,Name));
}
#endif
