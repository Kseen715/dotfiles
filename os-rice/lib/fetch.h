/* lib/fetch.h -- downloads: fetch a URL through whatever transport this system
 * has, and the version lookups built on that.
 *
 * The transport is not part of the contract. POSIX runs curl or wget,
 * installing one when the box has neither; Windows calls WinINet, which is
 * already there and already knows the machine's proxy. Either may hand an
 * https:// URL to lib/tls.c instead.
 *
 * Two layers:
 *
 *   osr_fetch_*   the verbs a module or builder uses. They log, they respect
 *                 the theme-only flag, and they return 1 on success.
 *   osr_download / osr_fetch_to_buffer / osr_final_url
 *                 the raw WinINet transport underneath, answering in
 *                 OSR_NET_*, for a Windows caller that needs the status.
 *
 * The parsers are pure string handling with no I/O and no OS dependency, so
 * they are asserted on whichever host runs the suite.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_FETCH_H
#define OSR_FETCH_H

#include <sys/types.h>

#include "common.h"

#define OSR_NET_OK          0
#define OSR_NET_ERR         (-1)
#define OSR_NET_UNSUPPORTED (-2) /* lib/tls.c built without its client */

/* --- pure parsers: no I/O, portable, unit-testable everywhere ------------ */

/* osr_url_filename -- last path segment of url, query string stripped, into
 * out (truncated to out_sz - 1). "" for a NULL url. */
void osr_url_filename(const char *url, char *out, unsigned long out_sz);

/* osr_parse_content_length -- the last Content-Length value in a raw HTTP
 * header block (CRLF or LF lines, one block per redirect hop, so the last one
 * describes the payload). Returns -1 if absent. */
long osr_parse_content_length(const char *header_block);

/* osr_parse_location -- last Location: value in a raw header block into out,
 * cut at the first blank and truncated to fit; "" when none is present. */
void osr_parse_location(const char *header_block, char *out,
                        unsigned long out_sz);

/* osr_json_string_field -- the first `"<key>": "<value>"` in a JSON blob,
 * appended to out. Returns 1 when found. Not a JSON parser (no escapes), but
 * enough for the vendor release feeds the builders read. */
int osr_json_string_field(Str *out, const char *json, const char *key);

/* --- the verbs ------------------------------------------------------------ */

/* osr_fetch_backend -- the transport a fetch would use: "curl", "wget",
 * "busybox-wget", "bearssl" (lib/tls.c), "wininet", or "" when none. */
const char *osr_fetch_backend(void);

/* osr_fetch_ensure -- osr_fetch_backend, installing curl first when the box
 * has no transport, so a script:/tarball: row works on a minimal image. "" when
 * that install failed too. */
const char *osr_fetch_ensure(void);

/* osr_fetch_buffer -- a URL's body, appended to out. Returns 1 on success, 0
 * on a failed fetch or under the theme-only flag. */
int osr_fetch_buffer(Str *out, const char *url);

/* osr_fetch_pipe_user -- `<fetch url> | <argv>`, the command run as the riced
 * account: an upstream installer script piped into an interpreter rather than
 * saved first. Returns 1 when the command exited 0; like a shell pipeline's
 * `$?`, the downloader's own status is not part of it. */
int osr_fetch_pipe_user(const char *url, char *const argv[]);

/* osr_fetch_pipe_root -- osr_fetch_pipe_user with the command run as root. */
int osr_fetch_pipe_root(const char *url, char *const argv[]);

/* osr_fetch_download -- url to dest. POSIX: expected is the size when the
 * caller knows it, 0 to ask the server, and a progress line is printed every
 * poll for anything at least $OSR_PROGRESS_MIN_BYTES. Windows: a nonzero
 * expected must match the file's size or dest is removed. Returns 1 on
 * success. */
int osr_fetch_download(const char *url, const char *dest, long expected);

/* osr_fetch_final_url -- where a redirecting URL lands, appended to out (on
 * Windows, out is replaced). 0 when nothing redirects or no HEAD is
 * possible. */
int osr_fetch_final_url(Str *out, const char *url);

/* osr_github_latest -- the newest release tag of owner/repo, appended to out:
 * the github.com redirect first, then the API's latest release, then its
 * newest tag. Returns 1 when found, else warns and returns 0 (0 without a
 * warning under the theme-only flag). */
int osr_github_latest(Str *out, const char *repo);

/* osr_github_latest_quiet -- osr_github_latest without the warning, for a
 * builder that falls back to another route when the lookup fails. */
int osr_github_latest_quiet(Str *out, const char *repo);

#ifndef _WIN32
/* pid_t is POSIX-only and there is no fork on Windows, so these two stay
 * behind the guard; every caller is inside `#ifndef _WIN32` too. */

/* osr_fetch_child -- fork the downloader named by backend (curl, wget,
 * busybox-wget) with its stdout on write_fd, for a payload that is piped
 * rather than saved. Returns its pid, -1 when the fork failed; the caller
 * closes write_fd and reaps the child. */
pid_t osr_fetch_child(const char *backend, const char *url, int write_fd);

/* osr_fetch_remote_size -- Content-Length of url from a HEAD (the last hop of
 * a redirect chain), -1 when unknown. */
long osr_fetch_remote_size(const char *url);

#else /* _WIN32 */

/* osr_download -- fetch url to dest_path. Returns OSR_NET_*. */
int osr_download(const char *url, const char *dest_path);

/* osr_fetch_to_buffer -- fetch url into a malloc'd, NUL-terminated buffer the
 * caller frees. Returns OSR_NET_*; *out_buf is NULL and *out_len is 0 on
 * failure. */
int osr_fetch_to_buffer(const char *url, char **out_buf,
                        unsigned long *out_len);

/* osr_final_url -- where url resolves after redirects, into out. Returns
 * OSR_NET_*. */
int osr_final_url(const char *url, char *out, unsigned long out_sz);

#endif /* _WIN32 */

#endif /* OSR_FETCH_H */
