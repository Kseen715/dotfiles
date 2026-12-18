/* lib/tls.h -- HTTPS for the systems whose own TLS stack is too old to talk
 * to anything.
 *
 * Windows XP's schannel stops at TLS 1.0, so WinINet (lib/fetch.c's transport
 * on any current Windows, where it knows the machine's proxy and root store)
 * cannot complete a handshake with a current host, and nothing on the box can
 * be configured around that. So this unit is a small HTTPS client that brings
 * its own: a socket from ws2_32, TLS 1.2 from the vendored BearSSL
 * (thirdparty/VENDOR.md), and trust anchors decoded at first use from the
 * Mozilla CA bundle compiled in beside it. lib/fetch.c routes to it where the
 * system transport cannot do the job (osr_tls_needed, osr_tls_available).
 *
 * It is not Windows-only: nob builds it into any target with NOB_TLS=1, and
 * on POSIX it is the fallback of a box with neither curl nor wget.
 *
 * The URL parsers are pure string work, asserted on whichever host runs the
 * suite.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_TLS_H
#define OSR_TLS_H

/* --- pure parsers -------------------------------------------------------- */

/* osr_url_split -- break url into its parts, each cut to its buffer. port is
 * the scheme's default (443/80) when the URL names none, and path is "/" when
 * it has none. 1 on a URL this client can act on, 0 otherwise (no scheme, no
 * host, a bad port, or userinfo, which a redirect would carry elsewhere).
 */
int osr_url_split(const char *url, char *scheme, unsigned long scheme_sz,
                  char *host, unsigned long host_sz, int *port, char *path,
                  unsigned long path_sz);

/* osr_url_resolve -- a Location: value against the URL it came from, which
 * may be absolute ("https://host/x"), network-path ("//host/x"),
 * root-relative ("/x") or relative ("x", against base's directory). 1 when
 * out holds a usable absolute URL, 0 when it would not fit. */
int osr_url_resolve(const char *base, const char *location, char *out,
                    unsigned long out_sz);

/* --- the transport ------------------------------------------------------- */

/* osr_tls_sink -- where a response body goes. Called with each block as it
 * arrives; return 0 to abort the transfer. */
typedef int (*osr_tls_sink)(void *ctx, const char *data, unsigned long len);

/* osr_tls_available -- 1 when this build carries the client below at all
 * (nob defined OSR_HAVE_BEARSSL), 0 when the file is only its parsers. */
int osr_tls_available(void);

/* osr_tls_needed -- 1 when this system's own HTTPS cannot be trusted to
 * connect and the client below should be used instead: Windows older than
 * Vista, or $OSR_TLS=bearssl for asking for it anywhere. 0 on a current
 * Windows, and on POSIX unless forced -- there the "no curl, no wget" case is
 * fetch.c's to spot, since only it knows what the box has. */
int osr_tls_needed(void);

/* osr_tls_get -- GET url, following up to 5 redirects, and hand the body to
 * sink. sink NULL asks for the headers only (a HEAD), which is what a size
 * or final-URL lookup wants. final_url and content_length are optional
 * outputs describing the response that was finally read; content_length is
 * -1 when the server did not say. Returns OSR_NET_* (see fetch.h).
 */
int osr_tls_get(const char *url, osr_tls_sink sink, void *ctx, char *final_url,
                unsigned long final_sz, long *content_length);

#endif /* OSR_TLS_H */
