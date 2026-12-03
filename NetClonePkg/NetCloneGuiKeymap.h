/** @file
  Context-sensitive, keyboard-only operator command contract.
  Single source of truth for commands shown by GOP, shared by SERVER/CLIENT.
  Pure C: host-native tests run without UEFI dependencies.
**/
#ifndef NC_GUI_KEYMAP_H
#define NC_GUI_KEYMAP_H
#ifdef NC_GUI_KEYMAP_HOST_TEST
#include <stdint.h>
typedef uint8_t BOOLEAN;
typedef uint32_t UINT32;
typedef unsigned long UINTN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif
typedef enum {
  NcGuiScopeLauncher = 0,
  NcGuiScopeVerification,
  NcGuiScopeStorage,
  NcGuiScopeVolume,
  NcGuiScopeImage,
  NcGuiScopeDisk,
  NcGuiScopeAuthorize,
  NcGuiScopeUnknownDisk,
  NcGuiScopeClientReceive,
  NcGuiScopeClientCopy,
  NcGuiScopeClientResult,
  NcGuiScopeServerIdle,
  NcGuiScopeServerCount,
  NcGuiScopeServerSending
} NC_GUI_SCOPE;
typedef struct {
  const char *Key;
  const char *Label;
  BOOLEAN Enabled; /* disabled entries remain visible but NOT active */
} NC_GUI_COMMAND;
#define NC_GUI_COMMAND_CAP 12u
static inline char NcGuiChoiceDisplayKey(NC_GUI_SCOPE Scope, UINT32 Index)
{
  if(Scope==NcGuiScopeAuthorize) return 'W';
  if(Scope==NcGuiScopeUnknownDisk) return '!';
  if(Scope==NcGuiScopeLauncher || Scope==NcGuiScopeVerification ||
     Scope==NcGuiScopeStorage)
    return (char)('1'+Index);
  return (char)('0'+Index);
}
static inline VOID NcGuiAppend(NC_GUI_COMMAND *Out, UINTN *Count,
                               const char *Key, const char *Label,
                               BOOLEAN Enabled)
{
  if (*Count >= NC_GUI_COMMAND_CAP) return;
  Out[*Count].Key=Key;
  Out[*Count].Label=Label;
  Out[*Count].Enabled=Enabled;
  (*Count)++;
}
static inline UINTN NcGuiContextCommands(
    NC_GUI_SCOPE Scope, UINT32 Choices, UINT32 Ready, UINT32 Required,
    NC_GUI_COMMAND Out[NC_GUI_COMMAND_CAP])
{
  static const char *Ranges[] = {
    "0","0-1","0-2","0-3","0-4",
    "0-5","0-6","0-7","0-8","0-9"
  };
  UINTN N=0u;
  switch(Scope)
  {
    case NcGuiScopeLauncher:
      NcGuiAppend(Out,&N,"1","CAPTURE",TRUE);
      NcGuiAppend(Out,&N,"2","RESTORE",TRUE);
      NcGuiAppend(Out,&N,"3","PXE CLIENT",TRUE);
      NcGuiAppend(Out,&N,"4","PXE SERVER",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeVerification:
      NcGuiAppend(Out,&N,"1","FAST",TRUE);
      NcGuiAppend(Out,&N,"2","VERIFY",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeStorage:
      NcGuiAppend(Out,&N,"1","SYNC DISK",TRUE);
      NcGuiAppend(Out,&N,"2","ASYNC OPT-IN",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeDisk:
    case NcGuiScopeVolume:
    case NcGuiScopeImage:
      if (Choices > 0u && Choices <= 10u)
        NcGuiAppend(Out,&N,Ranges[Choices-1u],"SELECT",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeAuthorize:
      NcGuiAppend(Out,&N,"W","AUTHORIZE ERASE",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeUnknownDisk:
      NcGuiAppend(Out,&N,"W","ERASE BLOCKED",FALSE);
      NcGuiAppend(Out,&N,"G","VIEW DEVICE PATH",TRUE);
      NcGuiAppend(Out,&N,"OTHER","CANCEL",TRUE);
      break;
    case NcGuiScopeClientReceive:
      NcGuiAppend(Out,&N,"--","RECEIVING - WAIT",FALSE);
      break;
    case NcGuiScopeClientCopy:
      NcGuiAppend(Out,&N,"--","COPY / WAIT",FALSE);
      break;
    case NcGuiScopeClientResult:
      NcGuiAppend(Out,&N,"ANY","CONTINUE",TRUE);
      break;
    case NcGuiScopeServerIdle:
      NcGuiAppend(Out,&N,"1-5","VIEWS",TRUE);
      NcGuiAppend(Out,&N,"[ ]","PAGES",TRUE);
      NcGuiAppend(Out,&N,"N","COHORT",TRUE);
      NcGuiAppend(Out,&N,"R","READY",TRUE);
      NcGuiAppend(Out,&N,"S","SEND", (BOOLEAN)(Required!=0u && Ready>=Required));
      NcGuiAppend(Out,&N,"C","CONSOLE ONLY",FALSE);
      NcGuiAppend(Out,&N,"D","NETWORK",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      NcGuiAppend(Out,&N,"Q","QUIT",TRUE);
      break;
    case NcGuiScopeServerCount:
      NcGuiAppend(Out,&N,"0-9","COUNT",TRUE);
      NcGuiAppend(Out,&N,"ENTER","CONFIRM",TRUE);
      NcGuiAppend(Out,&N,"ESC","CANCEL",TRUE);
      NcGuiAppend(Out,&N,"G","CONSOLE",TRUE);
      break;
    case NcGuiScopeServerSending:
      NcGuiAppend(Out,&N,"--","TRANSFER ACTIVE",FALSE);
      NcGuiAppend(Out,&N,"--","CONTROLS PAUSED",FALSE);
      break;
    default: break;
  }
  return N;
}
#endif
