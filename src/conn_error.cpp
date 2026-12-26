#include "conn_error.h"
#include "i18n.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

uint8_t connErrFromConnectErrno(int e)
{
    switch (e) {
        case 0:            return CE_NONE;
        case ECONNREFUSED:
        case ECONNRESET:   return CE_REFUSED;      // lwIP: a RST to the SYN
        case ETIMEDOUT:
        case ECONNABORTED: return CE_TIMEOUT;      // lwIP: gave up on the SYN
        case EHOSTUNREACH:
        case ENETUNREACH:
        case ENETDOWN:     return CE_UNREACHABLE;
        case ENFILE:
        case EMFILE:
        case ENOMEM:
        case ENOBUFS:      return CE_NO_SOCKET;
        default:           return CE_OTHER;
    }
}

uint8_t connErrFromHttpStatus(int status)
{
    if (status < 400) return CE_NONE;
    if (status == 401 || status == 403) return CE_HTTP_AUTH;
    if (status == 404 || status == 410) return CE_HTTP_NOT_FOUND;
    if (status == 429) return CE_HTTP_RATE;
    if (status >= 500) return CE_HTTP_SERVER;
    return CE_HTTP_OTHER;
}

uint8_t connErrFromHttpClient(int code)
{
    if (code > 0) return connErrFromHttpStatus(code);
    switch (code) {                       // HTTPClient.h HTTPC_ERROR_*
        case -2: case -3: case -4: case -5:
            return CE_RESET;              // send header / payload failed, not connected, connection lost
        case -7: case -11:
            return CE_NO_REPLY;           // no HTTP server, read timeout
        case -8:
            return CE_NO_SOCKET;          // too little RAM
        default:
            return CE_OTHER;              // -1 "connection refused" = any failed connect: needs a probe
    }
}

uint8_t connErrFromMqttRc(int rc)
{
    switch (rc) {                         // PubSubClient.h MQTT_*
        case 0:  return CE_NONE;
        case -4: return CE_NO_REPLY;      // CONNECTION_TIMEOUT: no CONNACK
        case -3: return CE_RESET;         // CONNECTION_LOST
        case -1: return CE_RESET;         // DISCONNECTED
        case 1:  return CE_MQTT_PROTOCOL;
        case 2:  return CE_MQTT_CLIENT_ID;
        case 3:  return CE_MQTT_UNAVAILABLE;
        case 4:  return CE_MQTT_LOGIN;
        case 5:  return CE_MQTT_DENIED;
        default: return CE_OTHER;         // -2 CONNECT_FAILED: TCP / TLS did not open - needs a probe
    }
}

uint8_t connErrFromTls(int err)
{
    if (err == 0) return CE_NONE;
    const int m = err < 0 ? -err : err;
    // X.509 module (-0x2080 .. -0x2F80, e.g. CERT_VERIFY_FAILED -0x2700), SSL
    // BAD_CERTIFICATE (-0x7A00), CA_CHAIN_REQUIRED (-0x7680)
    if ((m >= 0x2000 && m < 0x3000) || m == 0x7A00 || m == 0x7680) return CE_TLS_CERT;
    return CE_TLS;
}

uint8_t connErrFromWifiReason(int r)
{
    switch (r) {                          // wifi_err_reason_t
        case 201: case 210: case 211: case 212:
            return CE_WIFI_NOT_FOUND;     // NO_AP_FOUND (+ security / authmode / RSSI threshold)
        case 14: case 15: case 202: case 204:
            return CE_WIFI_PASSWORD;      // MIC_FAILURE, 4WAY_HANDSHAKE_TIMEOUT, AUTH_FAIL, HANDSHAKE_TIMEOUT
        case 0: case 2: case 4: case 200:
            return CE_WIFI_WEAK;          // no answer at all, AUTH_EXPIRE, ASSOC_EXPIRE (inactivity), BEACON_TIMEOUT
        case 5: case 203:
            return CE_WIFI_REFUSED;       // ASSOC_TOOMANY, ASSOC_FAIL
        default:
            return CE_OTHER;
    }
}

uint8_t connErrFromLora(int c)
{
    switch (c) {                          // RadioLib TypeDef.h
        case -1116: case -1101: return CE_LORA_NO_JOIN;   // NO_JOIN_ACCEPT, NETWORK_NOT_JOINED
        case -1112: case -1111: return CE_LORA_KEYS;      // MIC_MISMATCH, JOIN_NONCE_INVALID
        case -1108: case -1114: return CE_LORA_DUTY;      // UPLINK_UNAVAILABLE, DWELL_TIME_EXCEEDED
        case -2: case -5: case -705: return CE_LORA_RADIO;   // CHIP_NOT_FOUND, TX_TIMEOUT, SPI_CMD_TIMEOUT
        default: return c >= 0 ? CE_NONE : CE_OTHER;
    }
}

bool connErrIsHttp(uint8_t k) { return k >= CE_HTTP_AUTH && k <= CE_REJECTED; }

size_t connErrCode(const ConnErr& e, char* out, size_t len)
{
    if (!len) return 0;
    out[0] = '\0';
    char a[32] = "", b[32] = "";
    switch (e.codeKind) {
        case CC_MQTT:     snprintf(a, sizeof(a), "rc %ld", (long)e.code); break;
        case CC_HTTP:     snprintf(a, sizeof(a), e.code > 0 ? "HTTP %ld" : "code %ld", (long)e.code); break;
        case CC_RADIOLIB: snprintf(a, sizeof(a), "RadioLib %ld", (long)e.code); break;
        case CC_WIFI:     snprintf(a, sizeof(a), "reason %ld", (long)e.code); break;
        default: break;
    }
    if (e.sysKind == CS_ERRNO) snprintf(b, sizeof(b), "errno %ld", (long)e.sys);
    if (e.sysKind == CS_TLS)   snprintf(b, sizeof(b), "TLS %s0x%04lX", e.sys < 0 ? "-" : "", (unsigned long)(e.sys < 0 ? -e.sys : e.sys));
    if (!a[0] && !b[0]) return 0;
    const int n = snprintf(out, len, "(%s%s%s)", a, a[0] && b[0] ? ", " : "", b);
    return n < 0 ? 0 : (size_t)n < len ? (size_t)n : len - 1;
}

const char* connErrShort(uint8_t k)
{
    static const char* const s[CE_COUNT] = {
        "", "host name not found", "connection refused", "connection refused", "no answer", "not reachable",
        "no free connection", "closed by the other side", "TLS failed", "certificate not accepted", "no valid answer",
        "failed once, retry worked", "no Wi-Fi", "login refused", "not found", "too many requests", "server error",
        "HTTP error", "data not taken", "MQTT version not supported", "client ID refused", "broker unavailable",
        "bad user name or password", "not authorised", "network not found", "wrong password", "weak signal",
        "refused by the access point", "no join accept", "keys do not match", "radio error", "airtime limit",
        "https not supported", "connection failed" };
    return k < CE_COUNT ? s[k] : "";
}

bool connUrlHostPort(const char* url, char* host, size_t hostLen, uint16_t& port, bool& tls)
{
    if (!url || !hostLen) return false;
    const char* p = strstr(url, "://");
    tls = p && p - url == 5 && !strncmp(url, "https", 5);
    p = p ? p + 3 : url;
    const char* at = nullptr;   // user:password@ before the host
    for (const char* q = p; *q && *q != '/' && *q != '?' && *q != '#'; q++) if (*q == '@') at = q;
    if (at) p = at + 1;
    size_t n = 0;
    if (*p == '[') {   // [IPv6]
        const char* end = strchr(p, ']');
        if (!end) return false;
        n = (size_t)(end - p - 1);
        if (!n || n >= hostLen) return false;
        memcpy(host, p + 1, n);
        p = end + 1;
    } else {
        while (p[n] && p[n] != ':' && p[n] != '/' && p[n] != '?' && p[n] != '#') n++;
        if (!n || n >= hostLen) return false;
        memcpy(host, p, n);
        p += n;
    }
    host[n] = '\0';
    port = tls ? 443 : 80;
    if (*p == ':') {
        long v = 0;
        for (p++; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
        if (v <= 0 || v > 65535) return false;
        port = (uint16_t)v;
    }
    return true;
}

size_t connErrTarget(const char* host, uint16_t port, uint32_t ip, char* out, size_t len)
{
    if (!len) return 0;
    char ipText[16] = "";
    if (ip) {   // lwIP order: the first octet in the lowest byte
        snprintf(ipText, sizeof(ipText), "%u.%u.%u.%u", (unsigned)(ip & 0xFF), (unsigned)(ip >> 8 & 0xFF),
                 (unsigned)(ip >> 16 & 0xFF), (unsigned)(ip >> 24));
    }
    const bool named = host && host[0];
    int n;
    if (named && ipText[0] && strcmp(host, ipText))
        n = port ? snprintf(out, len, "%s:%u (%s)", host, (unsigned)port, ipText) : snprintf(out, len, "%s (%s)", host, ipText);
    else if (named || ipText[0])
        n = port ? snprintf(out, len, "%s:%u", named ? host : ipText, (unsigned)port) : snprintf(out, len, "%s", named ? host : ipText);
    else
        n = snprintf(out, len, "%s", "");
    return n < 0 ? 0 : (size_t)n < len ? (size_t)n : len - 1;
}

size_t connErrSentence(const ConnErr& e, uint8_t lang, const char* target, const char* detail, char* out, size_t len)
{
    static const TextId keys[CE_COUNT] = {
        T_ce_other, T_ce_dns, T_ce_refused, T_ce_refused_mqtt, T_ce_timeout, T_ce_unreachable, T_ce_no_socket,
        T_ce_reset, T_ce_tls, T_ce_tls_cert, T_ce_no_reply, T_ce_retry_ok, T_ce_no_wifi, T_ce_http_auth,
        T_ce_http_not_found, T_ce_http_rate, T_ce_http_server, T_ce_http_other, T_ce_rejected, T_ce_mqtt_protocol,
        T_ce_mqtt_client_id, T_ce_mqtt_unavailable, T_ce_mqtt_login, T_ce_mqtt_denied, T_ce_wifi_not_found,
        T_ce_wifi_password, T_ce_wifi_weak, T_ce_wifi_refused, T_ce_lora_no_join, T_ce_lora_keys, T_ce_lora_radio,
        T_ce_lora_duty, T_ce_no_https, T_ce_other };
    if (!len) return 0;
    char code[64];
    connErrCode(e, code, sizeof(code));
    const char* s = TL(lang, keys[e.kind < CE_COUNT ? (int)e.kind : (int)CE_OTHER]);
    const bool t = target && target[0], d = detail && detail[0];
    const int n = snprintf(out, len, "%s%s%s%s%s%s%s%s", t ? target : "", t ? ": " : "", s,
                           d ? ": \xE2\x80\x9C" : "", d ? detail : "", d ? "\xE2\x80\x9D" : "", code[0] ? " " : "", code);
    return n < 0 ? 0 : (size_t)n < len ? (size_t)n : len - 1;
}
