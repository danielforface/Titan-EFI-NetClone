#define NC_GUI_MODEL_HOST_TEST
#include "../NetClonePkg/NetCloneServerGuiModel.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  assert(!NcGuiValidSurface(0, 768));
  assert(!NcGuiValidSurface(799, 600));
  assert(!NcGuiValidSurface(800, 599));
  assert(NcGuiValidSurface(800, 600));
  assert(NcGuiValidSurface(1024, 768));
  assert(NcGuiValidSurface(1920, 1080));
  assert(!NcGuiValidSurface(1921, 1080));
  assert(!NcGuiValidSurface(1920, 1081));
  assert(NcGuiPercent(0, 0) == 0u);
  assert(NcGuiPercent(9, 10) == 90u);
  assert(NcGuiPercent(100, 100) == 100u);
  assert(NcGuiPercent(300, 100) == 100u);
  assert(NcGuiPercent(UINT64_MAX - 1ull, UINT64_MAX) == 99u);
  assert(NcGuiPageCount(0) == 0);
  assert(NcGuiPageCount(8) == 1);
  assert(NcGuiPageCount(9) == 2);
  assert(NcGuiPageCount(128) == 16);
  assert(NcGuiPageCount(129) == 16);
  assert(NcGuiClampPage(55, 0) == 0);
  assert(NcGuiClampPage(55, 8) == 0);
  assert(NcGuiClampPage(55, 128) == 15);
  assert(NcGuiBoundPercent(301) == 100);
  assert(NcGuiFitChoiceRowHeight(800u,4u)==48u);
  assert(NcGuiFitChoiceRowHeight(800u,10u)==46u);
  assert(NcGuiFitChoiceRowHeight(600u,10u)==26u);
  assert(NcGuiFitChoiceRowHeight(600u,10u)*10u<=600u-333u);
  assert(NcGuiFitChoiceRowHeight(800u,10u)*10u<=800u-333u);
  puts("NetClone GOP GUI view-model bounds and pagination: PASS");
  return 0;
}
