#include "config_migrate.h"
#include <stdio.h>
#include <string.h>

CmWhy cmOneRef(StationValue sv, int sel, const char* iid, const LogicalSensorTable& t, AirMask chips, const char* tempRef,
               char out[SV_REF_LEN])
{
    if (sel == 0 && (sv == SV_TEMP || sv == SV_HUM)) {   // 4.0.x Auto took the board's T/H chip first: keep that (Auto now is ★ sensors only)
        char id[LS_INTERNAL_ID_LEN + 1];
        if (svBoardEntry(sv, t, chips, id)) { snprintf(out, SV_REF_LEN, "@%s", id); return CMW_OK; }
    }
    if (svRefFromOldSel(sv, sel, iid, t, chips, tempRef, out)) {
        if (sel == 38 && sv == SV_HUM && !out[0]) return CMW_SAME_NO_HUM;
        return CMW_OK;
    }
    if (sel == 1) { strlcpy(out, "auto", SV_REF_LEN); return CMW_NO_BOARD; }
    if ((sel >= 2 && sel <= 33) || (sel >= 35 && sel <= 37)) { out[0] = '\0'; return CMW_NOT_LISTED; }
    strlcpy(out, "auto", SV_REF_LEN);
    return CMW_INVALID;
}

static const char* const WHY_TEXT[] = { "", "same as the temperature has no humidity -> off", "no board sensor found -> auto",
                                        "sensor not in the sensor list -> off", "invalid setting -> auto" };

int cmStationRefs(const CmOldSources& old, const LogicalSensorTable& t, AirMask chips, char out[SV_COUNT][SV_REF_LEN],
                  char* notes, size_t notesLen)
{
    int count = 0;
    if (notes && notesLen) notes[0] = '\0';
    for (int i = 0; i < SV_COUNT; i++) {
        const StationValue sv = (StationValue)i;
        const int sel = i == SV_HUM ? old.hum : old.sel[i];
        const CmWhy why = cmOneRef(sv, sel, i == SV_HUM ? old.humIid : old.iid[i], t, chips, i == SV_HUM ? out[SV_TEMP] : "auto", out[i]);
        if (why == CMW_OK) continue;
        count++;
        if (notes && notesLen) {
            const size_t at = strlen(notes);
            if (at + 1 < notesLen) snprintf(notes + at, notesLen - at, "%s (%d): %s\n", svName(sv), sel, WHY_TEXT[why]);
        }
    }
    return count;
}

