#pragma once
// Custom HTTP uploads (docs/weather-networks.md "Custom upload"): up to
// CUSTOM_UPLOADS targets, each a URL template, GET or POST with an optional
// body template, and an interval. Placeholders: placeholders.h / ph_live.h
// (URL-encoded in the URL, JSON-escaped in a body that starts with { or [).
// Stored in their own NVS blob (namespace "cupload"); sent by the upload
// task (wx_upload.cpp) with the 10-min wind like the weather networks.
#include <stdint.h>

constexpr int CUSTOM_UPLOADS = 2;
// Methods (CustomUpload::post): GET, POST with the body template, or the
// Ecowitt protocol (an Ecowitt gateway's customized upload, wx_formats.h
// ecowittBody(): POST form, imperial; the body template is not used), or the
// CumulusMX JSON station (cmx_json.h cmxJsonBody(): POST JSON, metric; the body template is not used).
constexpr uint8_t CU_GET = 0, CU_POST = 1, CU_ECOWITT = 2, CU_CMX = 3;

struct CustomUpload {
    char     url[512] = "";       // "" = off; treated as a secret in the backup (may carry a key). 4.1.15: 256 -> 512 (format 2)
    char     body[256] = "";      // POST body template ("" with POST = empty body)
    uint8_t  post = 0;            // CU_GET / CU_POST (body template) / CU_ECOWITT / CU_CMX (body built by the firmware)
    uint16_t intervalSec = 300;   // 60 - 3600
};

void customUploadSetup();
void customUploadLock();
void customUploadUnlock();
CustomUpload* customUploads();    // CUSTOM_UPLOADS entries, under the lock
void customUploadSave();          // under the lock
void customUploadsConfigured(bool* on);   // CUSTOM_UPLOADS entries: URL set
