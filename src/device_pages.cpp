#include "lsensors.h"
#include "psram_json.h"
#include "oled_display.h"
#include "device_pages.h"
#include "http_server.h"
#include "system_restart.h"
#include "wind_window.h"
#include "globals.h"
#include "sensors.h"
#include "board_io.h"
#include "sources.h"
#include "generated_version.h"
#include "decoder_js.h"
#include "lw_names.h"
#include "lw_apply.h"
#include "psram.h"
#include "readme_md.h"
#include <new>
#include <memory>
#include "net_check.h"
#include "gz_send.h"
#include "help_page.h"
#include "calibrate_page.h"
#include "heltec_board.h"
#include "serial_log.h"
#include "loxone.h"
#include "api_info.h"
#include "i18n.h"

#include <ArduinoJson.h>
#include <Update.h>
#include "ota_upload.h"
#include "fw_update.h"
#include "oled_screens.h"
#include "display_takeover.h"
#include "first_setup.h"

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

// ============================================================================
// PAGES THE WEB INTERFACE SERVES (decoder, wind-direction calibration)
// ============================================================================
// Our own pages (/calibrate): a PROGMEM template with
// @N@ = texts[N] (HTML), @jN@ = texts[N] as a JavaScript string, @L@ = the
// language code; streamed in chunks.
static void sendI18nTemplate(HttpServer& srv, const char* tpl, const TextId* texts, size_t n)
{
    srv.setContentLength(CONTENT_LENGTH_UNKNOWN);
    srv.send(200, "text/html; charset=utf-8", "");
    String out;
    auto flush = [&]() { if (out.length()) { srv.sendContent(out); out = String(); } };
    for (const char* p = tpl; *p; p++) {
        if (*p == '@') {
            const char* q = p + 1;
            bool js = *q == 'j';
            if (js) q++;
            if (q[0] == 'L' && q[1] == '@') { out += langCode(i18nCurrent()); p = q + 1; continue; }
            if (isdigit((unsigned char)*q)) {
                size_t k = (size_t)atoi(q);
                while (isdigit((unsigned char)*q)) q++;
                if (*q == '@' && k < n) {
                    const char* t = T(texts[k]);
                    if (!js) out += t;
                    else {
                        out += '\'';
                        for (; *t; t++) { if (*t == '\'' || *t == '\\') out += '\\'; out += *t; }
                        out += '\'';
                    }
                    p = q;
                    continue;
                }
            }
        }
        out += *p;
        if (out.length() >= 512) flush();
    }
    flush();
    srv.sendContent("");
}

// ---- Pages of the web interface (device_pages.h) ----
void pageSendDecoder(HttpServer& srv)
{
    // The file carries the names of the node's remapped slots and custom fields (lw_names.h): the block between its markers is
    // generated from the stored references. ?names=1 = only that block (for pasting into a decoder already in TTN / ChirpStack).
    constexpr size_t BLOCK_MAX = 3072;
    std::unique_ptr<char, void (*)(void*)> block((char*)bigAlloc(BLOCK_MAX), free);
    if (block && lwNamesBlockNow(block.get(), BLOCK_MAX)) {
        if (srv.hasArg("names")) { srv.send(200, "text/plain; charset=utf-8", block.get()); return; }
        const size_t cap = strlen(DECODER_JS) + BLOCK_MAX;
        std::unique_ptr<char, void (*)(void*)> full((char*)bigAlloc(cap), free);
        if (full && lwDecoderText(DECODER_JS, block.get(), full.get(), cap)) {
            srv.sendHeader("Content-Disposition", "attachment; filename=\"weather-node-decoder.js\"");
            srv.send(200, "application/javascript; charset=utf-8", full.get());
            return;
        }
    }
    srv.sendHeader("Content-Disposition", "attachment; filename=\"weather-node-decoder.js\"");
    srv.send_P(200, "application/javascript; charset=utf-8", DECODER_JS);
}

void pageSendCalibrate(HttpServer& srv)
{
    sendI18nTemplate(srv, CALIBRATE_PAGE_HTML, CALIBRATE_TEXTS, sizeof(CALIBRATE_TEXTS) / sizeof(CALIBRATE_TEXTS[0]));
}

void pageSendCalibrateSample(HttpServer& srv)
{
    // Heltec V4: GPIO2 is the RF front end's enable - never read it as the vane
    int adc = boardPcbAllowed() ? adcAverage(windDirPin()) : 0;
    char buf[32];
    snprintf(buf, sizeof(buf), "{\"adc\":%d}", adc);
    srv.send(200, "application/json", buf);
}

bool pageCalibrateSave(HttpServer& srv)
{
    JsonDocument doc(psramJsonAllocator());
    if (deserializeJson(doc, srv.arg("plain"))) {
        srv.send(400, "text/plain", "Invalid JSON");
        return false;
    }
    // on the heap: Config is ~7 KB, this also runs on the web server's 12 KB task (http_server.cpp)
    std::unique_ptr<Config> owner(new (std::nothrow) Config());
    if (!owner) {
        srv.send(503, "text/plain", "low memory, try again");
        return false;
    }
    Config& c = *owner;
    loadConfigInto(c);
    int n = 0;
    for (JsonObject p : doc["positions"].as<JsonArray>()) {
        if (n >= 16) break;
        c.windDirCalAdc[n] = (uint16_t)constrain(p["adc"].as<int>(), 0, 4095);
        c.windDirCalDeg[n] = (uint16_t)(((p["deg"].as<int>() % 360) + 360) % 360);
        n++;
    }
    if (n == 0) {
        srv.send(400, "text/plain", "No positions received");
        return false;
    }
    c.windDirCalCount   = n;
    c.windDirSensorType = 1;
    if (!saveConfig(c)) {
        srv.send(500, "text/plain; charset=utf-8", T(T_set_save_failed));
        return false;
    }
    // Keep the in-memory gCfg in sync too: the web interface keeps running,
    // and a calibration may be re-run without an immediate restart afterward.
    gCfg.windDirCalCount   = c.windDirCalCount;
    gCfg.windDirSensorType = c.windDirSensorType;
    memcpy(gCfg.windDirCalAdc, c.windDirCalAdc, sizeof(gCfg.windDirCalAdc));
    memcpy(gCfg.windDirCalDeg, c.windDirCalDeg, sizeof(gCfg.windDirCalDeg));
    srv.send(200, "text/plain; charset=utf-8", TF(T_cal_saved, String(n)));
    return true;
}
