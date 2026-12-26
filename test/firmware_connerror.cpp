// Plain-language connection errors (src/conn_error.h): classification of the
// codes, the code bracket at the end, URL host / port, the sentences.
#include "conn_error.h"
#include "i18n.h"
#include <cassert>
#include <cerrno>
#include <cstring>
#include <string>

int main()
{
    // ---- connect errno (lwIP over newlib: closed port = RST, SYN given up = aborted) ----
    assert(connErrFromConnectErrno(ECONNRESET) == CE_REFUSED && connErrFromConnectErrno(ECONNREFUSED) == CE_REFUSED);
    assert(connErrFromConnectErrno(ECONNABORTED) == CE_TIMEOUT && connErrFromConnectErrno(ETIMEDOUT) == CE_TIMEOUT);
    assert(connErrFromConnectErrno(EHOSTUNREACH) == CE_UNREACHABLE && connErrFromConnectErrno(ENETUNREACH) == CE_UNREACHABLE);
    assert(connErrFromConnectErrno(ENFILE) == CE_NO_SOCKET && connErrFromConnectErrno(ENOMEM) == CE_NO_SOCKET);
    assert(connErrFromConnectErrno(0) == CE_NONE && connErrFromConnectErrno(EINVAL) == CE_OTHER);
    // ---- HTTP ----
    assert(connErrFromHttpStatus(200) == CE_NONE && connErrFromHttpStatus(401) == CE_HTTP_AUTH && connErrFromHttpStatus(403) == CE_HTTP_AUTH);
    assert(connErrFromHttpStatus(404) == CE_HTTP_NOT_FOUND && connErrFromHttpStatus(429) == CE_HTTP_RATE);
    assert(connErrFromHttpStatus(503) == CE_HTTP_SERVER && connErrFromHttpStatus(400) == CE_HTTP_OTHER);
    assert(connErrFromHttpClient(-1) == CE_OTHER && connErrFromHttpClient(-11) == CE_NO_REPLY && connErrFromHttpClient(-5) == CE_RESET);
    assert(connErrFromHttpClient(-8) == CE_NO_SOCKET && connErrFromHttpClient(502) == CE_HTTP_SERVER);
    assert(connErrIsHttp(CE_HTTP_AUTH) && connErrIsHttp(CE_REJECTED) && !connErrIsHttp(CE_TIMEOUT));
    // ---- MQTT ----
    assert(connErrFromMqttRc(4) == CE_MQTT_LOGIN && connErrFromMqttRc(5) == CE_MQTT_DENIED && connErrFromMqttRc(2) == CE_MQTT_CLIENT_ID);
    assert(connErrFromMqttRc(-4) == CE_NO_REPLY && connErrFromMqttRc(-2) == CE_OTHER && connErrFromMqttRc(0) == CE_NONE);
    // ---- TLS (mbedTLS) ----
    assert(connErrFromTls(-0x2700) == CE_TLS_CERT && connErrFromTls(-0x7A00) == CE_TLS_CERT);
    assert(connErrFromTls(-0x7780) == CE_TLS && connErrFromTls(-1) == CE_TLS && connErrFromTls(0) == CE_NONE);
    // ---- Wi-Fi reasons ----
    assert(connErrFromWifiReason(201) == CE_WIFI_NOT_FOUND && connErrFromWifiReason(211) == CE_WIFI_NOT_FOUND);
    assert(connErrFromWifiReason(15) == CE_WIFI_PASSWORD && connErrFromWifiReason(202) == CE_WIFI_PASSWORD);
    assert(connErrFromWifiReason(200) == CE_WIFI_WEAK && connErrFromWifiReason(0) == CE_WIFI_WEAK);
    assert(connErrFromWifiReason(203) == CE_WIFI_REFUSED && connErrFromWifiReason(8) == CE_OTHER);
    // ---- LoRaWAN (RadioLib) ----
    assert(connErrFromLora(-1116) == CE_LORA_NO_JOIN && connErrFromLora(-1112) == CE_LORA_KEYS);
    assert(connErrFromLora(-1108) == CE_LORA_DUTY && connErrFromLora(-2) == CE_LORA_RADIO);
    assert(connErrFromLora(0) == CE_NONE && connErrFromLora(-1102) == CE_OTHER);

    // ---- the code bracket ----
    char b[64];
    ConnErr e;
    assert(connErrCode(e, b, sizeof(b)) == 0 && !b[0]);
    e.codeKind = CC_MQTT; e.code = -2; e.sysKind = CS_ERRNO; e.sys = 113;
    connErrCode(e, b, sizeof(b));
    assert(!strcmp(b, "(rc -2, errno 113)"));
    e = ConnErr(); e.codeKind = CC_HTTP; e.code = 503;
    connErrCode(e, b, sizeof(b));
    assert(!strcmp(b, "(HTTP 503)"));
    e.code = -1; e.sysKind = CS_TLS; e.sys = -0x2700;
    connErrCode(e, b, sizeof(b));
    assert(!strcmp(b, "(code -1, TLS -0x2700)"));
    e = ConnErr(); e.codeKind = CC_RADIOLIB; e.code = -1116;
    connErrCode(e, b, sizeof(b));
    assert(!strcmp(b, "(RadioLib -1116)"));
    e = ConnErr(); e.codeKind = CC_WIFI; e.code = 15;
    connErrCode(e, b, sizeof(b));
    assert(!strcmp(b, "(reason 15)"));

    // ---- URL host / port ----
    char h[64];
    uint16_t port = 0;
    bool tls = false;
    assert(connUrlHostPort("https://api.example.org/x?y=1", h, sizeof(h), port, tls) && !strcmp(h, "api.example.org") && port == 443 && tls);
    assert(connUrlHostPort("http://192.168.1.5:8428/api/v1/import", h, sizeof(h), port, tls) && !strcmp(h, "192.168.1.5") && port == 8428 && !tls);
    assert(connUrlHostPort("http://user:pw@host.lan:81", h, sizeof(h), port, tls) && !strcmp(h, "host.lan") && port == 81);
    assert(connUrlHostPort("http://[fd00::1]:8086/write", h, sizeof(h), port, tls) && !strcmp(h, "fd00::1") && port == 8086);
    assert(!connUrlHostPort("http://", h, sizeof(h), port, tls) && !connUrlHostPort("http://h:99999/", h, sizeof(h), port, tls));
    assert(!connUrlHostPort("http://x", h, 1, port, tls));

    // ---- target ----
    char t[80];
    connErrTarget("broker.lan", 1883, 0x0501A8C0u, t, sizeof(t));   // 192.168.1.5 in lwIP order
    assert(!strcmp(t, "broker.lan:1883 (192.168.1.5)"));
    connErrTarget("192.168.1.5", 1883, 0x0501A8C0u, t, sizeof(t));
    assert(!strcmp(t, "192.168.1.5:1883"));
    connErrTarget(nullptr, 443, 0x0501A8C0u, t, sizeof(t));
    assert(!strcmp(t, "192.168.1.5:443"));
    connErrTarget("", 0, 0, t, sizeof(t));
    assert(!t[0]);

    // ---- sentences: target first, then the plain words, the code at the end ----
    char s[600];
    e = ConnErr(); e.kind = CE_REFUSED_MQTT; e.codeKind = CC_MQTT; e.code = -2; e.sysKind = CS_ERRNO; e.sys = 104;
    connErrSentence(e, LANG_EN, "192.168.1.5:1883", nullptr, s, sizeof(s));
    std::string str(s);
    assert(str.rfind("192.168.1.5:1883: connection refused", 0) == 0);
    assert(str.find("listener 1883") != std::string::npos);
    assert(str.size() > 20 && str.compare(str.size() - 18, 18, "(rc -2, errno 104)") == 0);
    e = ConnErr(); e.kind = CE_HTTP_SERVER; e.codeKind = CC_HTTP; e.code = 503;
    connErrSentence(e, LANG_DE, nullptr, "Service Unavailable", s, sizeof(s));
    str = s;
    assert(str.find("Server") != std::string::npos && str.find("\xE2\x80\x9CService Unavailable\xE2\x80\x9D (HTTP 503)") != std::string::npos);
    // https:// where only http works: its own sentence, not "connection refused"
    e = ConnErr(); e.kind = CE_NO_HTTPS;
    connErrSentence(e, LANG_EN, "ESPHome", nullptr, s, sizeof(s));
    assert(std::string(s).find("https is not supported here - use http") != std::string::npos && std::string(s).find("refused") == std::string::npos);
    // every kind has a text in every language, and the code always ends it
    for (uint8_t k = 0; k < CE_COUNT; k++) {
        assert(connErrShort(k)[0] || k == CE_NONE);
        for (uint8_t l = 0; l < LANG_COUNT; l++) {
            e = ConnErr(); e.kind = k; e.codeKind = CC_HTTP; e.code = 500;
            const size_t n = connErrSentence(e, l, "x", nullptr, s, sizeof(s));
            assert(n > 15 && n < sizeof(s) - 1 && !strcmp(s + n - 10, "(HTTP 500)"));
        }
    }
    // a short buffer never overflows
    assert(connErrSentence(e, LANG_EN, "x", nullptr, s, 8) == 7 && strlen(s) == 7);
    return 0;
}
