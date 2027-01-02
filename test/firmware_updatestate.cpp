// The update check's state text -> the page's text (src/update_state.h): the known states are translated, anything else is a failure.
#include "update_state.h"
#include <cassert>

int main()
{
    assert(updateStateText("up to date") == T_set_ota_uptodate);
    assert(updateStateText("not checked yet") == T_st_upd_not_checked);
    assert(updateStateText("checking ...") == T_set_ota_checking);
    assert(updateStateText("check failed (HTTP 404)") == T_set_ota_check_failed);
    assert(updateStateText("unexpected reply (text/html, 512 B, 80 ms)") == T_set_ota_check_failed);
    assert(updateStateText("") == T_set_ota_check_failed);
    return 0;
}
