/* lib/tls.c -- see lib/tls.h.
 *
 * The client is compiled only where nob.c defines OSR_HAVE_BEARSSL (the
 * legacy-Windows tier, or NOB_TLS=1). Elsewhere this file is its parsers and
 * a stub reporting the transport unavailable, and the 63k lines of
 * thirdparty/bearssl.h are not compiled at all. That header is C89: its
 * amalgamation rewrote every `inline` to `static`.
 *
 * C89 + POSIX, and C89 + Win32.
 */
/* -std=c89 sets __STRICT_ANSI__, under which glibc hides getaddrinfo and
 * struct addrinfo. */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200112L
#endif
#endif

#include "tls.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "fetch.h"

/* --- pure parsers: no I/O, portable, unit-testable everywhere ------------ */

/* copy_truncated -- len bytes of src into out, cut to fit and terminated.
 * Unlike osr_copy_bounded it truncates rather than refuses. */
static void copy_truncated(char *out, unsigned long out_sz, const char *src,
                           unsigned long len) {
    if (out_sz == 0) return;
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, src, (size_t)len);
    out[len] = '\0';
}

/* default_port -- the port a URL of that scheme means when it names none. */
static int default_port(const char *scheme) {
    return strcmp(scheme, "http") == 0 ? 80 : 443;
}

/* dir_len -- how much of path is its directory: up to and including the
 * last '/' before any query or fragment, and at least 1. */
static unsigned long dir_len(const char *path) {
    unsigned long n = (unsigned long)strcspn(path, "?#");
    while (n > 0 && path[n - 1] != '/') n--;
    return n > 0 ? n : 1;
}

int osr_url_split(const char *url, char *scheme, unsigned long scheme_sz,
                  char *host, unsigned long host_sz, int *port, char *path,
                  unsigned long path_sz) {
    const char *sep;
    const char *host_start;
    const char *host_end;
    const char *colon;
    const char *slash;

    if (url == NULL) return 0;
    sep = strstr(url, "://");
    if (sep == NULL) return 0;

    copy_truncated(scheme, scheme_sz, url, (unsigned long)(sep - url));
    host_start = sep + 3;

    /* Honouring userinfo@ would carry credentials through a redirect chain;
     * refuse rather than read the wrong host out of the string. */
    if (memchr(host_start, '@', strcspn(host_start, "/")) != NULL) return 0;

    slash = strchr(host_start, '/');
    host_end = (slash != NULL) ? slash : host_start + strlen(host_start);

    colon = memchr(host_start, ':', (size_t)(host_end - host_start));
    if (colon != NULL) {
        *port = atoi(colon + 1);
        if (*port <= 0 || *port > 65535) return 0;
        host_end = colon;
    } else {
        *port = default_port(scheme);
    }
    copy_truncated(host, host_sz, host_start,
                   (unsigned long)(host_end - host_start));
    if (host[0] == '\0') return 0;

    if (slash == NULL) slash = "/";
    copy_truncated(path, path_sz, slash, (unsigned long)strlen(slash));
    return 1;
}

int osr_url_resolve(const char *base, const char *location, char *out,
                    unsigned long out_sz) {
    char scheme[16];
    char host[256];
    char path[2048];
    int port;
    unsigned long keep;
    const char *sep;

    if (location == NULL || location[0] == '\0' || out_sz == 0) return 0;
    out[0] = '\0';

    /* Absolute only when "://" comes before the path: "/a?next=https://b" is
     * root-relative. */
    sep = strstr(location, "://");
    if (sep != NULL && sep < location + strcspn(location, "/?#"))
        return osr_copy_bounded(out, out_sz, location);
    if (!osr_url_split(base, scheme, sizeof(scheme), host, sizeof(host), &port,
                       path, sizeof(path))) {
        return 0;
    }

    if (strlen(scheme) + 3 + strlen(host) + 16 >= out_sz) return 0;
    if (location[0] == '/' && location[1] == '/') {
        sprintf(out, "%s:", scheme); /* "//host/x" names its own host */
    } else {
        sprintf(out, "%s://%s", scheme, host);
        if (port != default_port(scheme))
            sprintf(out + strlen(out), ":%d", port);
    }

    keep = location[0] == '/' ? 0 : dir_len(path);
    if (strlen(out) + keep + strlen(location) >= out_sz) return 0;
    strncat(out, path, (size_t)keep);
    strcat(out, location);
    return 1;
}

#ifdef OSR_HAVE_BEARSSL

/* --- the client ---------------------------------------------------------- */

#ifdef _WIN32
#ifndef WINVER
#define WINVER 0x0501
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#define WIN32_LEAN_AND_MEAN

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
/* BSD sockets say the same three things with other names. */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <unistd.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define closesocket(s) close(s)
#endif

#include "../thirdparty/bearssl.h"

/* The CA bundle, turned into an array by nob (build/cacert_pem.c out of
 * thirdparty/cacert.pem). Declared rather than included so that this unit
 * does not have to exist twice for the POSIX build. */
extern const unsigned char osr_cacert_pem[];
extern const unsigned long osr_cacert_pem_len;

#define MAX_REDIRECTS    5
#define TLS_TIMEOUT_SECS 30

int osr_tls_available(void) { return 1; }

int osr_tls_needed(void) {
    const char *forced = env_str("OSR_TLS", "");
#ifdef _WIN32
    OSVERSIONINFOA vi;
#endif

    if (strcmp(forced, "bearssl") == 0) return 1;
    if (strcmp(forced, "system") == 0) return 0;
#ifndef _WIN32
    return 0;
#else
    memset(&vi, 0, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    /* From 8.1 on GetVersionExA reports 6.2, still past Vista: the only
     * question asked here. */
    if (!GetVersionExA(&vi)) return 0;
    return vi.dwMajorVersion < 6;
#endif
}

/* --- trust anchors, decoded from the bundle at first use ----------------- */

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} Blob;

/* blob_add -- append len bytes of data to b, growing it; 0 when out of
 * memory. */
static int blob_add(Blob *b, const void *data, size_t len) {
    if (b->len + len > b->cap) {
        size_t cap = (b->cap == 0) ? 1024 : b->cap;
        unsigned char *grown;
        while (cap < b->len + len) cap *= 2;
        grown = (unsigned char *)realloc(b->data, cap);
        if (grown == NULL) return 0;
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    return 1;
}

/* blob_sink -- blob_add as a BearSSL decoder destination; ctx is the Blob. */
static void blob_sink(void *ctx, const void *data, size_t len) {
    blob_add((Blob *)ctx, data, len);
}

static br_x509_trust_anchor *g_anchors = NULL;
static size_t g_anchor_count = 0;
static int g_anchors_tried = 0;

/* copy_pkey -- a deep copy of an RSA or EC key into dst, which then owns its
 * buffers. 0 for any other key type or when out of memory, holding nothing.
 */
static int copy_pkey(br_x509_pkey *dst, const br_x509_pkey *src) {
    switch (src->key_type) {
    case BR_KEYTYPE_RSA:
        dst->key_type = BR_KEYTYPE_RSA;
        dst->key.rsa.nlen = src->key.rsa.nlen;
        dst->key.rsa.elen = src->key.rsa.elen;
        dst->key.rsa.n = (unsigned char *)malloc(src->key.rsa.nlen);
        dst->key.rsa.e = (unsigned char *)malloc(src->key.rsa.elen);
        if (dst->key.rsa.n == NULL || dst->key.rsa.e == NULL) {
            free(dst->key.rsa.n);
            free(dst->key.rsa.e);
            return 0;
        }
        memcpy(dst->key.rsa.n, src->key.rsa.n, src->key.rsa.nlen);
        memcpy(dst->key.rsa.e, src->key.rsa.e, src->key.rsa.elen);
        return 1;
    case BR_KEYTYPE_EC:
        dst->key_type = BR_KEYTYPE_EC;
        dst->key.ec.curve = src->key.ec.curve;
        dst->key.ec.qlen = src->key.ec.qlen;
        dst->key.ec.q = (unsigned char *)malloc(src->key.ec.qlen);
        if (dst->key.ec.q == NULL) return 0;
        memcpy(dst->key.ec.q, src->key.ec.q, src->key.ec.qlen);
        return 1;
    default: return 0;
    }
}

/* add_anchor -- one DER certificate from the bundle into g_anchors; 0 when it
 * was dropped. A root with a key type other than RSA or EC is dropped rather
 * than failing the load: those two are the ones that matter. */
static int add_anchor(const unsigned char *der, size_t der_len) {
    br_x509_decoder_context dc;
    Blob dn;
    br_x509_pkey *pk;
    br_x509_trust_anchor ta;
    br_x509_trust_anchor *grown;

    memset(&dn, 0, sizeof(dn));
    br_x509_decoder_init(&dc, blob_sink, &dn);
    br_x509_decoder_push(&dc, der, der_len);
    pk = br_x509_decoder_get_pkey(&dc);
    memset(&ta, 0, sizeof(ta));
    if (pk == NULL || !copy_pkey(&ta.pkey, pk)) {
        free(dn.data);
        return 0;
    }
    ta.dn.data = dn.data;
    ta.dn.len = dn.len;
    ta.flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;

    grown = (br_x509_trust_anchor *)realloc(
        g_anchors, (g_anchor_count + 1) * sizeof(br_x509_trust_anchor));
    if (grown == NULL) {
        free(dn.data);
        return 0;
    }
    g_anchors = grown;
    g_anchors[g_anchor_count++] = ta;
    return 1;
}

/* load_anchors -- decode the compiled-in bundle into g_anchors, once per
 * process: ~120 roots, a few milliseconds even on XP-era hardware, paid only
 * by a process that fetches. 1 when any root loaded. */
static int load_anchors(void) {
    br_pem_decoder_context pc;
    Blob der;
    size_t off;
    int in_cert;

    if (g_anchors_tried) return g_anchor_count > 0;
    g_anchors_tried = 1;

    memset(&der, 0, sizeof(der));
    br_pem_decoder_init(&pc);
    in_cert = 0;
    off = 0;
    while (off < (size_t)osr_cacert_pem_len) {
        size_t pushed = br_pem_decoder_push(&pc, osr_cacert_pem + off,
                                            (size_t)osr_cacert_pem_len - off);
        off += pushed;
        switch (br_pem_decoder_event(&pc)) {
        case BR_PEM_BEGIN_OBJ:
            in_cert = (strcmp(br_pem_decoder_name(&pc), "CERTIFICATE") == 0);
            der.len = 0;
            br_pem_decoder_setdest(&pc, in_cert ? blob_sink : NULL,
                                   in_cert ? &der : NULL);
            break;
        case BR_PEM_END_OBJ:
            if (in_cert && der.len > 0) add_anchor(der.data, der.len);
            in_cert = 0;
            break;
        case BR_PEM_ERROR:
            free(der.data);
            osr_warnf("CA bundle is not readable PEM -- HTTPS will not work");
            return 0;
        default: break;
        }
    }
    free(der.data);
    if (g_anchor_count == 0) osr_warnf("CA bundle held no usable roots");
    return g_anchor_count > 0;
}

/* --- socket -------------------------------------------------------------- */

/* winsock_up -- start Winsock once per process; 1 when it is up, always on
 * POSIX. */
static int winsock_up(void) {
#ifdef _WIN32
    static int started = 0;
    WSADATA wsa;

    if (started) return 1;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    started = 1;
#endif
    return 1;
}

/* sock_deadline -- a TLS_TIMEOUT_SECS receive and send timeout on sock, as
 * curl and WinINet have: else a host that accepts and then says nothing (a
 * captive portal, a dropping firewall) blocks br_sslio_read forever.
 * ponytail: connect() is not bounded, the OS gives up after a minute or two;
 * make it non-blocking with a select() if that wait ever matters. */
static void sock_deadline(SOCKET sock) {
#ifdef _WIN32
    DWORD ms = TLS_TIMEOUT_SECS * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms));
#else
    struct timeval tv;
    tv.tv_sec = TLS_TIMEOUT_SECS;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

/* tcp_connect -- a socket connected to host:port through the first address
 * that answers, with sock_deadline's timeouts; INVALID_SOCKET on failure. */
static SOCKET tcp_connect(const char *host, int port) {
    struct addrinfo hints;
    struct addrinfo *res;
    struct addrinfo *p;
    char service[16];
    SOCKET sock;

    if (!winsock_up()) return INVALID_SOCKET;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    sprintf(service, "%d", port);

    res = NULL;
    if (getaddrinfo(host, service, &hints, &res) != 0 || res == NULL)
        return INVALID_SOCKET;

    sock = INVALID_SOCKET;
    for (p = res; p != NULL; p = p->ai_next) {
        sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock == INVALID_SOCKET) continue;
        if (connect(sock, p->ai_addr, (int)p->ai_addrlen) == 0) break;
        closesocket(sock);
        sock = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (sock != INVALID_SOCKET) sock_deadline(sock);
    return sock;
}

/* sock_read -- BearSSL's read callback over the SOCKET in ctx: the bytes
 * received, or -1 on an error and on a clean close alike, since either way
 * nothing more will arrive. */
static int sock_read(void *ctx, unsigned char *buf, size_t len) {
    SOCKET sock = *(SOCKET *)ctx;
    int got = (int)recv(sock, (char *)buf, len, 0);
    if (got <= 0) return -1;
    return got;
}

/* sock_write -- BearSSL's write callback: the bytes sent, or -1. */
static int sock_write(void *ctx, const unsigned char *buf, size_t len) {
    SOCKET sock = *(SOCKET *)ctx;
    int sent = (int)send(sock, (const char *)buf, len, 0);
    if (sent <= 0) return -1;
    return sent;
}

/* --- one request --------------------------------------------------------- */

typedef struct {
    int status;
    long content_length;
    char location[2048];
} Response;

/* http_request -- the request line and headers into out, which must hold
 * 2048 bytes: the %.Ns widths bound the text. HTTP/1.0, which a server may
 * not answer chunked, so the body needs no de-chunker.
 * ponytail: costs keep-alive, which a one-shot download does not want; move
 * to 1.1 and add a de-chunker if a server ever needs it. */
static void http_request(char *out, const char *method, const char *host,
                         const char *path) {
    sprintf(out,
            "%s %.1500s HTTP/1.0\r\n"
            "Host: %.250s\r\n"
            "User-Agent: os-rice/1.0\r\n"
            "Accept: */*\r\n"
            "Connection: close\r\n\r\n",
            method, path, host);
}

/* parse_response_head -- the status, Content-Length and Location of a
 * response head into rsp. */
static void parse_response_head(const char *head, Response *rsp) {
    const char *sp;

    rsp->status = 0;
    rsp->content_length = osr_parse_content_length(head);
    osr_parse_location(head, rsp->location, sizeof(rsp->location));

    sp = strchr(head, ' ');
    if (sp != NULL) rsp->status = atoi(sp + 1);
}

/* read_head -- the response head, through its blank line, into head as a
 * string; 1 when complete, 0 on a read error or a head longer than head_sz.
 * Byte by byte: the engine buffers, so this costs a memcpy a byte, and it
 * stops at the blank line without reading into the body. */
static int read_head(br_sslio_context *ioc, char *head, size_t head_sz) {
    size_t len = 0;
    int done = 0;

    while (!done) {
        unsigned char c;
        if (br_sslio_read(ioc, &c, 1) < 0) break;
        if (len + 1 >= head_sz) break;
        head[len++] = (char)c;
        done = len >= 4 && memcmp(head + len - 4, "\r\n\r\n", 4) == 0;
    }
    head[len] = '\0';
    return done;
}

/* read_body -- the body to sink, block by block, until the stream ends.
 * OSR_NET_ERR when sink aborted, else OSR_NET_OK: a close without
 * close_notify is ordinary on the public web, and the size check in
 * osr_fetch_download is what catches a truncated file. */
static int read_body(br_sslio_context *ioc, osr_tls_sink sink, void *ctx) {
    char body[8192];

    for (;;) {
        int got = br_sslio_read(ioc, body, sizeof(body));
        if (got <= 0) return OSR_NET_OK;
        if (!sink(ctx, body, (unsigned long)got)) return OSR_NET_ERR;
    }
}

/* https_once -- connect, send, read one response into rsp, and its body to
 * sink when it is a 2xx (sink NULL for a HEAD). OSR_NET_OK or OSR_NET_ERR. */
static int https_once(const char *host, int port, const char *path,
                      const char *method, osr_tls_sink sink, void *ctx,
                      Response *rsp) {
    /* Over 40 lines: one connection's lifetime, its engine contexts are
     * locals torn down on every exit. */
    static unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    br_sslio_context ioc;
    SOCKET sock;
    char request[2048];
    char head[16384];
    int rc = OSR_NET_OK;

    if (!load_anchors()) return OSR_NET_ERR;
    sock = tcp_connect(host, port);
    if (sock == INVALID_SOCKET) {
        osr_warnf("cannot reach %s:%d", host, port);
        return OSR_NET_ERR;
    }

    br_ssl_client_init_full(&sc, &xc, g_anchors, g_anchor_count);
    br_ssl_engine_set_buffer(&sc.eng, iobuf, sizeof(iobuf), 1);
    br_ssl_client_reset(&sc, host, 0);
    br_sslio_init(&ioc, &sc.eng, sock_read, &sock, sock_write, &sock);

    http_request(request, method, host, path);
    if (br_sslio_write_all(&ioc, request, strlen(request)) != 0
        || br_sslio_flush(&ioc) != 0) {
        osr_warnf("TLS handshake with %s failed (error %d)", host,
                  br_ssl_engine_last_error(&sc.eng));
        closesocket(sock);
        return OSR_NET_ERR;
    }
    if (!read_head(&ioc, head, sizeof(head))) {
        osr_warnf("no HTTP response from %s (TLS error %d)", host,
                  br_ssl_engine_last_error(&sc.eng));
        closesocket(sock);
        return OSR_NET_ERR;
    }

    parse_response_head(head, rsp);
    if (sink != NULL && rsp->status >= 200 && rsp->status < 300)
        rc = read_body(&ioc, sink, ctx);
    br_sslio_close(&ioc);
    closesocket(sock);
    return rc;
}

/* https_hop -- one request to url, which must be https://, its response head
 * into rsp. OSR_NET_OK, or OSR_NET_ERR after a warning. */
static int https_hop(const char *url, osr_tls_sink sink, void *ctx,
                     Response *rsp) {
    char scheme[16];
    char host[256];
    char path[2048];
    int port;

    if (!osr_url_split(url, scheme, sizeof(scheme), host, sizeof(host), &port,
                       path, sizeof(path))) {
        osr_warnf("cannot parse URL: %s", url);
        return OSR_NET_ERR;
    }
    if (strcmp(scheme, "https") != 0) {
        osr_warnf("this transport speaks HTTPS only, not %s: %s", scheme, url);
        return OSR_NET_ERR;
    }
    memset(rsp, 0, sizeof(*rsp));
    return https_once(host, port, path, sink == NULL ? "HEAD" : "GET", sink,
                      ctx, rsp);
}

int osr_tls_get(const char *url, osr_tls_sink sink, void *ctx, char *final_url,
                unsigned long final_sz, long *content_length) {
    char current[2048];
    char next[2048];
    int hop;

    if (final_url != NULL && final_sz > 0) final_url[0] = '\0';
    if (content_length != NULL) *content_length = -1;
    if (url == NULL) return OSR_NET_ERR;
    copy_truncated(current, sizeof(current), url, (unsigned long)strlen(url));

    for (hop = 0; hop <= MAX_REDIRECTS; hop++) {
        Response rsp;
        int rc = https_hop(current, sink, ctx, &rsp);
        if (rc != OSR_NET_OK) return rc;

        if (rsp.status >= 300 && rsp.status < 400 && rsp.location[0] != '\0') {
            if (!osr_url_resolve(current, rsp.location, next, sizeof(next))) {
                osr_warnf("cannot follow redirect to: %s", rsp.location);
                return OSR_NET_ERR;
            }
            copy_truncated(current, sizeof(current), next,
                           (unsigned long)strlen(next));
            continue;
        }

        if (final_url != NULL)
            copy_truncated(final_url, final_sz, current,
                           (unsigned long)strlen(current));
        if (content_length != NULL) *content_length = rsp.content_length;
        if (rsp.status < 200 || rsp.status >= 300) {
            osr_warnf("HTTP %d for %s", rsp.status, current);
            return OSR_NET_ERR;
        }
        return OSR_NET_OK;
    }

    osr_warnf("too many redirects starting at %s", url);
    return OSR_NET_ERR;
}

#else /* !OSR_HAVE_BEARSSL */

/* POSIX runs curl or wget and a current Windows has WinINet, each with a
 * current TLS, so only the parsers above are built. */

int osr_tls_available(void) { return 0; }
int osr_tls_needed(void) { return 0; }

int osr_tls_get(const char *url, osr_tls_sink sink, void *ctx, char *final_url,
                unsigned long final_sz, long *content_length) {
    (void)url;
    (void)sink;
    (void)ctx;
    if (final_url != NULL && final_sz > 0) final_url[0] = '\0';
    if (content_length != NULL) *content_length = -1;
    return OSR_NET_UNSUPPORTED;
}

#endif /* OSR_HAVE_BEARSSL */
