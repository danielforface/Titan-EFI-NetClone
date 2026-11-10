/** PXE-only DHCP admission for a NetClone UEFI x64 isolated lab LAN.
 * This is not receiver authorization: a separate versioned READY+cohort is
 * always required before image multicast/control is accepted.
 */
#ifndef NETCLONE_PXE_BOOT_FILTER_H
#define NETCLONE_PXE_BOOT_FILTER_H
#ifdef NC_PXE_HOST_TEST
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef size_t UINTN;
typedef uint8_t BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif

static inline BOOLEAN NcPxeBootEligible(const UINT8 *Options, UINTN Len)
{
  UINTN Pos = 0u;
  BOOLEAN Vendor = FALSE, SeenArch = FALSE, SupportedArch = FALSE;
  static const UINT8 Prefix[9] = {'P','X','E','C','l','i','e','n','t'};
  if (Options == 0 || Len == 0u) return FALSE;
  while (Pos < Len)
  {
    UINT8 Code = Options[Pos++];
    UINTN Size, I;
    if (Code == 255u) break;
    if (Code == 0u) continue;
    if (Pos >= Len) return FALSE;
    Size = (UINTN)Options[Pos++];
    if (Size > Len - Pos) return FALSE;
    if (Code == 60u && Size >= sizeof(Prefix))
    {
      BOOLEAN Match = TRUE;
      for (I = 0u; I < sizeof(Prefix); I++)
        if (Options[Pos + I] != Prefix[I]) { Match = FALSE; break; }
      if (Match) Vendor = TRUE;
    }
    if (Code == 93u)
    {
      if (Size == 0u || (Size % 2u) != 0u) return FALSE;
      SeenArch = TRUE;
      for (I = 0u; I + 1u < Size; I += 2u)
      {
        UINTN Arch = ((UINTN)Options[Pos + I] << 8) | Options[Pos + I + 1u];
        if (Arch == 7u || Arch == 9u) SupportedArch = TRUE; /* EFI x64 */
      }
    }
    Pos += Size;
  }
  return (BOOLEAN)((Vendor || SupportedArch) &&
                   (!SeenArch || SupportedArch));
}
#endif
