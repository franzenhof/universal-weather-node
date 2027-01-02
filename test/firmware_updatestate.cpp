// The update check's state text -> the status page's text (src/update_state.h): the known states are translated, anything else is a failure.
#include "update_state.h"
#include <cassert>

int main()
{
    assert(updateStateText("up to date") == T_st_upd_uptodate);
    assert(updateStateText("not checked yet") == T_st_upd_not_checked);
    assert(updateStateText("check failed (HTTP 404)") == T_st_upd_failed);
    assert(updateStateText("unexpected reply") == T_st_upd_failed);
    assert(updateStateText("") == T_st_upd_failed);
    return 0;
}
