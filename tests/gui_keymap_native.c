#define NC_GUI_KEYMAP_HOST_TEST
#define VOID void
#include "../NetClonePkg/NetCloneGuiKeymap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static BOOLEAN enabled(NC_GUI_COMMAND *C,UINTN Count,const char *Key)
{
  UINTN I;
  for(I=0;I<Count;I++) if(strcmp(C[I].Key,Key)==0) return C[I].Enabled;
  return FALSE;
}
int main(void)
{
  NC_GUI_COMMAND C[NC_GUI_COMMAND_CAP];
  UINTN N;
  assert(NcGuiChoiceDisplayKey(NcGuiScopeLauncher,0u)=='1');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeLauncher,3u)=='4');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeVerification,0u)=='1');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeStorage,1u)=='2');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeDisk,0u)=='0');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeDisk,9u)=='9');
  assert(NcGuiChoiceDisplayKey(NcGuiScopeAuthorize,0u)=='W');
  N=NcGuiContextCommands(NcGuiScopeLauncher,0,0,1,C);
  assert(N==6 && enabled(C,N,"1") && enabled(C,N,"4") &&
         enabled(C,N,"OTHER") && enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeVerification,0,0,1,C);
  assert(N==4 && enabled(C,N,"1") && enabled(C,N,"2") &&
         enabled(C,N,"OTHER") && enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeDisk,3,0,1,C);
  assert(N==3 && enabled(C,N,"0-2") && enabled(C,N,"OTHER") &&
         enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeDisk,10,0,1,C);
  assert(enabled(C,N,"0-9"));
  N=NcGuiContextCommands(NcGuiScopeDisk,11,0,1,C);
  assert(N==2 && !enabled(C,N,"0-9") && enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeAuthorize,1,0,1,C);
  assert(enabled(C,N,"W") && enabled(C,N,"OTHER") && enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeUnknownDisk,1,0,1,C);
  assert(N==3 && !enabled(C,N,"W") && enabled(C,N,"G") &&
         enabled(C,N,"OTHER"));
  N=NcGuiContextCommands(NcGuiScopeServerIdle,0,0,2,C);
  assert(N==9 && !enabled(C,N,"S") && !enabled(C,N,"C") &&
         enabled(C,N,"D") && enabled(C,N,"G"));
  N=NcGuiContextCommands(NcGuiScopeServerIdle,0,2,2,C);
  assert(enabled(C,N,"S"));
  N=NcGuiContextCommands(NcGuiScopeServerSending,0,2,2,C);
  assert(N==2 && !enabled(C,N,"--"));
  N=NcGuiContextCommands(NcGuiScopeClientReceive,0,0,0,C);
  assert(N==1 && !enabled(C,N,"--"));
  N=NcGuiContextCommands(NcGuiScopeClientCopy,0,0,0,C);
  assert(N==1 && !enabled(C,N,"--"));
  N=NcGuiContextCommands(NcGuiScopeServerCount,0,0,0,C);
  assert(enabled(C,N,"ENTER") && enabled(C,N,"ESC") &&
         enabled(C,N,"G"));
  puts("TITAN context keybar: role/state/READY gates 11/11 PASS");
  return 0;
}
