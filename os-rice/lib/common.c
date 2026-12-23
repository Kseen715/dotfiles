/* lib/common.c -- see lib/common.h. Str, the environment, printf %b and the
 * log line shape are one body of C89; the questions only a kernel answers
 * (descriptors, terminal width, PATH lookup, running a program, console
 * color) have a POSIX and a Win32 body, kept together in the platform
 * section.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#define _DEFAULT_SOURCE  1
#define _BSD_SOURCE      1
#define _DARWIN_C_SOURCE 1
#endif

#include "common.h"

#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
/* ENABLE_VIRTUAL_TERMINAL_PROCESSING, spelled out: older mingw headers
 * predate it, and the core builds with whatever compiler the machine has. */
#define OSR_ENABLE_VT 0x0004
/* S_ISREG/S_ISDIR: MSVC's <sys/stat.h> has only the _S_IF* bits. Without
 * these, file_exists compiles with a mere C4013 warning and fails to link. */
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#else
/* <dirent.h>: MSVC has none, so osr_list_dir uses FindFirstFileA there. */
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define OSR_COLS_FLOOR    20 /* below this, fall back to 80 */
#define OSR_COLS_FALLBACK 80

/* The action log's first choice; the fallback lives under osr_tmpdir(). */
#define OSR_SYSTEM_LOG "/var/log/os-rice.log"
/* The bytes a shell word may hold without quoting. */
static const char sh_plain[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                               "abcdefghijklmnopqrstuvwxyz"
                               "0123456789_@%+=:,./-";

/* --- Str ------------------------------------------------------------- */

void osr_die_oom(void) {
    fputs("osr: out of memory\n", stderr);
    exit(1);
}

void str_init(Str *s) {
    s->p = NULL;
    s->len = 0;
    s->cap = 0;
}

/* str_need -- grow s, doubling, until extra more bytes and the NUL fit. */
static void str_need(Str *s, size_t extra) {
    size_t want = s->len + extra + 1;
    char *np;
    if (want <= s->cap) return;
    if (s->cap == 0) s->cap = 256;
    while (s->cap < want) s->cap *= 2;
    np = (char *)realloc(s->p, s->cap);
    if (np == NULL) osr_die_oom();
    s->p = np;
}

void str_add(Str *s, const char *b, size_t n) {
    if (n == 0) return;
    str_need(s, n);
    memcpy(s->p + s->len, b, n);
    s->len += n;
    s->p[s->len] = '\0';
}

void str_addz(Str *s, const char *z) { str_add(s, z, strlen(z)); }

void str_addc(Str *s, char c) { str_add(s, &c, 1); }

void str_addl(Str *s, long n) {
    char buf[32];
    sprintf(buf, "%ld", n);
    str_addz(s, buf);
}

void str_initv(Str *first, ...) {
    va_list ap;
    Str *s = first;
    va_start(ap, first);
    while (s != NULL) {
        str_init(s);
        s = va_arg(ap, Str *);
    }
    va_end(ap);
}

void str_freev(Str *first, ...) {
    va_list ap;
    Str *s = first;
    va_start(ap, first);
    while (s != NULL) {
        str_free(s);
        s = va_arg(ap, Str *);
    }
    va_end(ap);
}

/* str_addv -- append first, then each string of ap up to a NULL. */
static void str_addv(Str *s, const char *first, va_list ap) {
    const char *piece = first;
    while (piece != NULL) {
        str_addz(s, piece);
        piece = va_arg(ap, const char *);
    }
}

void str_setz(Str *s, const char *first, ...) {
    va_list ap;
    str_reset(s);
    va_start(ap, first);
    str_addv(s, first, ap);
    va_end(ap);
}

void str_addzz(Str *s, const char *first, ...) {
    va_list ap;
    va_start(ap, first);
    str_addv(s, first, ap);
    va_end(ap);
}

void str_addlines(Str *s, const char *const lines[]) {
    size_t i;
    for (i = 0; lines[i] != NULL; i++) str_addz(s, lines[i]);
}

void str_reset(Str *s) {
    s->len = 0;
    if (s->p != NULL) s->p[0] = '\0';
}

void str_free(Str *s) {
    free(s->p);
    str_init(s);
}

const char *str_text(const Str *s) { return s->p != NULL ? s->p : ""; }

void str_trim_trailing(Str *s, char c) {
    while (s->len > 0 && s->p[s->len - 1] == c) s->p[--s->len] = '\0';
}

void str_add_squeezed(Str *s, const char *p, size_t len) {
    size_t i = 0;
    int pending = 0; /* whitespace seen but not yet emitted */

    while (i < len && is_space(p[i])) i++;
    for (; i < len; i++) {
        if (is_space(p[i])) {
            pending = 1;
            continue;
        }
        /* A run becomes a space only once a non-space follows it, so a
         * trailing run adds nothing. */
        if (pending) {
            str_addc(s, ' ');
            pending = 0;
        }
        str_addc(s, p[i]);
    }
}

void out_flush(Str *s) {
    if (s->len > 0) fwrite(str_text(s), 1, s->len, stdout);
    fflush(stdout);
}

void err_flush(Str *s) {
    if (s->len > 0) fwrite(str_text(s), 1, s->len, stderr);
    fflush(stderr);
}

void sh_quote(Str *out, const char *value) {
    const char *p;
    str_addc(out, '\'');
    for (p = value; *p != '\0'; p++) {
        if (*p == '\'')
            str_addz(out, "'\\''");
        else
            str_addc(out, *p);
    }
    str_addc(out, '\'');
}

void sh_assign(Str *out, const char *name, const char *value) {
    str_addzz(out, name, "=", (const char *)NULL);
    sh_quote(out, value);
    str_addc(out, '\n');
}

/* --- printf %b ------------------------------------------------------- */

int expand_b(Str *out, const char *s) {
    const char *p;
    for (p = s; *p != '\0'; p++) {
        if (*p != '\\') {
            str_addc(out, *p);
            continue;
        }
        p++;
        switch (*p) {
        case '\0': str_addc(out, '\\'); return 0; /* trailing lone backslash */
        case 'a': str_addc(out, '\a'); break;
        case 'b': str_addc(out, '\b'); break;
        case 'c': return 1;
        case 'f': str_addc(out, '\f'); break;
        case 'n': str_addc(out, '\n'); break;
        case 'r': str_addc(out, '\r'); break;
        case 't': str_addc(out, '\t'); break;
        case 'v': str_addc(out, '\v'); break;
        case '\\': str_addc(out, '\\'); break;
        case '0': {
            int val = 0;
            int n = 0;
            while (n < 3 && p[1] >= '0' && p[1] <= '7') {
                val = val * 8 + (p[1] - '0');
                p++;
                n++;
            }
            str_addc(out, (char)val);
            break;
        }
        default:
            str_addc(out, '\\');
            str_addc(out, *p);
            break;
        }
    }
    return 0;
}

/* --- environment, terminal, palette ---------------------------------- */

const char *env_str(const char *name, const char *dflt) {
    const char *v = getenv(name);
    return (v != NULL && *v != '\0') ? v : dflt;
}

int env_is_set(const char *name) { return env_str(name, NULL) != NULL; }

long env_long(const char *name, long dflt) {
    const char *v = getenv(name);
    char *end;
    long n;
    if (v == NULL || *v == '\0') return dflt;
    n = strtol(v, &end, 10);
    if (*end != '\0') return dflt;
    return n;
}

const char *color(const char *name) { return env_str(name, ""); }

const char *const osr_palette_names[OSR_PALETTE_COUNT] = {
    "OSR_RED", "OSR_GREEN", "OSR_YELLOW", "OSR_CYAN", "OSR_DIM", "OSR_NC"
};

const char *const *osr_palette_values(int fd) {
    static const char *const on[OSR_PALETTE_COUNT] = {
        "\\033[0;31m", "\\033[0;32m", "\\033[0;33m",
        "\\033[0;36m", "\\033[2m",    "\\033[0m"
    };
    static const char *const off[OSR_PALETTE_COUNT] = {
        "", "", "", "", "", ""
    };
    return (osr_color_mode(fd) == OSR_COLOR_ANSI) ? on : off;
}

long term_cols(void) {
    /* $COLUMNS first: tput itself honours it before asking the terminal. */
    long cols = env_long("COLUMNS", 0);
    if (cols <= 0) cols = osr_term_cols_raw();
    if (cols < OSR_COLS_FLOOR) cols = OSR_COLS_FALLBACK;
    return cols;
}

/* --- the log line shape ---------------------------------------------- */

void tag_pad(Str *out, size_t tag_len) {
    size_t pad = tag_len;
    do {
        str_addc(out, ' ');
        pad++;
    } while (pad < OSR_TAG_WIDTH);
}

void log_line(Str *out, const char *color_env, const char *tag,
              const char *prefix, const char *msg) {
    size_t pad;
    if (expand_b(out, color(color_env))) return;
    str_addz(out, tag);
    /* %-8s: the padding sits INSIDE the colored run here, unlike tag_pad's.
     * Trailing spaces carry no color, so only the byte order differs. */
    for (pad = strlen(tag); pad < OSR_TAG_WIDTH; pad++) str_addc(out, ' ');
    if (expand_b(out, color("OSR_NC"))) return;
    if (prefix != NULL) str_addz(out, prefix);
    str_addzz(out, msg, "\n", (const char *)NULL);
}

int (*osr_log_hook)(const char *tag, const char *msg) = NULL;

/* --- the action log -------------------------------------------------- */

/* append_text -- len bytes onto the end of path, created 0600 when missing;
 * 1 on success. One write, so lines from forked children never interleave,
 * and a symlink is refused: the fallback sits in a shared /tmp. */
static int append_text(const char *path, const char *text, size_t len) {
    int fd;
    long n;

#ifdef _WIN32
    fd = _open(path, _O_WRONLY | _O_APPEND | _O_CREAT | _O_BINARY,
               _S_IREAD | _S_IWRITE);
    if (fd < 0) return 0;
    n = (long)_write(fd, text, (unsigned)len);
    _close(fd);
#else
    fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    n = (long)write(fd, text, len);
    close(fd);
#endif
    return n == (long)len;
}

const char *osr_action_log(void) {
    static char path[OSR_PATH_MAX];

    if (env_is_set("OSR_ACTION_LOG")) return env_str("OSR_ACTION_LOG", "");
    if (path[0] != '\0') return path;
    if (append_text(OSR_SYSTEM_LOG, "", 0)) {
        osr_copy_bounded(path, sizeof(path), OSR_SYSTEM_LOG);
        return path;
    }
#ifdef _WIN32
    osr_path_join(path, sizeof(path), osr_tmpdir(), "os-rice.log");
#else
    {
        /* /tmp is shared, and another user's 0600 file would refuse ours. */
        char name[48];
        sprintf(name, "os-rice-uid%ld.log", (long)getuid());
        osr_path_join(path, sizeof(path), osr_tmpdir(), name);
    }
#endif
    return path;
}

void osr_log_action(const char *tag, const char *msg) {
    char stamp[32];
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    Str line;

    if (tm == NULL
        || strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm) == 0)
        strcpy(stamp, "unknown-time");

    str_init(&line);
    str_addzz(&line, stamp, " [", (const char *)NULL);
    str_addl(&line, osr_pid());
    str_addzz(&line, "] ", tag, " ", msg, "\n", (const char *)NULL);
    append_text(osr_action_log(), str_text(&line), line.len);
    str_free(&line);
}

void osr_log_argv(char *const argv[]) {
    Str line;
    size_t i;

    str_init(&line);
    for (i = 0; argv[i] != NULL; i++) {
        if (i > 0) str_addc(&line, ' ');
        if (argv[i][0] != '\0' && argv[i][strspn(argv[i], sh_plain)] == '\0')
            str_addz(&line, argv[i]);
        else
            sh_quote(&line, argv[i]);
    }
    osr_log_action("[RUN]", str_text(&line));
    str_free(&line);
}

/* log_now -- one whole log line on stream (stdout or stderr), printed now.
 * prefix may be NULL. A CLASSIC console is painted through the console API,
 * which interleaves system calls with the writes; ANSI and NONE share the
 * composed line, the palette being empty for NONE. */
static void log_now(FILE *stream, const char *color_env, const char *tag,
                    const char *prefix, const char *msg) {
    Str out;

    osr_log_action(tag, msg);
    if (osr_log_hook != NULL && osr_log_hook(tag, msg)) return;
    if (osr_color_mode(stream == stdout ? 1 : 2) == OSR_COLOR_CLASSIC) {
        osr_paint_tagged(stream, color_env, tag, prefix, msg);
        return;
    }
    str_init(&out);
    log_line(&out, color_env, tag, prefix, msg);
    if (stream == stdout)
        out_flush(&out);
    else
        err_flush(&out);
    str_free(&out);
}

/* --- the printf-style five ------------------------------------------- */

/* format_msg -- vsprintf cut at OSR_LOG_MSG_MAX: a message can carry text
 * from outside (an archive member name), so its length is not ours. C89 has
 * no bounded form; every libc this builds against has one. */
static void format_msg(char *buf, const char *fmt, va_list ap) {
#ifdef _WIN32
    _vsnprintf(buf, OSR_LOG_MSG_MAX - 1, fmt, ap);
    buf[OSR_LOG_MSG_MAX - 1] = '\0';
#else
    vsnprintf(buf, OSR_LOG_MSG_MAX, fmt, ap);
#endif
}

/* say -- format into a bounded buffer and hand the text to emit. */
static void say(void (*emit)(const char *), const char *fmt, va_list ap) {
    char buf[OSR_LOG_MSG_MAX];
    format_msg(buf, fmt, ap);
    emit(buf);
}

int osr_ver_cmp(const char *a, const char *b) {
    while (*a != '\0' || *b != '\0') {
        long x = 0;
        long y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (*b++ - '0');
        if (x != y) return x > y ? 1 : -1;
        while (*a != '\0' && *a != '.') a++;
        while (*b != '\0' && *b != '.') b++;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

void osr_infof(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(osr_info, fmt, ap);
    va_end(ap);
}

void osr_info_installed(const char *name, const char *detail) {
    int has = detail != NULL && *detail != '\0';

    osr_infof("%s%s%s already installed - skipping", name, has ? " " : "",
              has ? detail : "");
}

void osr_debugf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(osr_debug_line, fmt, ap);
    va_end(ap);
}

void osr_warnf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(osr_warn, fmt, ap);
    va_end(ap);
}

void osr_successf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(osr_success_line, fmt, ap);
    va_end(ap);
}

void osr_die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(osr_error_line, fmt, ap);
    va_end(ap);
    exit(1);
}

void osr_info(const char *msg) {
    log_now(stdout, "OSR_CYAN", "[INFO]", NULL, msg);
}

void osr_success_line(const char *msg) {
    log_now(stdout, "OSR_GREEN", "[DONE]", NULL, msg);
}

void osr_warn(const char *msg) {
    log_now(stderr, "OSR_YELLOW", "[WARN]", NULL, msg);
}

void osr_debug_line(const char *msg) {
    if (env_is_set("OSR_DEBUG"))
        log_now(stderr, "OSR_DIM", "[DEBUG]", NULL, msg);
    else
        osr_log_action("[DEBUG]", msg);
}

void osr_error_line(const char *msg) {
    log_now(stderr, "OSR_RED", "[ERROR]", NULL, msg);
}

/* fit_left -- text appended to out, cut to width with a "..." marker (D-2:
 * ASCII, no unicode ellipsis), so the byte counts after it on the line are
 * never what falls off the right edge. Nothing when width cannot hold even
 * the marker: on a very narrow terminal the numbers are what matter. */
static void fit_left(Str *out, const char *text, long width) {
    size_t len = strlen(text);

    if (width < 4) return;
    if ((long)len <= width) {
        str_addz(out, text);
    } else {
        str_add(out, text, (size_t)(width - 3));
        str_addz(out, "...");
    }
}

void osr_meter_line(const char *label, long done, long total) {
    char num[96]; /* fits three 20-digit longs and the words */
    Str line;
    long pct = total > 0 ? done * 100 / total : 100;
    long cols = env_long("OSR_COLS", term_cols());
    int width;

    if (pct > 100) pct = 100;
    /* The count is padded to the total's width and the percentage to three
     * columns, so successive lines keep every number in place. */
    width = sprintf(num, "%ld", total / 1048576);
    sprintf(num, "%*ld MiB / %ld MiB (%3ld%%)", width, done / 1048576,
            total / 1048576, pct);

    str_init(&line);
    str_addz(&line, "  ");
    fit_left(&line, label, cols - (long)strlen(num) - 3);
    str_addc(&line, ' ');
    str_addz(&line, num);
    str_addc(&line, '\n');
    out_flush(&line);
    str_free(&line);
}

/* --- small file helpers ---------------------------------------------- */

char *slurp(const char *path, size_t *len) {
    FILE *fp;
    char *buf = NULL;
    size_t cap = 0;
    size_t used = 0;

    *len = 0;
    fp = fopen(path, "rb");
    if (fp == NULL) return NULL;
    /* Read to EOF rather than trusting a stat: /proc files (meminfo, which
     * the detector reads) report a size of 0. */
    for (;;) {
        size_t got;
        if (used + 4096 + 1 > cap) {
            char *bigger;
            cap = cap == 0 ? 8192 : cap * 2;
            bigger = (char *)realloc(buf, cap);
            if (bigger == NULL) {
                free(buf);
                fclose(fp);
                osr_die_oom();
            }
            buf = bigger;
        }
        got = fread(buf + used, 1, 4096, fp);
        used += got;
        if (got < 4096) break;
    }
    fclose(fp);
    if (buf == NULL) {
        buf = (char *)malloc(1);
        if (buf == NULL) osr_die_oom();
    }
    buf[used] = '\0';
    *len = used;
    return buf;
}

int file_exists(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

int dir_exists(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

int file_is_exec(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
#ifdef _WIN32
    return 1;
#else
    return (st.st_mode & S_IXUSR) != 0;
#endif
}

int osr_on_termux(void) {
    static int answer = -1;
    const char *prefix;

    /* Three probes, each covering the last one's hole: $TERMUX_VERSION comes
     * from the login profile (absent over adb or ssh), $PREFIX/bin/pkg also
     * catches forks with another app id, and the stock path answers after an
     * env-scrubbing exec. */
    if (answer >= 0) return answer;
    answer = 0;
    if (*env_str("TERMUX_VERSION", "") != '\0') {
        answer = 1;
        return answer;
    }
    prefix = env_str("PREFIX", "");
    if (*prefix != '\0') {
        Str p;
        str_init(&p);
        str_addzz(&p, prefix, "/bin/pkg", (const char *)NULL);
        answer = file_exists(str_text(&p));
        str_free(&p);
        if (answer) return answer;
    }
    answer = dir_exists("/data/data/com.termux/files/usr");
    return answer;
}

int has_line(const Str *list, const char *text) {
    size_t n = strlen(text), pos = 0;
    Line line;

    while (next_line(str_text(list), list->len, &pos, &line))
        if (line.len == n && memcmp(line.start, text, n) == 0) return 1;
    return 0;
}

int add_line(Str *list, const char *text) {
    if (has_line(list, text)) return 0;
    str_addzz(list, text, "\n", (const char *)NULL);
    return 1;
}

size_t osr_split_words(char *s, char **argv, size_t argc) {
    while (*s != '\0') {
        while (is_space(*s)) *s++ = '\0';
        if (*s == '\0') break;
        argv[argc++] = s;
        while (*s != '\0' && !is_space(*s)) s++;
    }
    return argc;
}

int next_word(const char **p, Str *word) {
    const char *s = *p;

    str_reset(word);
    while (is_space(*s)) s++;
    while (*s != '\0' && !is_space(*s)) str_addc(word, *s++);
    *p = s;
    return word->len > 0;
}

int next_line(const char *buf, size_t buf_len, size_t *pos, Line *out) {
    size_t i;
    if (*pos >= buf_len) return 0;
    out->start = buf + *pos;
    for (i = *pos; i < buf_len && buf[i] != '\n'; i++) { /* scan */
    }
    out->len = i - *pos;
    out->had_newline = (i < buf_len);
    *pos = out->had_newline ? i + 1 : i;
    return 1;
}

int osr_read_trim(Str *out, const char *path) {
    char *buf;
    size_t len, start, end;
    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    start = 0;
    while (start < len && is_space(buf[start])) start++;
    end = len;
    while (end > start && is_space(buf[end - 1])) end--;
    str_add(out, buf + start, end - start);
    free(buf);
    return 1;
}

int osr_read_long(const char *path, long *out) {
    Str s;
    char *endp;
    long v;
    int ok = 0;
    str_init(&s);
    if (osr_read_trim(&s, path) && s.len > 0) {
        v = strtol(str_text(&s), &endp, 10);
        if (*endp == '\0') {
            *out = v;
            ok = 1;
        }
    }
    str_free(&s);
    return ok;
}

int osr_read_ulong(const char *path, unsigned long *out) {
    Str s;
    char *endp;
    unsigned long v;
    int ok = 0;
    str_init(&s);
    if (osr_read_trim(&s, path) && s.len > 0) {
        v = strtoul(str_text(&s), &endp, 10);
        if (*endp == '\0') {
            *out = v;
            ok = 1;
        }
    }
    str_free(&s);
    return ok;
}

int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f'
           || c == '\r';
}

int ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

int osr_files_equal(const char *a, const char *b) {
    char *ba;
    char *bb;
    size_t la;
    size_t lb;
    int same;

    ba = slurp(a, &la);
    if (ba == NULL) return 0;
    bb = slurp(b, &lb);
    if (bb == NULL) {
        free(ba);
        return 0;
    }
    same = (la == lb) && (la == 0 || memcmp(ba, bb, la) == 0);
    free(ba);
    free(bb);
    return same;
}

/* ---------------------------------------------------------------------
 * the platform section: one POSIX and one Win32 body per question
 * ------------------------------------------------------------------ */

#ifndef _WIN32

int fd_is_open(int fd) { return fcntl(fd, F_GETFD) != -1; }

int query_fd(void) { return fd_is_open(3) ? 3 : 1; }

int osr_color_mode(int fd) {
    if (env_is_set("NO_COLOR")) return OSR_COLOR_NONE;
    return isatty(fd) ? OSR_COLOR_ANSI : OSR_COLOR_NONE;
}

void osr_paint_tagged(FILE *stream, const char *color_env, const char *tag,
                      const char *prefix, const char *msg) {
    /* No console API here: POSIX never returns OSR_COLOR_CLASSIC, so this is
     * the composed line. */
    log_now(stream, color_env, tag, prefix, msg);
}

long osr_term_cols_raw(void) {
    struct winsize ws;
    int fds[3];
    int i;

    fds[0] = query_fd();
    fds[1] = 1;
    fds[2] = 2;
    for (i = 0; i < 3; i++) {
        if (!isatty(fds[i])) continue;
        if (ioctl(fds[i], TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
            return (long)ws.ws_col;
    }
    return 0;
}

int osr_path_lookup(const char *name, Str *out) {
    const char *path = env_str("PATH", "");
    const char *p = path;
    Str candidate;
    int found = 0;

    if (strchr(name, '/') != NULL) {
        if (access(name, X_OK) != 0) return 0;
        if (out != NULL) str_addz(out, name);
        return 1;
    }
    str_init(&candidate);
    while (!found) {
        const char *colon = strchr(p, ':');
        size_t len = (colon != NULL) ? (size_t)(colon - p) : strlen(p);
        str_reset(&candidate);
        if (len == 0)
            str_addc(&candidate, '.');
        else
            str_add(&candidate, p, len);
        str_addc(&candidate, '/');
        str_addz(&candidate, name);
        if (access(str_text(&candidate), X_OK) == 0) {
            found = 1;
            if (out != NULL) str_addz(out, str_text(&candidate));
        }
        if (colon == NULL) break;
        p = colon + 1;
    }
    str_free(&candidate);
    return found;
}

pid_t osr_fork(void) {
    fflush(stdout);
    fflush(stderr);
    return fork();
}

int osr_wait(pid_t pid) {
    int status;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

int osr_run_quiet(char *const argv[]) {
    pid_t pid;
    int rc;

    osr_log_argv(argv);
    pid = osr_fork();
    if (pid < 0) return 127;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, 1);
            dup2(devnull, 2);
            close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    rc = osr_wait(pid);
    return rc < 0 ? 127 : rc;
}

#else /* _WIN32 */

int fd_is_open(int fd) {
    return _get_osfhandle(fd) != (intptr_t)INVALID_HANDLE_VALUE;
}

int query_fd(void) { return 1; }

/* std_handle -- the console handle behind a C descriptor, or
 * INVALID_HANDLE_VALUE when that descriptor is a pipe or a file. */
static HANDLE std_handle(int fd) {
    DWORD which = (fd == 2) ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE;
    HANDLE h = GetStdHandle(which);
    if (h == NULL || h == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    if (GetFileType(h) != FILE_TYPE_CHAR) return INVALID_HANDLE_VALUE;
    return h;
}

int osr_color_mode(int fd) {
    static int cached[3] = { -1, -1, -1 };
    int slot = (fd == 2) ? 2 : 1;
    HANDLE h;
    DWORD mode;

    /* Cached per stream: SetConsoleMode is a system call, and this is asked
     * once per line. A console that refuses VT processing is XP or 7, which
     * reads no escape at all. */
    if (env_is_set("NO_COLOR")) return OSR_COLOR_NONE;
    if (cached[slot] >= 0) return cached[slot];

    h = std_handle(slot);
    if (h == INVALID_HANDLE_VALUE) {
        cached[slot] = OSR_COLOR_NONE;
    } else if (GetConsoleMode(h, &mode)
               && SetConsoleMode(h, mode | OSR_ENABLE_VT)) {
        cached[slot] = OSR_COLOR_ANSI;
    } else {
        cached[slot] = OSR_COLOR_CLASSIC;
    }
    return cached[slot];
}

unsigned short osr_classic_attr(const char *color_env) {
    if (strcmp(color_env, "OSR_RED") == 0)
        return FOREGROUND_RED | FOREGROUND_INTENSITY;
    if (strcmp(color_env, "OSR_GREEN") == 0)
        return FOREGROUND_GREEN | FOREGROUND_INTENSITY;
    if (strcmp(color_env, "OSR_YELLOW") == 0)
        return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
    if (strcmp(color_env, "OSR_CYAN") == 0)
        return FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
    if (strcmp(color_env, "OSR_DIM") == 0) return FOREGROUND_INTENSITY;
    return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
}

void osr_paint_tagged(FILE *stream, const char *color_env, const char *tag,
                      const char *prefix, const char *msg) {
    HANDLE h = std_handle(stream == stdout ? 1 : 2);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    int restore =
        (h != INVALID_HANDLE_VALUE) && GetConsoleScreenBufferInfo(h, &csbi);

    fflush(stream);
    if (restore) SetConsoleTextAttribute(h, osr_classic_attr(color_env));
    fprintf(stream, "%-*s", OSR_TAG_WIDTH, tag);
    fflush(stream);
    if (restore) SetConsoleTextAttribute(h, csbi.wAttributes);

    if (prefix != NULL) fputs(prefix, stream);
    fputs(msg, stream);
    fputc('\n', stream);
    fflush(stream);
}

long osr_term_cols_raw(void) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    int fds[2];
    int i;

    fds[0] = 1;
    fds[1] = 2;
    for (i = 0; i < 2; i++) {
        HANDLE h = std_handle(fds[i]);
        if (h == INVALID_HANDLE_VALUE) continue;
        if (GetConsoleScreenBufferInfo(h, &csbi)) {
            long cols = (long)(csbi.srWindow.Right - csbi.srWindow.Left + 1);
            if (cols > 0) return cols;
        }
    }
    return 0;
}

int osr_path_lookup(const char *name, Str *out) {
    static const char *const dflt_exts = ".COM;.EXE;.BAT;.CMD";
    char found[MAX_PATH];
    size_t name_len = strlen(name);
    DWORD n;

    /* SearchPath is CreateProcess's own resolver, so a hit runs the same
     * file; the %PATHEXT% loop completes a bare name it would not. */
    n = SearchPathA(NULL, name, NULL, (DWORD)sizeof(found), found, NULL);
    if (n == 0 || n >= sizeof(found)) {
        const char *exts = env_str("PATHEXT", dflt_exts);
        const char *p;
        int hit = 0;

        for (p = exts; *p != '\0' && !hit;) {
            const char *semi = strchr(p, ';');
            size_t len = (semi != NULL) ? (size_t)(semi - p) : strlen(p);
            char with_ext[MAX_PATH];

            if (len > 0 && name_len + len < sizeof(with_ext)) {
                memcpy(with_ext, name, name_len);
                memcpy(with_ext + name_len, p, len);
                with_ext[name_len + len] = '\0';
                n = SearchPathA(NULL, with_ext, NULL, (DWORD)sizeof(found),
                                found, NULL);
                if (n > 0 && n < sizeof(found)) hit = 1;
            }
            if (semi == NULL) break;
            p = semi + 1;
        }
        if (!hit) return 0;
    }
    if (out != NULL) str_addz(out, found);
    return 1;
}

int osr_run_quiet(char *const argv[]) {
    int saved_out, saved_err, devnull;
    intptr_t rc;

    /* _spawnvp: there is no fork, and it takes the same argv as the POSIX
     * body. NUL is the /dev/null. */
    osr_log_argv(argv);
    fflush(stdout);
    fflush(stderr);

    saved_out = _dup(1);
    saved_err = _dup(2);
    devnull = _open("NUL", _O_WRONLY);
    if (devnull >= 0) {
        _dup2(devnull, 1);
        _dup2(devnull, 2);
        _close(devnull);
    }

    rc = _spawnvp(_P_WAIT, argv[0], (const char *const *)argv);

    if (saved_out >= 0) {
        _dup2(saved_out, 1);
        _close(saved_out);
    }
    if (saved_err >= 0) {
        _dup2(saved_err, 2);
        _close(saved_err);
    }

    return (rc < 0) ? 127 : (int)rc;
}

#endif /* _WIN32 */

void base_of(Str *out, const char *path) {
    size_t len = strlen(path);
    size_t end;
    size_t start;
    while (len > 0 && path[len - 1] == '/') len--;
    end = len;
    start = end;
    while (start > 0 && path[start - 1] != '/') start--;
    str_add(out, path + start, end - start);
}

/* --- bounded path helpers ------------------------------------------- */

int osr_copy_bounded(char *dst, unsigned long dst_sz, const char *src) {
    unsigned long len = (unsigned long)strlen(src);
    if (dst_sz == 0) return 0;
    if (len >= dst_sz) {
        dst[0] = '\0';
        return 0;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
    return 1;
}

int osr_append_bounded(char *dst, unsigned long dst_sz, const char *suffix) {
    unsigned long cur = (unsigned long)strlen(dst);
    unsigned long add = (unsigned long)strlen(suffix);
    if (cur + add >= dst_sz) {
        dst[0] = '\0';
        return 0;
    }
    memcpy(dst + cur, suffix, add);
    dst[cur + add] = '\0';
    return 1;
}

int osr_path_join(char *out, unsigned long out_sz, const char *a,
                  const char *b) {
    unsigned long len_a = (unsigned long)strlen(a);
    unsigned long len_b = (unsigned long)strlen(b);
    unsigned long need;
    int has_sep = (len_a > 0 && (a[len_a - 1] == '/' || a[len_a - 1] == '\\'));

    if (out_sz == 0) return 0;
    need = len_a + (has_sep ? 0 : 1) + len_b;
    if (need >= out_sz) {
        out[0] = '\0';
        return 0;
    }

    memcpy(out, a, len_a);
    if (!has_sep) out[len_a] = '/';
    memcpy(out + len_a + (has_sep ? 0 : 1), b, len_b);
    out[need] = '\0';
    return 1;
}

void osr_dir_of(Str *out, const char *path) {
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *back = strrchr(path, '\\');

    if (back != NULL && (slash == NULL || back > slash)) slash = back;
#endif
    str_reset(out);
    if (slash == NULL)
        str_addc(out, '.');
    else
        str_add(out, path, slash == path ? 1 : (size_t)(slash - path));
}

void osr_dirname(const char *path, char *out, unsigned long out_sz) {
    const char *fwd = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *slash = fwd;
    unsigned long len;

    if (back != NULL && (slash == NULL || back > slash)) slash = back;
    if (slash == NULL) {
        osr_copy_bounded(out, out_sz, ".");
        return;
    }
    len = slash == path ? 1 : (unsigned long)(slash - path);
    if (out_sz == 0) return;
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, path, len);
    out[len] = '\0';
}

const char *osr_basename(const char *path) {
    const char *fwd = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *slash = fwd;
    if (back != NULL && (slash == NULL || back > slash)) slash = back;
    return (slash != NULL) ? slash + 1 : path;
}

const char *osr_home(void) {
#ifdef _WIN32
    return env_str("OSR_HOME", env_str("USERPROFILE", ""));
#else
    return env_str("OSR_HOME", env_str("HOME", ""));
#endif
}

/* make_one_dir -- one component, "already there" counting as success. */
static int make_one_dir(const char *path) {
#ifdef _WIN32
    return CreateDirectoryA(path, NULL)
           || GetLastError() == ERROR_ALREADY_EXISTS;
#else
    return mkdir(path, 0755) == 0 || errno == EEXIST;
#endif
}

int osr_mkdir_parents(const char *dir) {
    char buf[OSR_PATH_MAX];
    char *p;

    if (dir[0] == '\0' || strcmp(dir, ".") == 0) return 1;
    if (!osr_copy_bounded(buf, sizeof(buf), dir)) return 0;

    for (p = buf + 1; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (!(p - buf == 2 && buf[1] == ':')) make_one_dir(buf);
            *p = saved;
        }
    }
    return make_one_dir(buf);
}

int osr_copy_file(const char *src, const char *dst) {
    char parent[OSR_PATH_MAX];
    FILE *in;
    FILE *out;
    char buf[8192];
    size_t n;
    int ok;

    osr_dirname(dst, parent, sizeof(parent));
    osr_mkdir_parents(parent);

    in = fopen(src, "rb");
    if (in == NULL) return 0;
    out = fopen(dst, "wb");
    if (out == NULL) {
        fclose(in);
        return 0;
    }

    ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) ok = 0;

    fclose(in);
    fclose(out);
    return ok;
}

/* --- POSIX calls with another spelling on Windows -------------------- */

void osr_setenv(const char *name, const char *value) {
#ifdef _WIN32
    /* No setenv() in the MS CRT; _putenv copies its "NAME=value", unlike
     * putenv, so a local buffer is fine. */
    Str kv;
    str_init(&kv);
    str_addzz(&kv, name, "=", value, (const char *)NULL);
    _putenv(str_text(&kv));
    str_free(&kv);
#else
    setenv(name, value, 1);
#endif
}

void osr_unsetenv(const char *name) {
#ifdef _WIN32
    /* _putenv("NAME=") is the CRT's unsetenv. */
    Str kv;
    str_init(&kv);
    str_addzz(&kv, name, "=", (const char *)NULL);
    _putenv(str_text(&kv));
    str_free(&kv);
#else
    unsetenv(name);
#endif
}

long osr_pid(void) {
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

const char *osr_tmpdir(void) {
#ifdef _WIN32
    return env_str("TMPDIR", env_str("TEMP", env_str("TMP", ".")));
#else
    return env_str("TMPDIR", "/tmp");
#endif
}

/* The calls below under MSVC's underscored names. _O_TEMPORARY deletes the file
 * on close, its answer to unlinking an open file; _O_BINARY keeps text mode
 * from rewriting the payload's newlines. */
#ifdef _WIN32
#define OSR_TMP_EXCL                 (_O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY)
#define OSR_TMP_GONE                 _O_TEMPORARY
#define OSR_TMP_OPEN(path, extra, m) _open((path), OSR_TMP_EXCL | (extra), (m))
#define OSR_TMP_SHARED               (_S_IREAD | _S_IWRITE)
#define OSR_TMP_PRIVATE              OSR_TMP_SHARED
#define OSR_SCRATCH_WRITE(fd, buf, n) \
    ((long)_write((fd), (buf), (unsigned int)(n)))
#define OSR_SCRATCH_LSEEK _lseek
#define OSR_SCRATCH_CLOSE _close
#else
#define OSR_TMP_EXCL                  (O_RDWR | O_CREAT | O_EXCL)
#define OSR_TMP_GONE                  0
#define OSR_TMP_OPEN(path, extra, m)  open((path), OSR_TMP_EXCL | (extra), (m))
#define OSR_TMP_SHARED                0644
#define OSR_TMP_PRIVATE               0600
#define OSR_SCRATCH_WRITE(fd, buf, n) ((long)write((fd), (buf), (n)))
#define OSR_SCRATCH_LSEEK             lseek
#define OSR_SCRATCH_CLOSE             close
#endif
/* TMP_TRIES -- names tried before giving up on a full or hostile $TMPDIR. */
#define TMP_TRIES 100

/* tmp_create -- a new empty file <tmpdir>/osr-<stem>-<pid>-<n><suffix>, its
 * path into out; an open descriptor, or -1. O_EXCL: in a shared /tmp a name
 * someone else made first is passed over, never opened. */
static int tmp_create(Str *out, const char *stem, const char *suffix, int extra,
                      int mode) {
    int n, fd = -1;

    for (n = 0; fd < 0 && n < TMP_TRIES; n++) {
        str_setz(out, osr_tmpdir(), (const char *)NULL);
        str_trim_trailing(out, '/');
        str_addzz(out, "/osr-", stem, "-", (const char *)NULL);
        str_addl(out, osr_pid());
        str_addc(out, '-');
        str_addl(out, n);
        str_addz(out, suffix);
        fd = OSR_TMP_OPEN(str_text(out), extra, mode);
        if (fd < 0 && errno != EEXIST) break;
    }
    return fd;
}

int osr_tmp_file(Str *out, const char *stem, const char *suffix) {
    int fd = tmp_create(out, stem, suffix, 0, OSR_TMP_SHARED);

    if (fd < 0) {
        osr_warnf("cannot create %s", str_text(out));
        return 0;
    }
    OSR_SCRATCH_CLOSE(fd);
    return 1;
}

int osr_scratch_fd(const char *tag, const char *text, size_t len) {
    Str path;
    int fd;
    size_t off = 0;

    str_init(&path);
    fd = tmp_create(&path, tag, "", OSR_TMP_GONE, OSR_TMP_PRIVATE);
    /* On Windows _O_TEMPORARY stands in: remove() fails on an open file. */
#ifndef _WIN32
    if (fd >= 0) remove(str_text(&path));
#endif
    str_free(&path);
    if (fd < 0) return -1;

    while (off < len) {
        long n = OSR_SCRATCH_WRITE(fd, text + off, len - off);
        if (n <= 0) {
            OSR_SCRATCH_CLOSE(fd);
            return -1;
        }
        off += (size_t)n;
    }
    if (OSR_SCRATCH_LSEEK(fd, 0, SEEK_SET) != 0) {
        OSR_SCRATCH_CLOSE(fd);
        return -1;
    }
    return fd;
}

void osr_scratch_close(int fd) {
    if (fd >= 0) OSR_SCRATCH_CLOSE(fd);
}

/* name_cmp_qsort -- strcmp, for qsort over an array of char *. */
static int name_cmp_qsort(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* list_dir_keep -- add name, suffix stripped, to *names when osr_list_dir's
 * filters keep it, growing the array. Shared by the readdir and the
 * FindFirstFileA loop, so both count the same names. */
static void list_dir_keep(const char *name, const char *dir, const char *marker,
                          const char *strip_suffix, char ***names,
                          size_t *count, size_t *cap) {
    char path[OSR_PATH_MAX];
    size_t name_len = strlen(name);
    size_t suffix_len = (strip_suffix != NULL) ? strlen(strip_suffix) : 0;
    size_t keep = name_len;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return;

    /* As a glob's `*` skips one: a `.DS_Store` is not a wallpaper. */
    if (name[0] == '.') return;

    if (marker != NULL) {
        if (!osr_path_join(path, sizeof(path), dir, name)) return;
        if (!osr_append_bounded(path, sizeof(path), "/")) return;
        if (!osr_append_bounded(path, sizeof(path), marker)) return;
        if (!file_exists(path)) return;
    } else if (strip_suffix != NULL) {
        if (name_len <= suffix_len) return;
        if (strcmp(name + name_len - suffix_len, strip_suffix) != 0) return;
        keep = name_len - suffix_len;
    }

    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 16;
        *names = (char **)realloc(*names, *cap * sizeof **names);
        if (*names == NULL) osr_die_oom();
    }
    (*names)[*count] = (char *)malloc(keep + 1);
    if ((*names)[*count] == NULL) osr_die_oom();
    memcpy((*names)[*count], name, keep);
    (*names)[*count][keep] = '\0';
    (*count)++;
}

void osr_list_dir(Str *out, const char *dir, const char *marker,
                  const char *strip_suffix) {
    char **names = NULL;
    size_t count = 0, cap = 0, i;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char pattern[OSR_PATH_MAX];

    /* Windows enumerates a pattern, so the `*` is spelled out. A missing
     * directory lists nothing, as opendir's NULL does. */
    if (!osr_path_join(pattern, sizeof(pattern), dir, "*")) return;
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        list_dir_keep(fd.cFileName, dir, marker, strip_suffix, &names, &count,
                      &cap);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d;
    struct dirent *ent;

    d = opendir(dir);
    if (!d) return;
    while ((ent = readdir(d)) != NULL)
        list_dir_keep(ent->d_name, dir, marker, strip_suffix, &names, &count,
                      &cap);
    closedir(d);
#endif

    /* Sorted: a person reads this, and must be able to diff two machines. */
    if (count > 1) qsort(names, count, sizeof *names, name_cmp_qsort);
    for (i = 0; i < count; i++) {
        str_addzz(out, names[i], "\n", (const char *)NULL);
        free(names[i]);
    }
    free(names);
}

int osr_interactive(void) {
#ifdef _WIN32
    return osr_color_mode(1) != OSR_COLOR_NONE && _isatty(0);
#else
    return isatty(0) && isatty(1);
#endif
}

FILE *osr_tty_open(FILE **out_stream) {
#ifdef _WIN32
    FILE *in = fopen("CONIN$", "r");
    FILE *outf = fopen("CONOUT$", "w");
    if (in == NULL || outf == NULL) {
        if (in != NULL) fclose(in);
        if (outf != NULL) fclose(outf);
        if (out_stream != NULL) *out_stream = NULL;
        return NULL;
    }
    if (out_stream != NULL)
        *out_stream = outf;
    else
        fclose(outf);
    return in;
#else
    FILE *tty = fopen("/dev/tty", "r+");
    if (out_stream != NULL) *out_stream = tty;
    return tty;
#endif
}

int osr_path_taken(const char *path) {
#ifdef _WIN32
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return lstat(path, &st) == 0;
#endif
}

int osr_absolute_dir(const char *dir, char *out, unsigned long out_sz) {
#ifdef _WIN32
    DWORD n = GetFullPathNameA(dir, (DWORD)out_sz, out, NULL);
    return n > 0 && n < out_sz;
#else
    /* realpath into a caller buffer needs PATH_MAX bytes, which OSR_PATH_MAX
     * is deliberately not; let libc size the answer and copy it bounded. */
    char *buf = realpath(dir, NULL);
    int ok;
    if (buf == NULL) return 0;
    ok = osr_copy_bounded(out, out_sz, buf);
    free(buf);
    return ok;
#endif
}
