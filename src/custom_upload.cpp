#include "lock_diag.h"
#include "custom_upload.h"
#include "locks.h"
#include "serial_log.h"
#include "storage_layout.h"
#include "storage_blob.h"
#include "storage_write.h"
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdlib.h>
#include <string.h>

namespace {
CustomUpload      ups[CUSTOM_UPLOADS];
SemaphoreHandle_t mtx = xSemaphoreCreateMutex();
inline void cuTake() { lockOrderEnter(LOCK_LEAF); lockTake(mtx, "uploads"); }   // locks.h: a leaf
inline void cuGive() { xSemaphoreGive(mtx); lockOrderLeave(LOCK_LEAF); }
}

void customUploadSetup()
{
    Preferences prefs;
    if (!prefs.begin("cupload", true, "cfgdata")) return;
    // key "cfg": [version][CustomUpload x CUSTOM_UPLOADS] (storage_layout.h)
    CustomUpload tmp[CUSTOM_UPLOADS];
    constexpr size_t BLOB = 1 + sizeof(tmp);
    static_assert(BLOB <= STORED_BLOB_READ_MAX, "cupload beyond the loaders' read ceiling");
    // also longer than BLOB: an older layout for the hook
    BlobLoad l(prefs, "cfg", SF_CUSTOM_UPLOADS, STORED_CUSTOM_UPLOADS_VERSION, sizeof(tmp), sizeof(tmp));
    const bool loaded = l.ok();
    if (loaded) memcpy(tmp, l.payload(), sizeof(tmp));
    if (loaded) {
        for (CustomUpload& u : tmp) {
            u.url[sizeof(u.url) - 1] = u.body[sizeof(u.body) - 1] = '\0';
            if (u.intervalSec < 60 || u.intervalSec > 3600) u.intervalSec = 300;
            if (u.post > CU_CMX) u.post = CU_GET;
        }
        cuTake();
        memcpy(ups, tmp, sizeof(ups));
        cuGive();
    }
    prefs.end();
}

void customUploadLock()   { cuTake(); }
void customUploadUnlock() { cuGive(); }
CustomUpload* customUploads() { return ups; }

void customUploadSave()
{
    StorageWrite w("cupload");   // storage_write.h: refused once a reset sealed the storage
    if (!w.ok()) return;
    Preferences& prefs = w.prefs();
    constexpr size_t BLOB = 1 + sizeof(ups);
    uint8_t* blob = (uint8_t*)malloc(BLOB);
    if (blob) {
        blob[0] = STORED_CUSTOM_UPLOADS_VERSION;
        memcpy(blob + 1, ups, sizeof(ups));
    }
    if (!blob || !blobSave(prefs, "cfg", blob, BLOB)) dbgSerial.println("Custom upload: NVS write failed.");
    free(blob);
}

void customUploadsConfigured(bool* on)
{
    cuTake();
    for (int i = 0; i < CUSTOM_UPLOADS; i++) on[i] = ups[i].url[0] != '\0';
    cuGive();
}
