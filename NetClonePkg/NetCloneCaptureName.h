/** @file
 * Strict operator-supplied capture basename: ASCII letters, numbers, '_' or
 * '-' only, 1..48 chars. ".img" suffix is appended by firmware; the input
 * never contains paths, separators, whitespace or a dot. Thus the multipart
 * suffix .pNNN cannot be confused with the operator's basename.
 */
#ifndef NETCLONE_CAPTURE_NAME_H
#define NETCLONE_CAPTURE_NAME_H
#define NC_CAPTURE_MAX_NAME 48u
#define NC_CAPTURE_MAX_INPUT 48u
static inline int NcCaptureNameChar(unsigned int C)
{
  return ((C>='A' && C<='Z') || (C>='a' && C<='z') ||
          (C>='0' && C<='9') || C=='_' || C=='-');
}
static inline int NcCaptureNameValid(const unsigned short *S,unsigned int Capacity)
{
  unsigned int I;
  if(!S || Capacity<2u)return 0;
  for(I=0u;I<Capacity && I<=NC_CAPTURE_MAX_NAME;I++)
  {
    if(S[I]==0u)return I>0u;
    if(!NcCaptureNameChar((unsigned int)S[I]))return 0;
  }
  return 0;
}
#endif
