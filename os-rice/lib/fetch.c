/* lib/fetch.c -- downloads: fetch a URL to a buffer, to a file, or into
 * another program's stdin, and resolve what a redirect points at.
 *
 * Two I/O halves. POSIX shells out to curl or wget, picking whichever the box
 * has and installing one when it has neither; what matters there is the argv
 * it builds. Windows calls WinINet: there is no curl to assume, and the system
 * HTTP stack already knows the machine's proxy. Either half hands an https://
 * URL to lib/tls.c where the system cannot reach it.
 *
 * The parsers, the GitHub lookup and the lib/tls.c sinks sit above the split:
 * they are string work over whatever a transport returned
 * (test/unit_c/net_parse_test.c, test/unit_c/net_test.c).
 *
 * C89 + POSIX, and C89 + Win32.
 */

/* Feature macro before any header: glibc <features.h> sets it itself
 * once a header is in, and redefining it after that warns. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "fetch.h"
#include "common.h"
#include "cmds.h"
#include "module.h"
#include "tls.h"

/* --- the parsers, shared -------------------------------------------------- */

void osr_url_filename(const char *url, char *out, unsigned long out_sz) {
    const char *slash;
    const char *q;
    unsigned long len;

    if (out == NULL || out_sz == 0) return;
    if (url == NULL) {
        out[0] = '\0';
        return;
    }

    slash = strrchr(url, '/');
    slash = (slash != NULL) ? slash + 1 : url;
    q = strchr(slash, '?');
    len =
        (q != NULL) ? (unsigned long)(q - slash) : (unsigned long)strlen(slash);
    if (len >= out_sz) len = out_sz - 1;

    memcpy(out, slash, len);
    out[len] = '\0';
}

/* ci_starts_with -- does s start with prefix, ASCII case ignored? */
static int ci_starts_with(const char *s, const char *prefix) {
    unsigned long i;
    for (i = 0; prefix[i] != '\0'; i++) {
        char a = s[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

/* find_last_header_value -- the value of the last header_block line starting
 * with prefix (case ignored), leading blanks skipped, its length in *val_len.
 * NULL when no line does. The last wins: a redirect chain repeats the header
 * block, and the last one describes the final response. */
static const char *find_last_header_value(const char *header_block,
                                          const char *prefix,
                                          unsigned long *val_len) {
    const char *p;
    const char *result;
    unsigned long result_len;
    unsigned long prefix_len;

    *val_len = 0;
    if (header_block == NULL) return NULL;

    result = NULL;
    result_len = 0;
    prefix_len = (unsigned long)strlen(prefix);
    p = header_block;

    while (*p != '\0') {
        const char *line_start = p;
        const char *line_end;
        unsigned long line_len;

        line_end = strchr(p, '\n');
        if (line_end == NULL) line_end = p + strlen(p);
        line_len = (unsigned long)(line_end - line_start);
        if (line_len > 0 && line_start[line_len - 1] == '\r') line_len--;

        if (line_len >= prefix_len && ci_starts_with(line_start, prefix)) {
            const char *v = line_start + prefix_len;
            const char *v_end = line_start + line_len;
            while (v < v_end && (*v == ' ' || *v == '\t')) v++;
            result = v;
            result_len = (unsigned long)(v_end - v);
        }

        p = (*line_end == '\0') ? line_end : line_end + 1;
    }

    *val_len = result_len;
    return result;
}

long osr_parse_content_length(const char *header_block) {
    unsigned long val_len;
    const char *v;
    char buf[32];
    unsigned long i;
    long result;

    v = find_last_header_value(header_block, "content-length:", &val_len);
    if (v == NULL || val_len == 0) return -1;

    if (val_len >= sizeof(buf)) val_len = sizeof(buf) - 1;
    for (i = 0; i < val_len; i++) buf[i] = v[i];
    buf[val_len] = '\0';

    result = atol(buf);
    return result < 0 ? -1 : result;
}

void osr_parse_location(const char *header_block, char *out,
                        unsigned long out_sz) {
    unsigned long val_len;
    const char *v;
    unsigned long end;
    unsigned long i;

    if (out == NULL || out_sz == 0) return;
    out[0] = '\0';

    v = find_last_header_value(header_block, "location:", &val_len);
    if (v == NULL) return;

    end = val_len;
    for (i = 0; i < val_len; i++) {
        if (v[i] == ' ' || v[i] == '\t') {
            end = i;
            break;
        }
    }
    if (end >= out_sz) end = out_sz - 1;

    memcpy(out, v, end);
    out[end] = '\0';
}

/* --- the JSON field and the version lookup over it, shared --------------- */

int osr_json_string_field(Str *out, const char *json, const char *key) {
    Str pat;
    const char *p;
    int found = 0;

    str_init(&pat);
    str_addzz(&pat, "\"", key, "\"", (const char *)NULL);
    p = json;
    while ((p = strstr(p, str_text(&pat))) != NULL) {
        p += pat.len;
        while (*p != '\0' && is_space(*p)) p++;
        if (*p != ':') continue;
        p++;
        while (*p != '\0' && is_space(*p)) p++;
        if (*p != '"') continue;
        p++;
        while (*p != '\0' && *p != '"') str_addc(out, *p++);
        found = 1;
        break;
    }
    str_free(&pat);
    return found;
}

/* github_tag_via_redirect -- the tag github.com/<repo>/releases/latest
 * redirects to, appended to out; 0 when there is none. Asked before the API:
 * api.github.com allows 60 unauthenticated requests an hour per IP, which a
 * shared CI runner exhausts with other people's jobs, and github.com is not
 * metered that way. A repo with no release (no /tag/ in the target) or a
 * downloader with no HEAD (busybox wget) reads as no answer. */
static int github_tag_via_redirect(Str *out, const char *repo) {
    static const char marker[] = "/releases/tag/";
    Str url, resolved;
    const char *tag;
    int ok = 0;

    str_initv(&url, &resolved, (Str *)NULL);
    str_addz(&url, "https://github.com/");
    str_addzz(&url, repo, "/releases/latest", (const char *)NULL);
    if (osr_fetch_final_url(&resolved, str_text(&url))) {
        tag = strstr(str_text(&resolved), marker);
        if (tag != NULL) {
            tag += sizeof(marker) - 1;
            if (*tag != '\0') {
                str_addz(out, tag);
                ok = 1;
            }
        }
    }
    str_freev(&url, &resolved, (Str *)NULL);
    return ok;
}

/* github_tag -- osr_github_latest's body; quiet drops the "could not resolve"
 * warning for osr_github_latest_quiet. */
static int github_tag(Str *out, const char *repo, int quiet) {
    Str url, json;

    if (osr_theme_only()) return !osr_theme_only_skip("github_latest");

    if (github_tag_via_redirect(out, repo)) return 1;

    str_init(&url);
    str_addz(&url, "https://api.github.com/repos/");
    str_addzz(&url, repo, "/releases/latest", (const char *)NULL);
    str_init(&json);
    osr_fetch_buffer(&json, str_text(&url));
    if (osr_json_string_field(out, str_text(&json), "tag_name")) {
        str_freev(&json, &url, (Str *)NULL);
        return 1;
    }
    /* A repo with no published release 404s on releases/latest; its tags
     * still answer, and the first one is the newest. */
    str_reset(&json);
    str_reset(&url);
    str_addz(&url, "https://api.github.com/repos/");
    str_addzz(&url, repo, "/tags", (const char *)NULL);
    osr_fetch_buffer(&json, str_text(&url));
    if (osr_json_string_field(out, str_text(&json), "name")) {
        str_freev(&json, &url, (Str *)NULL);
        return 1;
    }
    str_freev(&json, &url, (Str *)NULL);
    if (!quiet)
        osr_warnf("github_latest: could not resolve a tag for %s", repo);
    return 0;
}

int osr_github_latest(Str *out, const char *repo) {
    return github_tag(out, repo, 0);
}

int osr_github_latest_quiet(Str *out, const char *repo) {
    return github_tag(out, repo, 1);
}

/* --- sinks for lib/tls.c, shared ------------------------------------------ */

/* sink_to_file -- an osr_tls_get sink writing to the FILE * in ctx; 0 on a
 * short write. */
static int sink_to_file(void *ctx, const char *data, unsigned long len) {
    return fwrite(data, 1, (size_t)len, (FILE *)ctx) == (size_t)len;
}

/* tls_to_file -- a whole download through lib/tls.c. Returns OSR_NET_*, and
 * removes dest on failure so a half file never passes a size check. */
static int tls_to_file(const char *url, const char *dest) {
    FILE *out = fopen(dest, "wb");
    int rc;

    if (out == NULL) return OSR_NET_ERR;
    rc = osr_tls_get(url, sink_to_file, out, NULL, 0, NULL);
    if (fclose(out) != 0) rc = OSR_NET_ERR;
    if (rc != OSR_NET_OK) remove(dest);
    return rc;
}

#ifndef _WIN32

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

/* PROGRESS_MIN_DEFAULT -- below this ($OSR_PROGRESS_MIN_BYTES), a download
 * prints no progress: a meter for a 30 KB tarball is noise. */
#define PROGRESS_MIN_DEFAULT 1048576L /* 1 MiB */

/* POLL_SLICE_NS -- how often the download loop looks, as opposed to how often
 * it prints, so a download that finishes inside the print interval (every
 * stubbed one in the test suite) does not wait out the rest of it. */
#define POLL_SLICE_NS       100000000L /* 0.1s */
#define POLL_SLICES_PER_SEC 10

/* DOWNLOAD_ATTEMPTS -- how many runs osr_fetch_download gives a transfer that
 * keeps dropping while it still makes progress. */
#define DOWNLOAD_ATTEMPTS 3

/* external_backend -- the downloader program this box has, "" for none. The
 * in-process one (lib/tls.c) is not one of these: it needs no program and is
 * chosen by use_own_tls below. */
static const char *external_backend(void) {
    if (osr_have_cmd("curl")) return "curl";
    if (osr_have_cmd("wget")) return "wget";
    if (osr_have_cmd("busybox")) {
        /* `busybox wget --help` fails when this busybox was built without the
         * applet. */
        Str out;
        int ok;
        char *probe[4];
        probe[0] = (char *)"busybox";
        probe[1] = (char *)"wget";
        probe[2] = (char *)"--help";
        probe[3] = NULL;
        str_init(&out);
        ok = osr_run_capture(probe, &out);
        str_free(&out);
        if (ok) return "busybox-wget";
    }
    return "";
}

/* use_own_tls -- should this URL go through lib/tls.c rather than a
 * downloader program? Only for https:// with the client built in (NOB_TLS=1),
 * and then when $OSR_TLS=bearssl asks for it (osr_tls_needed) or the box has
 * no downloader at all. $OSR_TLS=system opts out of both, read here because
 * the no-downloader fallback never asks osr_tls_needed; the test harness pins
 * it so its downloader-less sandbox never opens a real socket. */
static int use_own_tls(const char *url) {
    if (url == NULL || strncmp(url, "https://", 8) != 0) return 0;
    if (!osr_tls_available()) return 0;
    if (strcmp(env_str("OSR_TLS", ""), "system") == 0) return 0;
    return osr_tls_needed() || *external_backend() == '\0';
}

const char *osr_fetch_backend(void) {
    if (use_own_tls("https://")) return "bearssl";
    return external_backend();
}

const char *osr_fetch_ensure(void) {
    const char *d = osr_fetch_backend();
    const char *curl[2];

    if (*d != '\0') return d;
    /* A side-effect install: its output must not pollute a fetch stream, so
     * lib/pkg.c's installer writes to stderr. */
    curl[0] = "curl";
    curl[1] = NULL;
    osr_pkg_install(curl);
    return osr_fetch_backend();
}

/* sink_to_str -- an osr_tls_get sink appending to the Str in ctx. */
static int sink_to_str(void *ctx, const char *data, unsigned long len) {
    str_add((Str *)ctx, data, (size_t)len);
    return 1;
}

/* fetch_argv -- the backend's "stream this URL to stdout" argv, into argv
 * and NULL-terminated. */
static void fetch_argv(const char *backend, const char *url, char *argv[5]) {
    size_t n = 0;
    if (strcmp(backend, "curl") == 0) {
        argv[n++] = (char *)"curl";
        argv[n++] = (char *)"-fsSL";
        argv[n++] = (char *)url;
    } else if (strcmp(backend, "wget") == 0) {
        argv[n++] = (char *)"wget";
        argv[n++] = (char *)"-qO-";
        argv[n++] = (char *)url;
    } else {
        argv[n++] = (char *)"busybox";
        argv[n++] = (char *)"wget";
        argv[n++] = (char *)"-qO-";
        argv[n++] = (char *)url;
    }
    argv[n] = NULL;
}

pid_t osr_fetch_child(const char *backend, const char *url, int write_fd) {
    pid_t pid;
    char *argv[5];

    fetch_argv(backend, url, argv);
    osr_log_argv(argv);
    pid = osr_fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        dup2(write_fd, 1);
        close(write_fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    return pid;
}

/* fetch_stdout -- stream a URL's body to this process's stdout. Returns 1 on
 * success, 0 on a failed fetch or under the theme-only flag. */
static int fetch_stdout(const char *url) {
    const char *backend;
    char *argv[5];

    if (osr_theme_only()) return !osr_theme_only_skip("osr_fetch_stdout");
    if (use_own_tls(url)) {
        Str body;
        int rc;
        str_init(&body);
        rc = osr_tls_get(url, sink_to_str, &body, NULL, 0, NULL) == OSR_NET_OK;
        if (rc) fwrite(str_text(&body), 1, body.len, stdout);
        str_free(&body);
        return rc;
    }
    backend = osr_fetch_ensure();

    if (*backend == '\0') {
        osr_warn("no downloader found (need curl, wget, or busybox)");
        return 0;
    }
    fetch_argv(backend, url, argv);
    return osr_run(argv) == 0;
}

/* fetch_pipe -- osr_fetch_pipe_user/_root's body: the downloader forked onto
 * a pipe that argv reads, argv run as root when as_root is set. */
static int fetch_pipe(const char *url, char *const argv[], int as_root) {
    const char *backend;
    int fds[2];
    pid_t dl;
    int rc;

    if (osr_theme_only()) return osr_theme_only_skip("osr_fetch_stdout | ...");
    backend = osr_fetch_ensure();
    /* A pipe needs a child writing the far end while this process runs the
     * reader, and lib/tls.c is a blocking in-process call, so this one shape
     * still wants a downloader program. */
    if (*backend == '\0' || strcmp(backend, "bearssl") == 0) {
        osr_warn("no downloader found (need curl, wget, or busybox)");
        return 0;
    }
    if (pipe(fds) != 0) return 0;
    dl = osr_fetch_child(backend, url, fds[1]);
    close(fds[1]);
    if (dl < 0) {
        close(fds[0]);
        return 0;
    }
    rc =
        as_root ? osr_run_root_in(argv, fds[0]) : osr_run_user_in(argv, fds[0]);
    close(fds[0]);
    (void)osr_wait(dl);
    return rc == 0;
}

int osr_fetch_pipe_user(const char *url, char *const argv[]) {
    return fetch_pipe(url, argv, 0);
}

int osr_fetch_pipe_root(const char *url, char *const argv[]) {
    return fetch_pipe(url, argv, 1);
}

int osr_fetch_buffer(Str *out, const char *url) {
    const char *backend;
    char *argv[5];

    if (osr_theme_only()) return !osr_theme_only_skip("osr_fetch_stdout");
    if (use_own_tls(url))
        return osr_tls_get(url, sink_to_str, out, NULL, 0, NULL) == OSR_NET_OK;
    backend = osr_fetch_ensure();

    if (*backend == '\0') {
        osr_warn("no downloader found (need curl, wget, or busybox)");
        return 0;
    }
    fetch_argv(backend, url, argv);
    return osr_run_capture(argv, out);
}

/* download_argv -- the backend's "write this URL to dest" argv, into argv
 * and NULL-terminated. */
static void download_argv(const char *backend, const char *url,
                          const char *dest, char *argv[12]) {
    size_t n = 0;
    if (strcmp(backend, "curl") == 0) {
        argv[n++] = (char *)"curl";
        argv[n++] = (char *)"-fsSL";
        argv[n++] = (char *)"-o";
        argv[n++] = (char *)dest;
        /* A dead CDN node otherwise holds the connect for minutes with the
         * meter at 0%; a retry lands on another. */
        argv[n++] = (char *)"--connect-timeout";
        argv[n++] = (char *)"5";
        argv[n++] = (char *)"--retry";
        argv[n++] = (char *)"3";
        /* --retry restarts a dropped transfer from byte 0; the next attempt
         * of osr_fetch_download resumes it from the partial file instead. */
        argv[n++] = (char *)"-C";
        argv[n++] = (char *)"-";
        argv[n++] = (char *)url;
    } else if (strcmp(backend, "wget") == 0) {
        argv[n++] = (char *)"wget";
        argv[n++] = (char *)"-qO";
        argv[n++] = (char *)dest;
        argv[n++] = (char *)url;
    } else {
        argv[n++] = (char *)"busybox";
        argv[n++] = (char *)"wget";
        argv[n++] = (char *)"-qO";
        argv[n++] = (char *)dest;
        argv[n++] = (char *)url;
    }
    argv[n] = NULL;
}

/* add_probe_limits -- the curl options of a metadata probe: a dead CDN node
 * (GitHub's release-assets host drops some connections outright) is given up
 * on after 5 seconds and retried, rather than eating the whole 20. */
static void add_probe_limits(char **argv, size_t *n) {
    argv[(*n)++] = (char *)"--connect-timeout";
    argv[(*n)++] = (char *)"5";
    argv[(*n)++] = (char *)"--retry";
    argv[(*n)++] = (char *)"2";
    argv[(*n)++] = (char *)"--max-time";
    argv[(*n)++] = (char *)"20";
}

/* head_block -- the response headers of a HEAD, one block per redirect hop,
 * CRs stripped. Empty when the downloader has no header-only mode (busybox
 * wget) or the host rejects a HEAD. */
static void head_block(Str *out, const char *url) {
    const char *backend = osr_fetch_backend();
    Str raw;
    char *argv[12];
    size_t n = 0, i;

    if (strcmp(backend, "curl") == 0) {
        argv[n++] = (char *)"curl";
        argv[n++] = (char *)"-fsSLI";
        add_probe_limits(argv, &n);
        argv[n++] = (char *)url;
    } else if (strcmp(backend, "wget") == 0) {
        /* wget prints the headers on stderr under --spider -S. */
        argv[n++] = (char *)"wget";
        argv[n++] = (char *)"--spider";
        argv[n++] = (char *)"-S";
        argv[n++] = (char *)"--timeout=20";
        argv[n++] = (char *)"-q";
        argv[n++] = (char *)"-O";
        argv[n++] = (char *)"/dev/null";
        argv[n++] = (char *)url;
    } else {
        return;
    }
    argv[n] = NULL;

    str_init(&raw);
    if (strcmp(backend, "wget") == 0)
        osr_run_capture_err(argv, &raw);
    else
        osr_run_capture(argv, &raw);
    for (i = 0; i < raw.len; i++) {
        if (raw.p[i] != '\r') str_addc(out, raw.p[i]);
    }
    str_free(&raw);
}

/* range_size -- the total in the Content-Range of a one-byte ranged GET, -1
 * when there is none. For hosts that stall on HEAD (GitHub's release-assets
 * CDN) but answer a GET at once; --max-filesize stops a server that ignores
 * the range from sending the whole body. curl only.
 * shortcut: wget has no such probe here; add one if a wget box needs it. */
static long range_size(const char *url) {
    Str head;
    char *argv[18];
    const char *v;
    const char *slash;
    unsigned long len;
    long size = -1;
    size_t i, n = 0;

    if (strcmp(osr_fetch_backend(), "curl") != 0) return -1;
    argv[n++] = (char *)"curl";
    argv[n++] = (char *)"-sSL";
    argv[n++] = (char *)"-r";
    argv[n++] = (char *)"0-0";
    argv[n++] = (char *)"--max-filesize";
    argv[n++] = (char *)"1";
    add_probe_limits(argv, &n);
    argv[n++] = (char *)"-D";
    argv[n++] = (char *)"-";
    argv[n++] = (char *)"-o";
    argv[n++] = (char *)"/dev/null";
    argv[n++] = (char *)url;
    argv[n] = NULL;

    str_init(&head);
    (void)osr_run_capture(argv, &head);
    for (i = 0; i < head.len; i++)
        if (head.p[i] == '\r') head.p[i] = ' ';
    v = find_last_header_value(str_text(&head), "content-range:", &len);
    slash = v != NULL ? memchr(v, '/', len) : NULL;
    if (slash != NULL && slash[1] >= '0' && slash[1] <= '9')
        size = atol(slash + 1);
    str_free(&head);
    return size;
}

long osr_fetch_remote_size(const char *url) {
    Str head;
    long size;

    if (use_own_tls(url)) {
        long len = -1;
        if (osr_tls_get(url, NULL, NULL, NULL, 0, &len) != OSR_NET_OK)
            return -1;
        return len;
    }
    str_init(&head);
    head_block(&head, url);
    size = osr_parse_content_length(str_text(&head));
    str_free(&head);
    return size > 0 ? size : range_size(url);
}

int osr_fetch_final_url(Str *out, const char *url) {
    Str head;
    char buf[2048];

    if (use_own_tls(url)) {
        buf[0] = '\0';
        if (osr_tls_get(url, NULL, NULL, buf, sizeof(buf), NULL) != OSR_NET_OK)
            return 0;
        if (buf[0] == '\0') return 0;
        str_addz(out, buf);
        return 1;
    }
    str_init(&head);
    head_block(&head, url);
    buf[0] = '\0';
    osr_parse_location(str_text(&head), buf, sizeof(buf));
    str_free(&head);
    if (buf[0] == '\0') return 0;
    str_addz(out, buf);
    return 1;
}

/* file_size -- bytes in a file, 0 when it does not exist yet. */
static long file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (long)st.st_size;
}

/* wait_slices -- waitpid(WNOHANG) on pid once per POLL_SLICE_NS, at most
 * slices times. Returns pid once reaped (*status filled in), -1 on error, 0
 * while it still runs. Not kill(pid, 0): that succeeds forever on an unreaped
 * zombie. */
static pid_t wait_slices(pid_t pid, int *status, long slices) {
    struct timespec ts;
    pid_t done = 0;

    ts.tv_sec = 0;
    ts.tv_nsec = POLL_SLICE_NS;
    while (slices-- > 0) {
        done = waitpid(pid, status, WNOHANG);
        if (done != 0) break;
        nanosleep(&ts, NULL);
    }
    return done;
}

/* report_progress -- print dest's progress line when its percentage of total
 * differs from last. Returns the percentage, the next call's last. */
static long report_progress(const char *name, const char *dest, long total,
                            long last) {
    long now = file_size(dest);
    long pct = total > 0 ? now * 100 / total : 100;

    if (pct > 100) pct = 100;
    if (pct != last) osr_meter_line(name, now, total);
    return pct;
}

/* download_run -- one run of the downloader argv into dest, a progress line
 * under name per poll when total reaches min_bytes. Returns 1 on exit 0. */
static int download_run(char *argv[], const char *name, const char *dest,
                        long total, long min_bytes) {
    long slices = env_long("OSR_DOWNLOAD_POLL", 3) * POLL_SLICES_PER_SEC;
    long last = -1;
    pid_t pid, done;
    int status;

    if (total < min_bytes) return osr_run(argv) == 0;

    osr_log_argv(argv);
    fflush(stdout);
    pid = fork();
    if (pid < 0) return osr_run(argv) == 0;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    /* Whole lines polled off the growing file, not the downloader's meter:
     * every backend redraws with \r, which the live window (a tail over a log
     * file) renders as one endless line. */
    if (slices <= 0) slices = POLL_SLICES_PER_SEC;
    while ((done = wait_slices(pid, &status, slices)) == 0)
        last = report_progress(name, dest, total, last);
    if (done != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return 0;

    /* The finished size, always: a transfer that completed inside the first
     * interval printed nothing, and a meter that never closes reads as an
     * install that stopped halfway. */
    (void)report_progress(name, dest, total, last);
    return 1;
}

int osr_fetch_download(const char *url, const char *dest, long expected) {
    const char *backend;
    char *argv[12];
    long total = expected, before;
    long min_bytes = env_long("OSR_PROGRESS_MIN_BYTES", PROGRESS_MIN_DEFAULT);
    char name[512];
    int attempt;

    if (osr_theme_only()) return !osr_theme_only_skip("osr_download");
    /* shortcut: no progress meter over lib/tls.c, whose transfer is blocking
     * and in process; fork like the argv path if a big one ever looks hung. */
    if (use_own_tls(url)) return tls_to_file(url, dest) == OSR_NET_OK;
    backend = osr_fetch_ensure();

    if (*backend == '\0') {
        osr_warn("no downloader found (need curl, wget, or busybox)");
        return 0;
    }
    download_argv(backend, url, dest, argv);
    if (total <= 0) total = osr_fetch_remote_size(url);
    if (total < 0) total = 0;
    /* Each line names the file: several steps download something, and a bare
     * percentage in the live window says nothing about which. */
    osr_url_filename(url, name, sizeof(name));

    /* A leftover from an older run is not this file's start: -C - would
     * resume onto it. Only a run that added bytes earns another: a 404
     * writes nothing and fails once. */
    (void)unlink(dest);
    for (attempt = 1; attempt <= DOWNLOAD_ATTEMPTS; attempt++) {
        before = file_size(dest);
        if (download_run(argv, name, dest, total, min_bytes)) return 1;
        if (file_size(dest) <= before || attempt == DOWNLOAD_ATTEMPTS) break;
        osr_warnf("%s dropped at %ld bytes - retrying", name, file_size(dest));
    }
    return 0;
}

/* net_usage -- the `osr net` help, to stderr. Returns 2. */
static int net_usage(void) {
    fputs("usage: osr net <subcommand> [args]\n\n", stderr);
    fputs("  backend                     which downloader this box has\n",
          stderr);
    fputs(
        "  download <url> <dest> [n]   fetch to a file, with progress when big\n",
        stderr);
    fputs("  fetch <url>                 stream the payload to stdout\n",
          stderr);
    fputs("  size <url>                  Content-Length a HEAD reports\n",
          stderr);
    fputs("  final-url <url>             where a redirecting URL lands\n",
          stderr);
    fputs("  github-latest <owner/repo>  the newest release tag\n", stderr);
    return 2;
}

int osr_net_main(int argc, char **argv) {
    if (argc < 2) return net_usage();

    if (strcmp(argv[1], "backend") == 0 && argc == 2) {
        const char *b = osr_fetch_backend();
        printf("%s\n", b);
        return *b != '\0' ? 0 : 1;
    }
    if (strcmp(argv[1], "download") == 0 && (argc == 4 || argc == 5)) {
        long expected = argc == 5 ? atol(argv[4]) : 0;
        return osr_fetch_download(argv[2], argv[3], expected) ? 0 : 1;
    }
    if (strcmp(argv[1], "fetch") == 0 && argc == 3) {
        return fetch_stdout(argv[2]) ? 0 : 1;
    }
    if (strcmp(argv[1], "size") == 0 && argc == 3) {
        long n = osr_fetch_remote_size(argv[2]);
        if (n < 0) return 1;
        printf("%ld\n", n);
        return 0;
    }
    if (strcmp(argv[1], "final-url") == 0 && argc == 3) {
        Str out;
        int ok;
        str_init(&out);
        ok = osr_fetch_final_url(&out, argv[2]);
        if (ok) printf("%s\n", str_text(&out));
        str_free(&out);
        return ok ? 0 : 1;
    }
    if (strcmp(argv[1], "github-latest") == 0 && argc == 3) {
        Str out;
        int ok;
        str_init(&out);
        ok = osr_github_latest(&out, argv[2]);
        if (ok) printf("%s", str_text(&out));
        str_free(&out);
        return ok ? 0 : 1;
    }
    return net_usage();
}

#else /* _WIN32 */

/* --- the WinINet half ---------------------------------------------------- */

#include <fcntl.h>
#include <io.h>

#ifndef WINVER
#define WINVER 0x0501 /* Windows XP floor */
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <wininet.h>
#include <stdio.h>

/* wininet_open_session -- a WinINet session with the system's proxy settings,
 * NULL on failure; the caller closes it. */
static HINTERNET wininet_open_session(void) {
    return InternetOpenA("os-rice/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL,
                         NULL, 0);
}

/* use_own_tls -- should this URL go through lib/tls.c rather than WinINet?
 * Only an https:// one on a Windows whose schannel cannot finish a modern
 * handshake (XP stops at TLS 1.0: osr_tls_needed). Elsewhere WinINet knows the
 * proxy and the root store, and plain http:// is not broken anywhere. */
static int use_own_tls(const char *url) {
    return url != NULL && strncmp(url, "https://", 8) == 0
           && osr_tls_available() && osr_tls_needed();
}

typedef struct {
    char *buf;
    unsigned long len;
    unsigned long cap;
} BufSink;

/* sink_to_buffer -- an osr_tls_get sink growing the BufSink in ctx, always
 * with room for a closing NUL. 0 when out of memory. */
static int sink_to_buffer(void *ctx, const char *data, unsigned long len) {
    BufSink *b = (BufSink *)ctx;

    if (b->len + len + 1 > b->cap) {
        unsigned long cap = (b->cap == 0) ? 16384UL : b->cap;
        char *grown;
        while (cap < b->len + len + 1) cap *= 2;
        grown = (char *)realloc(b->buf, cap);
        if (grown == NULL) return 0;
        b->buf = grown;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, data, (size_t)len);
    b->len += len;
    return 1;
}

int osr_download(const char *url, const char *dest_path) {
    /* Over 40 lines: two WinINet handles and a file, unwound on failure. */
    HINTERNET hSession;
    HINTERNET hUrl;
    FILE *fp;
    char buf[8192];
    DWORD read_bytes;
    int rc;

    if (url == NULL || dest_path == NULL) return OSR_NET_ERR;
    if (use_own_tls(url)) return tls_to_file(url, dest_path);

    hSession = wininet_open_session();
    if (hSession == NULL) return OSR_NET_ERR;

    hUrl = InternetOpenUrlA(hSession, url, NULL, 0,
                            INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD,
                            0);
    if (hUrl == NULL) {
        InternetCloseHandle(hSession);
        return OSR_NET_ERR;
    }

    fp = fopen(dest_path, "wb");
    if (fp == NULL) {
        InternetCloseHandle(hUrl);
        InternetCloseHandle(hSession);
        return OSR_NET_ERR;
    }

    rc = OSR_NET_OK;
    for (;;) {
        if (!InternetReadFile(hUrl, buf, sizeof(buf), &read_bytes)) {
            rc = OSR_NET_ERR;
            break;
        }
        if (read_bytes == 0) break;
        if (fwrite(buf, 1, read_bytes, fp) != read_bytes) {
            rc = OSR_NET_ERR;
            break;
        }
    }

    fclose(fp);
    InternetCloseHandle(hUrl);
    InternetCloseHandle(hSession);
    return rc;
}

/* wininet_to_sink -- read url's body through WinINet into sink. Returns
 * OSR_NET_*. */
static int wininet_to_sink(const char *url, BufSink *sink) {
    HINTERNET hSession;
    HINTERNET hUrl;
    char chunk[8192];
    DWORD read_bytes;
    int rc = OSR_NET_OK;

    hSession = wininet_open_session();
    if (hSession == NULL) return OSR_NET_ERR;
    hUrl = InternetOpenUrlA(hSession, url, NULL, 0,
                            INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD,
                            0);
    if (hUrl == NULL) {
        InternetCloseHandle(hSession);
        return OSR_NET_ERR;
    }

    for (;;) {
        if (!InternetReadFile(hUrl, chunk, sizeof(chunk), &read_bytes)) {
            rc = OSR_NET_ERR;
            break;
        }
        if (read_bytes == 0) break;
        if (!sink_to_buffer(sink, chunk, read_bytes)) {
            rc = OSR_NET_ERR;
            break;
        }
    }

    InternetCloseHandle(hUrl);
    InternetCloseHandle(hSession);
    return rc;
}

int osr_fetch_to_buffer(const char *url, char **out_buf,
                        unsigned long *out_len) {
    BufSink sink;
    int rc;

    *out_buf = NULL;
    *out_len = 0;
    if (url == NULL) return OSR_NET_ERR;

    memset(&sink, 0, sizeof(sink));
    if (use_own_tls(url))
        rc = osr_tls_get(url, sink_to_buffer, &sink, NULL, 0, NULL);
    else
        rc = wininet_to_sink(url, &sink);
    if (rc == OSR_NET_OK && sink.buf == NULL) {
        sink.buf = (char *)malloc(1);
        if (sink.buf == NULL) rc = OSR_NET_ERR;
    }
    if (rc != OSR_NET_OK) {
        free(sink.buf);
        return OSR_NET_ERR;
    }

    sink.buf[sink.len] = '\0';
    *out_buf = sink.buf;
    *out_len = sink.len;
    return OSR_NET_OK;
}

/* wininet_head_open -- crack url, connect, send a HEAD request. Returns the
 * still-live request handle, NULL on failure; the caller closes it and the
 * session and connection handles left in *hSession_out and *hConnect_out. */
static HINTERNET wininet_head_open(const char *url, HINTERNET *hSession_out,
                                   HINTERNET *hConnect_out) {
    /* Over 40 lines: three WinINet handles, each unwound on its own failure. */
    HINTERNET hSession;
    HINTERNET hConnect;
    HINTERNET hRequest;
    URL_COMPONENTSA uc;
    char host[256];
    char path[2048];
    DWORD flags;

    *hSession_out = NULL;
    *hConnect_out = NULL;

    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = sizeof(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = sizeof(path);

    if (!InternetCrackUrlA(url, 0, 0, &uc)) return NULL;

    hSession = wininet_open_session();
    if (hSession == NULL) return NULL;

    hConnect = InternetConnectA(hSession, host, uc.nPort, NULL, NULL,
                                INTERNET_SERVICE_HTTP, 0, 0);
    if (hConnect == NULL) {
        InternetCloseHandle(hSession);
        return NULL;
    }

    flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? INTERNET_FLAG_SECURE : 0;
    hRequest =
        HttpOpenRequestA(hConnect, "HEAD", path, NULL, NULL, NULL, flags, 0);
    if (hRequest == NULL) {
        InternetCloseHandle(hConnect);
        InternetCloseHandle(hSession);
        return NULL;
    }

    if (!HttpSendRequestA(hRequest, NULL, 0, NULL, 0)) {
        InternetCloseHandle(hRequest);
        InternetCloseHandle(hConnect);
        InternetCloseHandle(hSession);
        return NULL;
    }

    *hSession_out = hSession;
    *hConnect_out = hConnect;
    return hRequest;
}

int osr_final_url(const char *url, char *out, unsigned long out_sz) {
    HINTERNET hSession;
    HINTERNET hConnect;
    HINTERNET hRequest;
    DWORD dw_len;
    int rc;

    if (out == NULL || out_sz == 0) return OSR_NET_ERR;
    out[0] = '\0';
    if (url == NULL) return OSR_NET_ERR;

    if (use_own_tls(url))
        return osr_tls_get(url, NULL, NULL, out, out_sz, NULL);

    hRequest = wininet_head_open(url, &hSession, &hConnect);
    if (hRequest == NULL) return OSR_NET_ERR;

    rc = OSR_NET_ERR;
    dw_len = (DWORD)out_sz;
    if (InternetQueryOptionA(hRequest, INTERNET_OPTION_URL, out, &dw_len)) {
        rc = OSR_NET_OK;
    }

    InternetCloseHandle(hRequest);
    InternetCloseHandle(hConnect);
    InternetCloseHandle(hSession);
    return rc;
}

/* --- the fetch.h verbs, over the raw transport ---------------------------
 *
 * There is no downloader to choose and none to install: the transport is part
 * of the operating system.
 */

const char *osr_fetch_backend(void) {
    return (osr_tls_available() && osr_tls_needed()) ? "bearssl" : "wininet";
}
const char *osr_fetch_ensure(void) { return osr_fetch_backend(); }

int osr_fetch_buffer(Str *out, const char *url) {
    char *buf = NULL;
    unsigned long len = 0;

    if (osr_fetch_to_buffer(url, &buf, &len) != OSR_NET_OK || buf == NULL)
        return 0;
    str_add(out, buf, (size_t)len);
    free(buf);
    return 1;
}

/* fetch_stdout -- stream a URL's body to this process's stdout. Returns 1 on
 * success, 0 on a failed fetch or under the theme-only flag. */
static int fetch_stdout(const char *url) {
    Str body;
    int ok;

    str_init(&body);
    ok = osr_fetch_buffer(&body, url);
    if (ok) out_flush(&body);
    str_free(&body);
    return ok;
}

int osr_fetch_download(const char *url, const char *dest, long expected) {
    if (osr_theme_only()) return !osr_theme_only_skip("osr_download");
    if (osr_download(url, dest) != OSR_NET_OK) {
        osr_warnf("download failed: %s", url);
        return 0;
    }
    /* A proxy or a captive portal truncates a download that still succeeds. */
    if (expected > 0) {
        FILE *fp = fopen(dest, "rb");
        long got = -1;
        if (fp != NULL) {
            fseek(fp, 0, SEEK_END);
            got = ftell(fp);
            fclose(fp);
        }
        if (got != expected) {
            osr_warnf("download is %ld bytes, expected %ld: %s", got, expected,
                      url);
            remove(dest);
            return 0;
        }
    }
    return 1;
}

int osr_fetch_final_url(Str *out, const char *url) {
    char resolved[2048];

    if (osr_final_url(url, resolved, sizeof(resolved)) != OSR_NET_OK) return 0;
    str_reset(out);
    str_addz(out, resolved);
    return 1;
}

/* fetch_pipe -- osr_fetch_pipe_user/_root's body. With no fork to hold a
 * pipe's writing end, the body goes to a temp file fed to argv's stdin: argv
 * sees the same bytes, only not while they arrive, and every caller pipes an
 * installer script into a shell, which reads to the end before acting. */
static int fetch_pipe(const char *url, char *const argv[], int as_root) {
    Str tmp;
    int rc = 0;
    int fd;

    str_init(&tmp);
    str_addzz(&tmp, osr_tmpdir(), "/osr-pipe-", (const char *)NULL);
    str_addl(&tmp, osr_pid());

    if (!osr_fetch_download(url, str_text(&tmp), 0)) {
        str_free(&tmp);
        return 0;
    }

    fd = _open(str_text(&tmp), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        osr_warnf("cannot read what was downloaded from %s", url);
        remove(str_text(&tmp));
        str_free(&tmp);
        return 0;
    }
    rc = as_root ? osr_run_root_in(argv, fd) : osr_run_user_in(argv, fd);
    _close(fd);

    remove(str_text(&tmp));
    str_free(&tmp);
    return rc == 0;
}

int osr_fetch_pipe_user(const char *url, char *const argv[]) {
    return fetch_pipe(url, argv, 0);
}

int osr_fetch_pipe_root(const char *url, char *const argv[]) {
    return fetch_pipe(url, argv, 1);
}

/* net_usage -- the `osr net` help, to stderr. Returns 2. */
static int net_usage(void) {
    fputs("usage: osr net <subcommand> [args]\n\n", stderr);
    fputs("  get <url>                 print the body\n", stderr);
    fputs("  download <url> <dest>     write it to a file\n", stderr);
    fputs(
        "  final-url <url>           follow the redirects, print where it lands\n",
        stderr);
    fputs("  github-latest <owner/repo>  the newest release tag\n", stderr);
    fputs("  backend                   which transport this build uses\n",
          stderr);
    return 2;
}

int osr_net_main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "get") == 0) {
        return fetch_stdout(argv[2]) ? 0 : 1;
    }
    if (argc == 4 && strcmp(argv[1], "download") == 0) {
        return osr_fetch_download(argv[2], argv[3], 0) ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "final-url") == 0) {
        Str out;
        int ok;
        str_init(&out);
        ok = osr_fetch_final_url(&out, argv[2]);
        if (ok) {
            str_addc(&out, '\n');
            out_flush(&out);
        }
        str_free(&out);
        return ok ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "github-latest") == 0) {
        Str out;
        int ok;
        str_init(&out);
        ok = osr_github_latest(&out, argv[2]);
        if (ok) {
            str_addc(&out, '\n');
            out_flush(&out);
        }
        str_free(&out);
        return ok ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1], "backend") == 0) {
        printf("%s\n", osr_fetch_backend());
        return 0;
    }
    return net_usage();
}

#endif /* _WIN32 */
