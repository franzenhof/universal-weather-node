// connProbe() of conn_error.h: one test TCP connection with lwIP sockets, so
// a failed connect gets its real reason (WiFiClient / HTTPClient only say
// "connect failed"). Device only.
#include "conn_error.h"
#include "dns_resolve.h"
#include <WiFi.h>
#include <errno.h>
#include <fcntl.h>
#include <lwip/sockets.h>

ConnErr connProbe(const char* host, uint16_t port, uint32_t timeoutMs)
{
    ConnErr e;
    e.port = port;
    if (WiFi.status() != WL_CONNECTED) { e.kind = CE_NO_WIFI; return e; }
    IPAddress ip;
    if (!dnsResolve(host, ip)) { e.kind = CE_DNS; return e; }   // with a time limit (dns_resolve.h)
    e.ip = (uint32_t)ip;
    const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) { e.kind = CE_NO_SOCKET; e.sysKind = CS_ERRNO; e.sys = errno; return e; }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = e.ip;
    int err = connect(s, (struct sockaddr*)&a, sizeof(a)) == 0 ? 0 : errno;
    bool timedOut = false;
    if (err == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval tv = { (time_t)(timeoutMs / 1000), (suseconds_t)((timeoutMs % 1000) * 1000) };
        const int r = select(s + 1, nullptr, &w, nullptr, &tv);
        if (r == 0) { timedOut = true; err = 0; }
        else if (r < 0) err = errno;
        else {
            socklen_t l = sizeof(err);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &l) < 0) err = errno;
        }
    }
    close(s);
    if (timedOut) { e.kind = CE_TIMEOUT; return e; }
    if (err) { e.kind = connErrFromConnectErrno(err); e.sysKind = CS_ERRNO; e.sys = err; }
    return e;
}
