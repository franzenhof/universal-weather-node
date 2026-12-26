#pragma once
// Plain-language connection errors for every output, network sensor, Wi-Fi,
// LoRaWAN and the update check: a ConnErr says what kind of failure it was
// (refused, no answer, unreachable, DNS, out of sockets, TLS, certificate,
// HTTP status, MQTT reply, Wi-Fi reason, LoRaWAN code) and keeps the
// technical codes; connErrText() makes the sentence for the status page and
// the log - target, what failed, the likely cause, what to check - which
// always ENDS with the codes in brackets, e.g. "(rc -2, errno 113)" or
// "(HTTP 503)". Users are weather enthusiasts, not IT people: the sentence
// carries the meaning, the code is for a support question.
// The classification is pure (test/firmware_connerror.cpp); the sentences
// are i18n texts (i18n/en.json "ce_*").
#include <stddef.h>
#include <stdint.h>

enum ConnErrKind : uint8_t {
    CE_NONE = 0,
    CE_DNS,              // the host name does not resolve
    CE_REFUSED,          // reachable, but nothing listens on the port (TCP RST)
    CE_REFUSED_MQTT,     // the same at an MQTT broker (Mosquitto 2 listens only locally by default)
    CE_TIMEOUT,          // no answer at all (wrong address, device off, firewall)
    CE_UNREACHABLE,      // no route (another network, fixed IP with a wrong gateway / mask)
    CE_NO_SOCKET,        // the node is out of connections (sockets) or memory
    CE_RESET,            // the other side closed the connection
    CE_TLS,              // the TLS handshake failed (not a TLS port, TLS version)
    CE_TLS_CERT,         // the certificate was not accepted (CA, name, clock)
    CE_NO_REPLY,         // connected, but no (valid) answer in time
    CE_RETRY_OK,         // failed, a test connection right after worked (a hiccup)
    CE_NO_WIFI,          // the node has no Wi-Fi connection
    CE_HTTP_AUTH,        // HTTP 401 / 403
    CE_HTTP_NOT_FOUND,   // HTTP 404
    CE_HTTP_RATE,        // HTTP 429
    CE_HTTP_SERVER,      // HTTP 5xx
    CE_HTTP_OTHER,       // any other HTTP error status
    CE_REJECTED,         // HTTP 2xx, but the reply says the data was not taken
    CE_MQTT_PROTOCOL,    // CONNACK 1: MQTT 3.1.1 not supported
    CE_MQTT_CLIENT_ID,   // CONNACK 2: client ID refused
    CE_MQTT_UNAVAILABLE, // CONNACK 3: broker unavailable
    CE_MQTT_LOGIN,       // CONNACK 4: bad user name / password
    CE_MQTT_DENIED,      // CONNACK 5: not authorised
    CE_WIFI_NOT_FOUND,   // the network (SSID) is not in range / not seen
    CE_WIFI_PASSWORD,    // handshake failed: wrong password (usually)
    CE_WIFI_WEAK,        // beacon timeout / connection lost: weak signal
    CE_WIFI_REFUSED,     // the access point refused the association
    CE_LORA_NO_JOIN,     // no join accept: no gateway / keys not registered
    CE_LORA_KEYS,        // join accept with a wrong MIC: AppKey does not match
    CE_LORA_RADIO,       // the radio chip did not answer / a radio error
    CE_LORA_DUTY,        // airtime / duty cycle used up
    CE_NO_HTTPS,         // the address says https:// where only http works (ESPHome event stream)
    CE_OTHER,            // anything else (the code tells)
    CE_COUNT
};

// What the code numbers are, for the bracket at the end
enum ConnCodeKind : uint8_t {
    CC_NONE = 0,
    CC_MQTT,       // "rc -2"
    CC_HTTP,       // "HTTP 503"; a negative HTTPClient code: "code -1"
    CC_RADIOLIB,   // "RadioLib -1116"
    CC_WIFI,       // "reason 15"
};
enum ConnSysKind : uint8_t { CS_NONE = 0, CS_ERRNO, CS_TLS };   // "errno 113" / "TLS -0x2700"

struct ConnErr {
    uint8_t  kind = CE_NONE;       // ConnErrKind
    uint8_t  codeKind = CC_NONE;   // ConnCodeKind
    uint8_t  sysKind = CS_NONE;    // ConnSysKind
    int32_t  code = 0;
    int32_t  sys = 0;              // errno / mbedTLS code
    uint32_t ip = 0;               // the address actually used (IPv4, network order as lwIP), 0 = unknown
    uint16_t port = 0;
};

// ---- classification (pure) ----
// errno of a failed TCP connect (lwIP over newlib: a closed port comes back
// as ECONNRESET, giving up on the SYN as ECONNABORTED)
uint8_t connErrFromConnectErrno(int e);
uint8_t connErrFromHttpStatus(int status);   // >= 400, else CE_NONE
uint8_t connErrFromHttpClient(int code);     // Arduino HTTPClient's negative codes
uint8_t connErrFromMqttRc(int rc);           // PubSubClient state(); -2 needs a probe (CE_OTHER)
uint8_t connErrFromTls(int mbedtlsErr);      // CE_TLS_CERT for X.509 / verify errors, else CE_TLS
uint8_t connErrFromWifiReason(int reason);   // wifi_err_reason_t
uint8_t connErrFromLora(int radiolibCode);   // RadioLib join / send codes
bool    connErrIsHttp(uint8_t kind);

// "(rc -2, errno 113)", "(HTTP 503)", "(RadioLib -1116)"; "" without any code
size_t connErrCode(const ConnErr& e, char* out, size_t len);
// short English reason for the APIs (/api/info lastError), e.g. "connection refused"
const char* connErrShort(uint8_t kind);
// "scheme://host:port/..." -> host and port (default 80 / 443 by the scheme); false = no host
bool connUrlHostPort(const char* url, char* host, size_t hostLen, uint16_t& port, bool& tls);

// "<target>: <sentence>: “<detail>” (<codes>)" in lang (TL()); target and
// detail optional (detail = a server's reply). Returns the length.
size_t connErrSentence(const ConnErr& e, uint8_t lang, const char* target, const char* detail, char* out, size_t len);
// "host:port" plus " (1.2.3.4)" when the address used differs from the host text
size_t connErrTarget(const char* host, uint16_t port, uint32_t ip, char* out, size_t len);

// ---- device (lwIP; src/conn_probe_esp.cpp) ----
// A test TCP connection to host:port (DNS, then a non-blocking connect with
// the timeout): CE_NONE = the port answered (closed again at once), else why
// not, with the errno and the address used. Blocks up to timeoutMs (+ DNS).
ConnErr connProbe(const char* host, uint16_t port, uint32_t timeoutMs);
