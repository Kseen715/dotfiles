/* test/unit_c/tls_url_test.c -- lib/tls.c's URL handling, which decides
 * where a redirect chain goes. Platform-independent: the parsers sit outside
 * tls.c's #ifdef OSR_HAVE_BEARSSL.
 */
#include "../c_test.h"
#include "../../lib/tls.h"

/* test_split -- the parts of the URLs osr_url_split accepts. */
static void test_split(void) {
    char scheme[16];
    char host[256];
    char path[2048];
    int port;
    int ok;

    ok = osr_url_split("https://example.com/dl/foo.tar.gz", scheme,
                       sizeof(scheme), host, sizeof(host), &port, path,
                       sizeof(path));
    osr_t_eq_int("split: accepts an ordinary URL", ok, 1);
    osr_t_eq_str("split: scheme", scheme, "https");
    osr_t_eq_str("split: host", host, "example.com");
    osr_t_eq_int("split: default HTTPS port", port, 443);
    osr_t_eq_str("split: path", path, "/dl/foo.tar.gz");

    ok = osr_url_split("http://example.com", scheme, sizeof(scheme), host,
                       sizeof(host), &port, path, sizeof(path));
    osr_t_eq_int("split: accepts a bare host", ok, 1);
    osr_t_eq_int("split: default HTTP port", port, 80);
    osr_t_eq_str("split: missing path becomes /", path, "/");

    ok = osr_url_split("https://example.com:8443/x", scheme, sizeof(scheme),
                       host, sizeof(host), &port, path, sizeof(path));
    osr_t_eq_int("split: explicit port", ok, 1);
    osr_t_eq_str("split: host without the port", host, "example.com");
    osr_t_eq_int("split: port as given", port, 8443);
}

/* test_split_rejects -- the URLs this client must not act on. */
static void test_split_rejects(void) {
    char scheme[16];
    char host[256];
    char path[2048];
    int port;
    int ok;

    ok = osr_url_split("example.com/x", scheme, sizeof(scheme), host,
                       sizeof(host), &port, path, sizeof(path));
    osr_t_eq_int("split: rejects a URL with no scheme", ok, 0);

    /* Credentials in a URL would be carried across a redirect to whatever
     * host the server names, so they are refused rather than parsed. */
    ok = osr_url_split("https://user:pw@example.com/x", scheme, sizeof(scheme),
                       host, sizeof(host), &port, path, sizeof(path));
    osr_t_eq_int("split: rejects userinfo", ok, 0);

    ok = osr_url_split("https:///x", scheme, sizeof(scheme), host, sizeof(host),
                       &port, path, sizeof(path));
    osr_t_eq_int("split: rejects an empty host", ok, 0);
}

/* test_resolve -- each kind of Location against its base. */
static void test_resolve(void) {
    char out[512];
    int ok;

    ok = osr_url_resolve("https://a.example/dl/x.tar",
                         "https://b.example/y.tar", out, sizeof(out));
    osr_t_eq_int("resolve: absolute Location", ok, 1);
    osr_t_eq_str("resolve: absolute Location is taken as-is", out,
                 "https://b.example/y.tar");

    ok = osr_url_resolve("https://a.example/dl/x.tar", "/other/y.tar", out,
                         sizeof(out));
    osr_t_eq_int("resolve: root-relative Location", ok, 1);
    osr_t_eq_str("resolve: root-relative keeps the host", out,
                 "https://a.example/other/y.tar");

    ok = osr_url_resolve("https://a.example/dl/x.tar", "y.tar", out,
                         sizeof(out));
    osr_t_eq_int("resolve: relative Location", ok, 1);
    osr_t_eq_str("resolve: relative resolves against the directory", out,
                 "https://a.example/dl/y.tar");

    ok = osr_url_resolve("https://a.example:8443/dl/x", "/y", out, sizeof(out));
    osr_t_eq_int("resolve: non-default port", ok, 1);
    osr_t_eq_str("resolve: non-default port is kept", out,
                 "https://a.example:8443/y");

    ok = osr_url_resolve("https://a.example/x", "", out, sizeof(out));
    osr_t_eq_int("resolve: empty Location fails", ok, 0);

    ok = osr_url_resolve("https://a.example/dl/x", "/y", out, 12);
    osr_t_eq_int("resolve: refuses to truncate into a short buffer", ok, 0);
}

/* test_resolve_rfc3986 -- the reference forms a naive resolver gets wrong. */
static void test_resolve_rfc3986(void) {
    char out[512];
    int ok;

    ok = osr_url_resolve("https://a.example/dl/x", "//cdn.example/y", out,
                         sizeof(out));
    osr_t_eq_int("resolve: network-path Location", ok, 1);
    osr_t_eq_str("resolve: network-path names its own host", out,
                 "https://cdn.example/y");

    ok = osr_url_resolve("https://a.example/dl/x",
                         "/login?next=https://b.example/", out, sizeof(out));
    osr_t_eq_int("resolve: root-relative with a URL in its query", ok, 1);
    osr_t_eq_str("resolve: a \"://\" in the query does not make it absolute",
                 out, "https://a.example/login?next=https://b.example/");

    ok = osr_url_resolve("https://a.example/dl/x?from=/a/b", "y", out,
                         sizeof(out));
    osr_t_eq_int("resolve: relative against a base with a query", ok, 1);
    osr_t_eq_str("resolve: the base's query is not part of its directory", out,
                 "https://a.example/dl/y");

    ok = osr_url_resolve("https://a.example/x", "https://b.example/long", out,
                         12);
    osr_t_eq_int("resolve: refuses to truncate an absolute Location", ok, 0);
}

int main(void) {
    OSR_T_INIT();
    test_split();
    test_split_rejects();
    test_resolve();
    test_resolve_rfc3986();
    return osr_t_finish();
}
