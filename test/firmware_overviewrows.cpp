#include "overview_rows.h"
#include <assert.h>
#include <stdio.h>
int main()
{
    const bool none[4] = {}, some[4] = { false, true, false, true }, all[4] = { true, true, true, true };
    assert(ovUsedCount(none, 4) == 0 && ovUsedCount(some, 4) == 2 && ovUsedCount(all, 4) == 4);
    int rows = 0;
    for (int i = 0; i < 4; i++) rows += ovSubRow(some[i]) ? 1 : 0;
    assert(rows == 2);   // free slots get no row
    puts("overview rows ok");
    return 0;
}
