// The names block of the LoRaWAN decoder (src/lw_names.cpp): generated from the stored references.
#include "lw_names.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool cid(const char* iid, char* out, size_t len, void*)
{
    if (!strcmp(iid, "L3F9A2C")) { strlcpy(out, "Garten", len); return true; }
    if (!strcmp(iid, "L3F9A2D")) { strlcpy(out, "garten", len); return true; }   // the same name in another form: a clash
    return false;
}
static const LwNameResolver R = { cid, nullptr };
static char rows[OF_FIELDS_MAX][VR_TEXT_MAX];
static void defaults() { OutRefs* e = new OutRefs(); for (int i = 0; i < LW_ROWS; i++) ofRefOf(*e, OFT_LORAWAN, i, rows[i], VR_TEXT_MAX); delete e; }
static void setRef(const char* id, const char* ref) { const int i = ofFieldIndex(OFT_LORAWAN, id); assert(i >= 0 && ofRefValid(OFT_LORAWAN, i, ref)); strcpy(rows[i], ref); }

int main()
{
    char n[VP_KEY_LEN];
    assert(lwName("@L3F9A2C.temp", R, n) && !strcmp(n, "garten_temp"));
    assert(lwName("@L3F9A2C.temp.avg10m", R, n) && !strcmp(n, "garten_temp_avg10m"));
    assert(lwName("station.wind.avg10m", R, n) && !strcmp(n, "station_wind_avg10m"));
    assert(lwName("@L3F9A2E.temp", R, n) && !strcmp(n, "l3f9a2e_temp"));        // no custom ID: the internal ID
    assert(!lwName("", R, n) && !lwName("fixed", R, n) && !lwName("auto", R, n));
    assert(lwName("@L3F9A2C.a_very_long_value_name.avg10m", R, n) && strlen(n) < VP_KEY_LEN);

    char block[3072];
    defaults();
    // nothing remapped: an empty table between the markers
    size_t len = lwNamesBlock(rows, R, block, sizeof block);
    assert(len > 0 && !strcmp(block, "// UWN-NAMES-BEGIN\nvar UWN_NAMES = {};\n// UWN-NAMES-END\n"));
    // off and `fixed` get no entry; a remapped slot and the custom fields do
    setRef("ds1", ""); setRef("ds3", "@L3F9A2C.temp"); setRef("c2", "@L3F9A2C.volt"); setRef("c5", "station.wind.avg10m"); setRef("hum", "fixed");
    len = lwNamesBlock(rows, R, block, sizeof block);
    assert(len == strlen(block) && len > 0);
    assert(!strstr(block, "ds18b20_0_c") && !strstr(block, "bme280_humidity_pct"));
    assert(strstr(block, "\"ds18b20_2_c\": \"garten_temp\"") && strstr(block, "\"custom2\": \"garten_volt\"") && strstr(block, "\"custom5\": \"station_wind_avg10m\""));
    assert(strncmp(block, "// UWN-NAMES-BEGIN\nvar UWN_NAMES = {\n", 36) == 0 && !strcmp(block + len - 17, "// UWN-NAMES-END\n"));
    // a clash gets a suffix, also across the cut length
    setRef("ds2", "@L3F9A2C.temp"); setRef("c1", "@L3F9A2D.temp"); setRef("c3", "@L3F9A2C.temp");
    len = lwNamesBlock(rows, R, block, sizeof block);
    assert(strstr(block, "\"ds18b20_1_c\": \"garten_temp\"") && strstr(block, "\"ds18b20_2_c\": \"garten_temp_2\"") &&
           strstr(block, "\"custom1\": \"garten_temp_3\"") && strstr(block, "\"custom3\": \"garten_temp_4\""));
    // too small: 0, never a cut text
    assert(lwNamesBlock(rows, R, block, 60) == 0);

    // the served decoder: the block replaces the file's own table, nothing else changes
    const char* js = "var a = 1;\n// UWN-NAMES-BEGIN\nvar UWN_NAMES = {};\n// UWN-NAMES-END\nvar b = 2;\n";
    char full[512];
    const size_t fl = lwDecoderText(js, "// UWN-NAMES-BEGIN\nvar UWN_NAMES = {\n  \"custom1\": \"x\"\n};\n// UWN-NAMES-END\n", full, sizeof full);
    assert(fl == strlen(full) && !strcmp(full, "var a = 1;\n// UWN-NAMES-BEGIN\nvar UWN_NAMES = {\n  \"custom1\": \"x\"\n};\n// UWN-NAMES-END\nvar b = 2;\n"));
    assert(lwDecoderText("no markers", "x", full, sizeof full) == 0 && lwDecoderText(js, "x", full, 10) == 0);
    puts("lwnames ok");
    return 0;
}
