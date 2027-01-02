// The update check's state text (wx_upload.cpp updateStatus, English, also in the log) -> the status page's text for it: a known state is
// translated, anything else is a failure shown with its English detail.
#pragma once
#include <cstring>
#include "i18n_keys.h"

// T_st_upd_failed = a failure, its detail is the state text itself
inline TextId updateStateText(const char* st)
{
    if (!strcmp(st, "up to date"))      return T_st_upd_uptodate;
    if (!strcmp(st, "not checked yet")) return T_st_upd_not_checked;
    return T_st_upd_failed;
}
