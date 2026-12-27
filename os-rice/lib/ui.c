/* lib/ui.c -- the live step window: a dimmed tail of a step's own output with
 * a spinner line under it, repainted in place, collapsing to one [ok]/[!!]
 * line when the step finishes.
 *
 * Two bodies: the POSIX one moves the cursor with ANSI escapes, the Windows
 * one with the console API, because an XP or Windows 7 console interprets no
 * escape sequence, and unlike color a block that repaints itself has nothing
 * to degrade to. What they share is above the split: the tail window and the
 * board (ui.h), an install run's one repainted block, whose frames each body
 * only puts on screen. The tag column, the palette and the log lines are
 * lib/common.c's.
 *
 * test/unit_c/ui_test.c states what the POSIX window must do. Load-bearing
 * details that look like quirks:
 *
 *   - the status line has its backslash escapes expanded (expand_b, printf's
 *     `%b`); the tailed log lines are printed as they are.
 *   - the tail strips only the CSI shape `ESC [ [0-9;?]* [A-Za-z]`, lets CR
 *     overwrite its line as a terminal does (filter_line_bytes), cuts each
 *     line to COLS - 1 bytes and drops trailing blank lines (tail_window).
 *   - isatty(1) gates colors, the cursor hide/show and the whole live window
 *     (§3 auto-degrade): piped or --verbose output stays plain.
 *   - the tag column is padded to OSR_TAG_WIDTH (tag_pad), so a spinner or
 *     [ok] line starts its text where the [INFO] lines around it do.
 *
 * The POSIX side is also `osr ui <subcommand>` (usage() at the bottom), the
 * same window for a shell script, which forks its own command: `spin` watches
 * a process it did not spawn, with kill(pid, 0).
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
#include "cmds.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#endif

#define OSR_TAIL_LINES_DEFAULT 5
#define OSR_SPIN_INTERVAL_NS   200000000L
#define OSR_BOARD_ROWS         6 /* a module's newest rows the block shows */

/* ---------------------------------------------------------------------
 * the tail window
 * ------------------------------------------------------------------ */

/* read_tail -- the bytes `tail -n n <path>` would print, as a malloc'd
 * NUL-terminated buffer the caller frees (*out_len excludes the NUL). NULL
 * when the file is missing or empty. Reads from the end in growing chunks:
 * a kernel build's log is not something to re-read whole several times a
 * second. */
static char *read_tail(const char *path, long n, size_t *out_len) {
    /* Over 40 lines: a seek-and-read loop that cleans up on every exit. */
    FILE *fp;
    long size;
    long chunk = 8192;
    char *buf = NULL;

    *out_len = 0;
    if (n <= 0) return NULL;
    fp = fopen(path, "rb");
    if (fp == NULL) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    size = ftell(fp);
    if (size <= 0) {
        fclose(fp);
        return NULL;
    }

    for (;;) {
        long start;
        long i;
        long lines;
        size_t got;

        if (chunk > size) chunk = size;
        buf = (char *)realloc(buf, (size_t)chunk + 1);
        if (buf == NULL) {
            fclose(fp);
            osr_die_oom();
        }
        if (fseek(fp, size - chunk, SEEK_SET) != 0) {
            free(buf);
            fclose(fp);
            return NULL;
        }
        got = fread(buf, 1, (size_t)chunk, fp);
        buf[got] = '\0';

        /* Walk back over (at most) n line breaks. The newline that ends
         * the file is a terminator, not a separator: `tail -n 1` on
         * "a\nb\n" is "b\n". */
        i = (long)got;
        if (i > 0 && buf[i - 1] == '\n') i--;
        lines = 0;
        start = -1;
        while (i > 0) {
            if (buf[i - 1] == '\n') {
                lines++;
                if (lines == n) {
                    start = i;
                    break;
                }
            }
            i--;
        }

        if (start >= 0 || chunk == size) {
            if (start < 0) start = 0; /* whole file is fewer than n lines */
            memmove(buf, buf + start, got - (size_t)start);
            *out_len = got - (size_t)start;
            buf[*out_len] = '\0';
            fclose(fp);
            return buf;
        }
        chunk *= 4; /* not enough lines in this chunk: reach further back */
    }
}

/* filter_line_bytes -- b appended to out without its CSI escapes
 * (`ESC [ [0-9;?]* [A-Za-z]`, which cannot span a newline, so one pass over
 * the whole buffer equals one per line), and with CR doing what a terminal
 * does: rewind to the line start so what follows overwrites it. Deleting CRs
 * instead would glue dpkg's in-place progress frames into one huge line that
 * wraps and desyncs the repaint; this way progress collapses to its last
 * state and a CRLF log keeps its text. */
static void filter_line_bytes(Str *out, const char *b, size_t len) {
    size_t line_start = out->len; /* first byte of the line being built */
    size_t w = out->len;          /* write position: <= out->len after a CR */
    size_t i = 0;
    while (i < len) {
        if (b[i] == '\r') {
            w = line_start;
            i++;
            continue;
        }
        if (b[i] == '\033' && i + 1 < len && b[i + 1] == '[') {
            size_t j = i + 2;
            while (
                j < len
                && ((b[j] >= '0' && b[j] <= '9') || b[j] == ';' || b[j] == '?'))
                j++;
            if (j < len
                && ((b[j] >= 'A' && b[j] <= 'Z')
                    || (b[j] >= 'a' && b[j] <= 'z'))) {
                i = j + 1; /* whole escape dropped */
                continue;
            }
            /* Unterminated: not an escape to drop, so the ESC is kept and
             * scanning carries on from the next byte. */
        }
        if (b[i] == '\n') {
            /* The line ends with whatever it holds (a shorter overwrite
             * leaves the old tail visible, as on a terminal), so append past
             * it, never at w. */
            str_addc(out, '\n');
            line_start = w = out->len;
        } else if (w < out->len) {
            out->p[w++] = b[i]; /* overwriting after a CR */
        } else {
            str_addc(out, b[i]);
            w = out->len;
        }
        i++;
    }
}

typedef struct {
    Str *items;
    size_t count;
} Lines;

/* lines_free -- free every line and empty l. */
static void lines_free(Lines *l) {
    size_t i;
    for (i = 0; i < l->count; i++) str_free(&l->items[i]);
    free(l->items);
    l->items = NULL;
    l->count = 0;
}

/* split_lines -- text's newline-separated lines into out, each cut to
 * cols - 1 bytes (no cut when cols <= 1). text must not be empty. */
static void split_lines(Lines *out, const Str *text, long cols) {
    size_t i;
    size_t start = 0;
    size_t count = 1;

    for (i = 0; i < text->len; i++) {
        if (text->p[i] == '\n') count++;
    }
    out->items = (Str *)calloc(count, sizeof(Str));
    if (out->items == NULL) osr_die_oom();

    out->count = 0;
    for (i = 0; i <= text->len; i++) {
        if (i == text->len || text->p[i] == '\n') {
            size_t len = i - start;
            if (cols > 1 && len > (size_t)(cols - 1)) len = (size_t)(cols - 1);
            str_init(&out->items[out->count]);
            str_add(&out->items[out->count], text->p + start, len);
            out->count++;
            start = i + 1;
        }
    }
}

/* tail_window -- the last tail_lines lines of the log, filtered, every line
 * cut to fit one terminal row. Trailing blank lines are dropped, so an
 * all-blank tail paints nothing.
 *
 * cols - 1, not cols: paint_block rewinds by the number of lines it printed,
 * and a line that fills the last column wraps onto a second row on a terminal
 * that wraps eagerly, so every later rewind would come up one row short and
 * walk the block down the screen. */
static void tail_window(Lines *out, const char *path, long tail_lines,
                        long cols) {
    char *raw;
    size_t raw_len;
    Str filtered;

    out->items = NULL;
    out->count = 0;

    raw = read_tail(path, tail_lines, &raw_len);
    if (raw == NULL) return;

    str_init(&filtered);
    filter_line_bytes(&filtered, raw, raw_len);
    free(raw);

    while (filtered.len > 0 && filtered.p[filtered.len - 1] == '\n')
        filtered.p[--filtered.len] = '\0';
    if (filtered.len > 0) split_lines(out, &filtered, cols);
    str_free(&filtered);
}

/* ---------------------------------------------------------------------
 * the board (ui.h): one core for both bodies
 *
 * A frame is built as rows of "<palette name>\t<text>\n", the text already
 * cut and padded to cols - 1 (tail_window's reason: the rows painted are the
 * lines written, so the next rewind lands on the block's top). board_put is
 * the one part each body writes its own way: ANSI escapes, or the console
 * API that an XP or Windows 7 console needs.
 *
 * A module's rows are kept as "<kind><text>\t<right>\n": kind d (a finished
 * step), i (a log line) or w (a warning), right the step's time or empty.
 * ------------------------------------------------------------------ */

typedef struct {
    int on;
    long pid;   /* the process that began it, the only one that paints it */
    int failed; /* a step failed: board_fail_tail frames the tail */
    int painted;
    char title[128];
    char mod[128]; /* the module running now, "" between modules */
    long n, total;
    double t0, mt0, st0; /* run, module and step start */
    Str rows;
    size_t nrows;
    Str warns; /* "<module>: <message>\n", repeated at the end */
} Board;

static Board board;

/* The parts each body supplies, below. */
/* board_live -- may the board go up: stdout is a terminal that repaints. */
static int board_live(void);
/* board_put -- write frame over the block painted last, clearing what is left
 * of it; the frame's rows stay the block when live, else they are output and
 * the next frame starts under them. */
static void board_put(const Str *frame, int live);
/* cursor_show -- show (1) or hide (0) the cursor; hiding also makes sure an
 * interrupt gives it back. */
static void cursor_show(int on);

/* mine -- is the board up, and is this the process that paints it. */
static int mine(void) { return board.on && board.pid == osr_pid(); }

/* now_s -- wall-clock seconds, to a tenth at least. */
static double now_s(void) {
#ifdef _WIN32
    return (double)GetTickCount() / 1000.0;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1e6;
#endif
}

/* fmt_dur -- s as "8.7s", "4m12s" or "1h05m" into buf (at least 16). */
static void fmt_dur(char *buf, double s) {
    long t = s > 0 ? (long)(s * 10 + 0.5) : 0;
    if (t < 600)
        sprintf(buf, "%ld.%lds", t / 10, t % 10);
    else if (t < 36000)
        sprintf(buf, "%ldm%02lds", t / 600, t / 10 % 60);
    else
        sprintf(buf, "%ldh%02ldm", t / 36000, t / 600 % 60);
}

/* frame_row -- one row of left (len bytes) and right flush to the last
 * column but one, in palette color col ("" for none), onto frame f. */
static void frame_row(Str *f, const char *col, const char *left, size_t len,
                      const char *right) {
    size_t w = (size_t)term_cols() - 1;
    size_t rl = strlen(right);
    size_t room, i;

    if (w <= rl + 1) rl = 0; /* too narrow for both: the text wins */
    room = rl > 0 ? w - rl - 1 : w;
    if (len > room) len = room;
    str_addzz(f, col, "\t", (const char *)NULL);
    str_add(f, left, len);
    if (rl > 0) {
        for (i = len; i + rl < w; i++) str_addc(f, ' ');
        str_addz(f, right);
    }
    str_addc(f, '\n');
}

/* frame_rowz -- frame_row of the whole of a NUL-terminated left. */
static void frame_rowz(Str *f, const char *col, const char *left,
                       const char *right) {
    frame_row(f, col, left, strlen(left), right);
}

/* frame_module -- " => [n/total] name", right beside it. */
static void frame_module(Str *f, const char *right) {
    char head[64];
    Str l;

    sprintf(head, " => [%ld/%ld] ", board.n, board.total);
    str_init(&l);
    str_addzz(&l, head, board.mod, (const char *)NULL);
    frame_rowz(f, "", str_text(&l), right);
    str_free(&l);
}

/* frame_rows -- the module's rows from the first-th on (only the warnings
 * when warn_only), each in its kind's color. */
static void frame_rows(Str *f, size_t first, int warn_only) {
    const char *p = str_text(&board.rows);
    size_t i = 0;

    while (*p != '\0') {
        const char *tab = strchr(p, '\t');
        const char *nl = strchr(tab, '\n');
        char kind = p[0];
        if (i++ >= first && (!warn_only || kind == 'w')) {
            Str left, right;
            str_initv(&left, &right, (Str *)NULL);
            str_addz(&left, "    => ");
            str_add(&left, p + 1, (size_t)(tab - p - 1));
            str_add(&right, tab + 1, (size_t)(nl - tab - 1));
            frame_row(f, kind == 'w' ? "OSR_YELLOW" : "OSR_DIM", left.p,
                      left.len, str_text(&right));
            str_freev(&left, &right, (Str *)NULL);
        }
        p = nl + 1;
    }
}

/* rows_add -- one row of kind, its text made one line: log text is data,
 * and a newline, tab or control byte in it would break the frame. */
static void rows_add(char kind, const char *text, const char *right) {
    const char *p;
    str_addc(&board.rows, kind);
    for (p = text; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        str_addc(&board.rows, c < 0x20 || c == 0x7f ? ' ' : (char)c);
    }
    str_addzz(&board.rows, "\t", right, "\n", (const char *)NULL);
    board.nrows++;
}

/* board_paint -- the live frame: the run's line, the module's, its newest
 * rows, and the running step with its tail when step is not NULL. */
static void board_paint(const char *step, const char *log) {
    char t[16], right[64];
    Str f, l;

    str_initv(&f, &l, (Str *)NULL);
    fmt_dur(t, now_s() - board.t0);
    sprintf(right, "%s  (%ld/%ld)", t, board.n > 0 ? board.n - 1 : 0,
            board.total);
    str_addzz(&l, "[+] ", board.title, (const char *)NULL);
    frame_rowz(&f, "", str_text(&l), right);
    frame_module(&f, "");
    frame_rows(
        &f, board.nrows > OSR_BOARD_ROWS ? board.nrows - OSR_BOARD_ROWS : 0, 0);
    if (step != NULL) {
        Lines tail;
        size_t i;
        str_reset(&l);
        str_addzz(&l, "    => ", step, (const char *)NULL);
        fmt_dur(t, now_s() - board.st0);
        frame_rowz(&f, "OSR_CYAN", str_text(&l), t);
        tail_window(&tail, log,
                    env_long("OSR_TAIL_LINES", OSR_TAIL_LINES_DEFAULT),
                    term_cols() - 7);
        for (i = 0; i < tail.count; i++) {
            str_reset(&l);
            str_addzz(&l, "       ", str_text(&tail.items[i]),
                      (const char *)NULL);
            frame_rowz(&f, "OSR_DIM", str_text(&l), "");
        }
        lines_free(&tail);
    }
    board_put(&f, 1);
    str_freev(&f, &l, (Str *)NULL);
}

/* board_settle -- take the board down, leaving the module running now on
 * screen whole: its line and every row it had, then a failed step's row in
 * red when failed_step is not NULL. */
static void board_settle(const char *failed_step) {
    Str f;

    str_init(&f);
    if (board.mod[0] != '\0') {
        frame_module(&f, "");
        frame_rows(&f, 0, 0);
    }
    if (failed_step != NULL) {
        Str l;
        char t[16];
        str_init(&l);
        str_addzz(&l, "    => ERROR ", failed_step, (const char *)NULL);
        fmt_dur(t, now_s() - board.st0);
        frame_rowz(&f, "OSR_RED", str_text(&l), t);
        str_free(&l);
    }
    board_put(&f, 0);
    str_free(&f);
    cursor_show(1);
    board.on = 0;
}

/* board_close_module -- the module that just ended settles as its line with
 * its time, and its warnings stay under it. */
static void board_close_module(void) {
    char t[16];
    Str f;

    if (board.mod[0] == '\0') return;
    str_init(&f);
    fmt_dur(t, now_s() - board.mt0);
    frame_module(&f, t);
    frame_rows(&f, 0, 1);
    board_put(&f, 0);
    str_free(&f);
    str_reset(&board.rows);
    board.nrows = 0;
    board.mod[0] = '\0';
}

/* run_log -- one log line appended to $OSR_LOG, the record of what the
 * board stopped showing. */
static void run_log(const char *tag, const char *msg) {
    FILE *fp =
        env_is_set("OSR_LOG") ? fopen(env_str("OSR_LOG", ""), "ab") : NULL;
    if (fp == NULL) return;
    fprintf(fp, "%-*s%s\n", OSR_TAG_WIDTH, tag, msg);
    fclose(fp);
}

/* board_log -- common.c's osr_log_hook: a log line becomes a row of the
 * module running now. An error takes the board down first and prints as it
 * always has: it ends the run, and what led to it must stay on screen. */
static int board_log(const char *tag, const char *msg) {
    if (!mine()) return 0;
    run_log(tag, msg);
    if (strcmp(tag, "[ERROR]") == 0) {
        board_settle(NULL);
        return 0;
    }
    if (board.mod[0] == '\0') {
        osr_board_suspend();
        return 0;
    }
    if (strcmp(tag, "[WARN]") == 0) {
        Str l;
        str_init(&l);
        str_addzz(&l, "WARN ", msg, (const char *)NULL);
        rows_add('w', str_text(&l), "");
        str_addzz(&board.warns, board.mod, ": ", msg, "\n", (const char *)NULL);
        str_free(&l);
    } else {
        rows_add('i', msg, "");
    }
    board_paint(NULL, NULL);
    return 1;
}

/* board_atexit -- a run that exits under the board leaves its module on
 * screen and the cursor visible. */
static void board_atexit(void) {
    if (mine()) board_settle(NULL);
}

/* board_step_end -- a step this process ran under the board finished: a
 * row with its time, or the board down with the step's row in red. */
static void board_step_end(int ok, const char *desc) {
    char t[16];
    if (!ok) {
        board.failed = 1;
        board_settle(desc);
        return;
    }
    fmt_dur(t, now_s() - board.st0);
    rows_add('d', desc, t);
    board_paint(NULL, NULL);
}

/* board_fail_tail -- the last n lines of a failed step's log, framed, to
 * stderr: the output that explains the red row above it. */
static void board_fail_tail(long n, const char *log_path) {
    Lines tail;
    size_t i;
    Str o;

    tail_window(&tail, log_path, n, 0);
    str_init(&o);
    str_addz(&o, "------\n");
    for (i = 0; i < tail.count; i++)
        str_addzz(&o, " > ", str_text(&tail.items[i]), "\n",
                  (const char *)NULL);
    str_addz(&o, "------\n");
    err_flush(&o);
    str_free(&o);
    lines_free(&tail);
}

int osr_board_begin(const char *title, long total) {
    static int registered = 0;

    if (!board_live()) return 0;
    memset(&board, 0, sizeof(board));
    str_initv(&board.rows, &board.warns, (Str *)NULL);
    strncpy(board.title, title, sizeof(board.title) - 1);
    board.total = total;
    board.pid = osr_pid();
    board.t0 = now_s();
    board.on = 1;
    osr_log_hook = board_log;
    if (!registered) atexit(board_atexit);
    registered = 1;
    cursor_show(0);
    return 1;
}

int osr_board_module(long n, const char *name) {
    char head[48];
    Str l;

    if (!mine()) return 0;
    board_close_module();
    board.n = n;
    strncpy(board.mod, name, sizeof(board.mod) - 1);
    board.mod[sizeof(board.mod) - 1] = '\0';
    board.mt0 = now_s();
    sprintf(head, "[%02ld/%02ld] module: ", n, board.total);
    str_init(&l);
    str_addzz(&l, head, name, (const char *)NULL);
    run_log("[INFO]", str_text(&l));
    str_free(&l);
    board_paint(NULL, NULL);
    return 1;
}

int osr_board_end(const char *sentence) {
    char t[16], right[64];
    const char *p;
    Str f, l;

    if (!mine()) return 0;
    board_close_module();
    str_initv(&f, &l, (Str *)NULL);
    fmt_dur(t, now_s() - board.t0);
    sprintf(right, "%s  (%ld/%ld)", t, board.n, board.total);
    str_addzz(&l, "[+] ", sentence, (const char *)NULL);
    frame_rowz(&f, "OSR_GREEN", str_text(&l), right);
    for (p = str_text(&board.warns); *p != '\0';) {
        const char *nl = strchr(p, '\n');
        str_reset(&l);
        str_addz(&l, "WARN ");
        str_add(&l, p, (size_t)(nl - p));
        frame_rowz(&f, "OSR_YELLOW", str_text(&l), "");
        p = nl + 1;
    }
    board_put(&f, 0);
    str_freev(&f, &l, (Str *)NULL);
    cursor_show(1);
    run_log("[DONE]", sentence);
    board.on = 0;
    return 1;
}

void osr_board_suspend(void) {
    Str f;
    if (!mine() || board.painted == 0) return;
    str_init(&f);
    board_put(&f, 0);
    str_free(&f);
}

int osr_board_log_fd(void) {
    if (!board.on || !env_is_set("OSR_LOG")) return -1;
#ifdef _WIN32
    if (!_isatty(1)) return -1;
    return _open(env_str("OSR_LOG", ""), _O_WRONLY | _O_APPEND | _O_CREAT,
                 _S_IREAD | _S_IWRITE);
#else
    if (!isatty(1)) return -1;
    return open(env_str("OSR_LOG", ""), O_WRONLY | O_APPEND | O_CREAT, 0600);
#endif
}

void osr_ui_append_log(const char *step_log) {
    char *buf;
    size_t len;
    FILE *fp;

    buf = slurp(step_log, &len);
    if (buf == NULL) return;
    fp = fopen(env_str("OSR_LOG", "/dev/null"), "ab");
    if (fp != NULL) {
        if (len > 0) fwrite(buf, 1, len, fp);
        fclose(fp);
    }
    free(buf);
}

#ifndef _WIN32

/* ---------------------------------------------------------------------
 * the block: paint / erase / final line
 * ------------------------------------------------------------------ */

/* emit_tail_line -- one dimmed tail row, the line copied as is: log output
 * must never have its backslashes re-interpreted. The leading CR is not
 * decoration: ESC[2K erases the row but leaves the cursor where it is, so
 * without it a desynced column would staircase the block to the right. */
static void emit_tail_line(Str *o, const char *line) {
    str_addz(o, "\r\033[2K");
    if (expand_b(o, color("OSR_DIM"))) return;
    str_addz(o, line);
    if (expand_b(o, color("OSR_NC"))) return;
    str_addc(o, '\n');
}

/* emit_status_line -- the status row, its backslash escapes expanded (`%b`)
 * on purpose, unlike a tail line's: a status string from `osr ui` may carry
 * them. The CR is emit_tail_line's, for the same reason. */
static void emit_status_line(Str *o, const char *line) {
    str_addz(o, "\r\033[2K");
    if (expand_b(o, line)) return;
    str_addc(o, '\n');
}

/* emit_cursor_up -- the escape that moves the cursor n rows up. */
static void emit_cursor_up(Str *o, int n) {
    char buf[32];
    sprintf(buf, "\033[%dA", n);
    str_addz(o, buf);
}

/* paint_block -- rewind over the block painted last time, lay down the
 * dimmed tail again, then status_line. Returns the rows the new block
 * occupies, which the next call rewinds by: relative, never an absolute row,
 * so a console that scrolled in between cannot desync it. */
static int paint_block(Str *o, int painted, const char *log,
                       const char *status_line) {
    long tail_lines = env_long("OSR_TAIL_LINES", OSR_TAIL_LINES_DEFAULT);
    int drawn = 0;

    if (painted > 0) emit_cursor_up(o, painted);

    if (tail_lines > 0) {
        Lines lines;
        size_t i;
        tail_window(&lines, log, tail_lines, term_cols());
        for (i = 0; i < lines.count; i++) {
            emit_tail_line(o, str_text(&lines.items[i]));
            drawn++;
        }
        lines_free(&lines);
    }

    emit_status_line(o, status_line);
    drawn++;
    return drawn;
}

/* done_block -- blank the live block, leave the cursor at its top row, print
 * one result line there, and give the cursor back. */
static void done_block(Str *o, int painted, const char *line) {
    if (painted > 0) {
        int i;
        emit_cursor_up(o, painted);
        for (i = 0; i < painted; i++) str_addz(o, "\r\033[2K\n");
        emit_cursor_up(o, painted);
    }
    emit_status_line(o, line);
    if (isatty(1)) str_addz(o, "\033[?25h");
}

/* ---------------------------------------------------------------------
 * subcommands
 * ------------------------------------------------------------------ */

/* parse_int -- s as an int, 0 when it is not a whole decimal number. */
static int parse_int(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0') return 0;
    return (int)n;
}

/* cmd_vars -- the palette as shell assignments to eval, empty unless on a
 * TTY with NO_COLOR unset. The escapes stay LITERAL (backslash, 033): a shell
 * prints them through `%b`, and an already-expanded ESC byte would break the
 * ASCII-only rule for the sourced value. */
static void cmd_vars(void) {
    int fancy = isatty(query_fd()) && !env_is_set("NO_COLOR");
    if (fancy) {
        printf("OSR_RED='\\033[0;31m'\n");
        printf("OSR_GREEN='\\033[0;32m'\n");
        printf("OSR_YELLOW='\\033[0;33m'\n");
        printf("OSR_CYAN='\\033[0;36m'\n");
        printf("OSR_DIM='\\033[2m'\n");
        printf("OSR_NC='\\033[0m'\n");
    } else {
        printf(
            "OSR_RED='' OSR_GREEN='' OSR_YELLOW='' OSR_CYAN='' OSR_DIM='' OSR_NC=''\n");
    }
    printf("OSR_COLS=%ld\n", term_cols());
}

/* cmd_step_prefix -- "[03/12] " when a total is known, else nothing. */
static void cmd_step_prefix(void) {
    long total = env_long("OSR_STEP_TOTAL", 0);
    long n = env_long("OSR_STEP_N", 0);
    if (total <= 0) return;
    printf("[%02ld/%02ld] ", n, total);
}

/* --- the board's POSIX half --------------------------------------------- */

static int board_live(void) { return osr_ui_live(); }

/* board_on_signal -- an interrupt while the cursor is hidden: give it back
 * with write(2), the one output call a handler may make, then die of the
 * signal as if it had not been caught. */
static void board_on_signal(int sig) {
    static const char show[] = "\r\n\033[?25h";
    if (write(1, show, sizeof(show) - 1) < 0) {
        /* nothing else is safe to try here */
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void cursor_show(int on) {
    static int guarded = 0;

    if (!isatty(1)) return;
    if (!on && !guarded) {
        signal(SIGINT, board_on_signal);
        signal(SIGTERM, board_on_signal);
        signal(SIGHUP, board_on_signal);
        guarded = 1;
    }
    fputs(on ? "\033[?25h" : "\033[?25l", stdout);
    fflush(stdout);
}

static void board_put(const Str *frame, int live) {
    const char *p = str_text(frame);
    int rows = 0;
    Str o;

    str_init(&o);
    if (board.painted > 0) emit_cursor_up(&o, board.painted);
    while (*p != '\0') {
        const char *tab = strchr(p, '\t');
        const char *nl = strchr(tab, '\n');
        char col[16];
        size_t cl = (size_t)(tab - p);
        if (cl >= sizeof(col)) cl = sizeof(col) - 1;
        memcpy(col, p, cl);
        col[cl] = '\0';
        str_addc(&o, '\r');
        if (cl > 0) (void)expand_b(&o, color(col));
        str_add(&o, tab + 1, (size_t)(nl - tab - 1));
        if (cl > 0) (void)expand_b(&o, color("OSR_NC"));
        str_addz(&o, "\033[K\n");
        rows++;
        p = nl + 1;
    }
    str_addz(&o, "\033[J");
    out_flush(&o);
    str_free(&o);
    board.painted = live ? rows : 0;
}

/* --- the same loop, for callers inside the core (ui.h) ------------------- */

/* A dumb terminal (or none named) moves no cursor, and a block it cannot
 * rewind would stack every frame down the screen: plain lines there. */
int osr_ui_live(void) {
    return isatty(1) && !env_is_set("OSR_VERBOSE")
           && strcmp(env_str("TERM", "dumb"), "dumb") != 0;
}

/* paint_one -- one frame of the block: the tail, then spinner frame and
 * desc. Returns the rows painted, the next frame's painted. */
static int paint_one(int painted, int frame, const char *desc,
                     const char *log_path) {
    static const char frames[4] = { '|', '/', '-', '\\' };
    Str status;
    Str out;
    int drawn;

    str_init(&status);
    if (!expand_b(&status, color("OSR_CYAN"))) {
        str_addc(&status, frames[frame % 4]);
        if (!expand_b(&status, color("OSR_NC"))) {
            tag_pad(&status, 1);
            str_addz(&status, desc);
        }
    }
    str_init(&out);
    drawn = paint_block(&out, painted, log_path, str_text(&status));
    out_flush(&out);
    str_freev(&out, &status, (Str *)NULL);
    return drawn;
}

/* spin_sleep -- the pause between two frames. */
static void spin_sleep(void) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = OSR_SPIN_INTERVAL_NS;
    nanosleep(&ts, NULL);
}

/* cursor_hide_if_tty -- hide the cursor while the block repaints. */
static void cursor_hide_if_tty(void) { cursor_show(0); }

/* spin_until_gone -- spin beside a process this program did not fork, so it
 * cannot be waited for: kill(pid, 0) is the only "still alive?" POSIX offers a
 * non-parent, and works because the real parent reaps it. Returns the rows
 * painted. */
static int spin_until_gone(pid_t pid, const char *desc, const char *log_path) {
    int painted = 0;
    int frame = 0;

    cursor_hide_if_tty();
    while (kill(pid, 0) == 0) {
        painted = paint_one(painted, frame, desc, log_path);
        spin_sleep();
        frame++;
    }
    return painted;
}

int osr_ui_spin_child(pid_t pid, const char *desc, const char *log_path,
                      int *exit_status) {
    int painted = 0;
    int frame = 0;
    int status = 0;
    pid_t done;

    cursor_hide_if_tty();
    board.st0 = now_s();
    for (;;) {
        done = waitpid(pid, &status, WNOHANG);
        if (done == pid || done < 0) break;
        if (mine())
            board_paint(desc, log_path);
        else
            painted = paint_one(painted, frame, desc, log_path);
        spin_sleep();
        frame++;
    }
    if (exit_status != NULL) {
        *exit_status = done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return painted;
}

/* result_block -- collapse the painted rows onto one `<tag> <desc>` line,
 * the tag in color col and padded to the tag column. */
static void result_block(int painted, const char *tag, const char *col,
                         const char *desc) {
    Str line;
    Str out;

    str_init(&line);
    if (!expand_b(&line, color(col))) {
        str_addz(&line, tag);
        if (!expand_b(&line, color("OSR_NC"))) {
            tag_pad(&line, strlen(tag));
            str_addz(&line, desc);
        }
    }
    str_init(&out);
    done_block(&out, painted, str_text(&line));
    out_flush(&out);
    str_freev(&out, &line, (Str *)NULL);
}

void osr_ui_result(int painted, int ok, const char *desc) {
    if (mine()) {
        board_step_end(ok, desc);
        return;
    }
    result_block(painted, ok ? "[ok]" : "[!!]", ok ? "OSR_GREEN" : "OSR_RED",
                 desc);
}

void osr_ui_fail_tail(long n, const char *log_path) {
    size_t len = 0;
    char *buf;

    if (board.failed && board.pid == osr_pid()) {
        board_fail_tail(n, log_path);
        return;
    }
    buf = read_tail(log_path, n, &len);
    if (buf == NULL) return;
    fwrite(buf, 1, len, stderr);
    fflush(stderr);
    free(buf);
}

/* cmd_spin -- repaint until pid (the calling shell's child) exits, then
 * leave the row count in state_path for `result` to erase: each `osr ui` call
 * is a new process. desc stays raw: emit_status_line expands it, once. */
static int cmd_spin(const char *pid_s, const char *desc, const char *log,
                    const char *state_path) {
    int painted = spin_until_gone((pid_t)parse_int(pid_s), desc, log);
    FILE *fp;

    fp = fopen(state_path, "wb");
    if (fp != NULL) {
        fprintf(fp, "%d\n", painted);
        fclose(fp);
    }
    return 0;
}

/* read_painted -- the row count cmd_spin left behind. A missing or
 * unreadable file means "nothing on screen", which is also the state after
 * a step that finished before its first repaint. */
static int read_painted(const char *state_path) {
    FILE *fp = fopen(state_path, "rb");
    char buf[32];
    int n = 0;
    if (fp == NULL) return 0;
    if (fgets(buf, (int)sizeof(buf), fp) != NULL) {
        buf[strcspn(buf, "\r\n")] = '\0';
        n = parse_int(buf);
    }
    fclose(fp);
    if (n < 0) n = 0;
    return n;
}

/* cmd_result -- collapse the block cmd_spin left onto one `[ok]`, `[--]` or
 * `[!!] <desc>` line, and remove state_path. A `warn` step is a degraded
 * result rather than a broken run (an optional tool this distro does not
 * package): painting it red as `[!!]` taught people to ignore red. */
static int cmd_result(const char *state_path, const char *status,
                      const char *desc) {
    int warn = strcmp(status, "warn") == 0;
    int ok = strcmp(status, "ok") == 0;

    result_block(read_painted(state_path),
                 warn ? "[--]"
                 : ok ? "[ok]"
                      : "[!!]",
                 warn ? "OSR_YELLOW"
                 : ok ? "OSR_GREEN"
                      : "OSR_RED",
                 desc);
    remove(state_path);
    return 0;
}

/* usage -- split across several fputs calls on purpose: C90 only promises
 * 509 bytes for a single string literal. */
static int usage(void) {
    fputs("usage: osr ui <subcommand> [args]\n\n", stderr);
    fputs(
        "  vars                          shell assignments: OSR_RED..OSR_NC, OSR_COLS\n",
        stderr);
    fputs(
        "  step-prefix                   \"[NN/MM] \" from $OSR_STEP_N/$OSR_STEP_TOTAL\n",
        stderr);
    fputs(
        "  tty-mode                      exit 0 when the live window applies\n",
        stderr);
    fputs("  cursor-hide | cursor-show     ANSI cursor visibility (TTY only)\n",
          stderr);
    fputs(
        "  paint <painted> <log> <status>   repaint the block; exit = rows painted\n",
        stderr);
    fputs(
        "  done <painted> <line>         erase the block, print one result line\n",
        stderr);
    fputs(
        "  spin <pid> <desc> <log> <state>  repaint until pid exits; rows -> <state>\n",
        stderr);
    fputs(
        "  result <state> ok|warn|fail <desc>  compose the result line and collapse\n",
        stderr);
    fputs("  fail-tail <n> <log>           last n lines of <log> to stderr\n",
          stderr);
    return 2;
}

int osr_ui_main(int argc, char **argv) {
    /* Over 40 lines: one branch per subcommand. */
    const char *cmd;

    if (argc < 2) return usage();
    cmd = argv[1];

    if (strcmp(cmd, "vars") == 0) {
        cmd_vars();
        return 0;
    }
    if (strcmp(cmd, "step-prefix") == 0) {
        cmd_step_prefix();
        return 0;
    }
    if (strcmp(cmd, "tty-mode") == 0) return osr_ui_live() ? 0 : 1;
    if (strcmp(cmd, "cursor-hide") == 0) {
        cursor_hide_if_tty();
        return 0;
    }
    if (strcmp(cmd, "cursor-show") == 0) {
        if (isatty(1)) {
            fputs("\033[?25h", stdout);
            fflush(stdout);
        }
        return 0;
    }
    if (strcmp(cmd, "paint") == 0 && argc == 5) {
        Str out;
        int painted;
        str_init(&out);
        painted = paint_block(&out, parse_int(argv[2]), argv[3], argv[4]);
        out_flush(&out);
        str_free(&out);
        return painted > 255 ? 255 : painted;
    }
    if (strcmp(cmd, "done") == 0 && argc == 4) {
        Str out;
        str_init(&out);
        done_block(&out, parse_int(argv[2]), argv[3]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(cmd, "spin") == 0 && argc == 6) {
        return cmd_spin(argv[2], argv[3], argv[4], argv[5]);
    }
    if (strcmp(cmd, "result") == 0 && argc == 5) {
        return cmd_result(argv[2], argv[3], argv[4]);
    }
    if (strcmp(cmd, "fail-tail") == 0 && argc == 4) {
        osr_ui_fail_tail(parse_int(argv[2]), argv[3]);
        return 0;
    }
    return usage();
}

#else /* _WIN32 */

/* --- the Windows body ------------------------------------------------------
 *
 * The same window through the console API: SetConsoleCursorPosition back to
 * the top of the block, FillConsoleOutputCharacterA to clear a row. The child
 * is spawned with CreateProcess, its output redirected into a temp file that
 * the paint loop tails while it runs.
 */

#define OSR_STEP_TAIL_LINES 5
#define OSR_STEP_LINE_LEN   300
#define OSR_STEP_MAX_LINES  64

/* stream_is_console -- can this handle be repainted at all? A pipe or a file
 * has no cursor to move. */
static int stream_is_console(HANDLE h) {
    return h != NULL && h != INVALID_HANDLE_VALUE
           && GetFileType(h) == FILE_TYPE_CHAR;
}

/* step_temp_log_path -- the per-run scratch file a step's child writes its
 * output to, for the paint loop to tail: %TEMP%\osr-step-<pid>.log into out,
 * "" when that does not fit. */
static void step_temp_log_path(char *out, unsigned long out_sz) {
    char dir[300];
    DWORD n = GetTempPathA((DWORD)sizeof(dir), dir);
    unsigned long dir_len;
    unsigned long need;

    if (n == 0 || n >= sizeof(dir)) {
        if (out_sz > 0) out[0] = '\0';
        return;
    }

    dir_len = (unsigned long)strlen(dir);
    need = dir_len + (unsigned long)strlen("osr-step-XXXXXXXXXX.log");
    if (need >= out_sz) {
        if (out_sz > 0) out[0] = '\0';
        return;
    }

    sprintf(out, "%sosr-step-%lu.log", dir,
            (unsigned long)GetCurrentProcessId());
}

/* step_read_tail -- the last (up to) max_lines lines now in path, CR
 * stripped and cut to OSR_STEP_LINE_LEN, into lines. Returns how many. Reads
 * only the file's last 4 KiB while the child writes it: an approximation of
 * `tail`, fine for a cosmetic preview of a log that still lands whole. */
static unsigned long step_read_tail(const char *path,
                                    char lines[][OSR_STEP_LINE_LEN],
                                    unsigned long max_lines) {
    /* Over 40 lines: read the chunk, index its lines, copy the last ones. */
    FILE *fp;
    long size;
    static char buf[4096];
    size_t n;
    char *line_starts[OSR_STEP_MAX_LINES];
    unsigned long total;
    char *p, *line_start;
    unsigned long start, i, count;

    fp = fopen(path, "rb");
    if (fp == NULL) return 0;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    if (size > (long)sizeof(buf) - 1)
        fseek(fp, -(long)(sizeof(buf) - 1), SEEK_END);
    else
        fseek(fp, 0, SEEK_SET);
    n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    total = 0;
    line_start = buf;
    for (p = buf; *p != '\0' && total < OSR_STEP_MAX_LINES; p++) {
        if (*p == '\n') {
            *p = '\0';
            line_starts[total++] = line_start;
            line_start = p + 1;
        }
    }
    if (*line_start != '\0' && total < OSR_STEP_MAX_LINES)
        line_starts[total++] = line_start;

    start = (total > max_lines) ? (total - max_lines) : 0;
    count = 0;
    for (i = start; i < total; i++) {
        char *s = line_starts[i];
        unsigned long len = (unsigned long)strlen(s);
        if (len > 0 && s[len - 1] == '\r') s[--len] = '\0';
        if (len >= OSR_STEP_LINE_LEN) len = OSR_STEP_LINE_LEN - 1;
        memcpy(lines[count], s, len);
        lines[count][len] = '\0';
        count++;
    }
    return count;
}

/* step_write_line -- clear the console row the cursor is on, print text in
 * color clipped to the row, and advance to the next row. Re-reads the cursor
 * every time, for the reason in step_paint. */
static void step_write_line(HANDLE h, const char *text, WORD color) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    COORD pos;
    DWORD written;
    char clipped[OSR_STEP_LINE_LEN];
    unsigned long len;
    unsigned long cols;

    if (!GetConsoleScreenBufferInfo(h, &csbi)) {
        printf("%s\n", text);
        return;
    }
    pos.X = 0;
    pos.Y = csbi.dwCursorPosition.Y;
    cols = (unsigned long)csbi.dwSize.X;
    FillConsoleOutputCharacterA(h, ' ', (DWORD)cols, pos, &written);
    SetConsoleCursorPosition(h, pos);

    len = (unsigned long)strlen(text);
    if (len >= sizeof(clipped)) len = sizeof(clipped) - 1;
    memcpy(clipped, text, len);
    clipped[len] = '\0';
    if (cols > 0 && cols < sizeof(clipped) && len > cols) clipped[cols] = '\0';

    SetConsoleTextAttribute(h, color);
    fputs(clipped, stdout);
    SetConsoleTextAttribute(h, csbi.wAttributes);
    fputc('\n', stdout);
    fflush(stdout);
}

/* step_paint -- repaint the block in place: up to OSR_STEP_TAIL_LINES lines
 * of the step's log, then status_line bright. *painted is the rows the block
 * occupies; the way back to its top is the cursor's row now minus *painted,
 * never a remembered absolute row, so a console that scrolled since the last
 * paint cannot desync it. */
static void step_paint(HANDLE h, const char *log_path, int *painted,
                       const char *status_line) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    char tail[OSR_STEP_TAIL_LINES][OSR_STEP_LINE_LEN];
    unsigned long tail_count;
    unsigned long i;
    int drawn;

    if (!GetConsoleScreenBufferInfo(h, &csbi)) return;
    if (*painted > 0) {
        COORD up;
        up.X = 0;
        up.Y = csbi.dwCursorPosition.Y - (SHORT)*painted;
        if (up.Y < 0) up.Y = 0;
        SetConsoleCursorPosition(h, up);
    }

    tail_count = step_read_tail(log_path, tail, OSR_STEP_TAIL_LINES);
    drawn = 0;
    for (i = 0; i < tail_count; i++) {
        step_write_line(h, tail[i],
                        FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
        drawn++;
    }
    step_write_line(h, status_line,
                    FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE
                        | FOREGROUND_INTENSITY);
    drawn++;

    *painted = drawn;
}

/* step_erase -- clear the painted rows the block occupies and leave the
 * cursor on its top row, ready for the result line. */
static void step_erase(HANDLE h, int painted) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    COORD pos;
    int i;

    if (painted <= 0) return;
    if (!GetConsoleScreenBufferInfo(h, &csbi)) return;
    pos.X = 0;
    pos.Y = csbi.dwCursorPosition.Y - (SHORT)painted;
    if (pos.Y < 0) pos.Y = 0;
    SetConsoleCursorPosition(h, pos);

    for (i = 0; i < painted; i++) {
        step_write_line(h, "",
                        FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
    }

    if (!GetConsoleScreenBufferInfo(h, &csbi)) return;
    pos.X = 0;
    pos.Y = csbi.dwCursorPosition.Y - (SHORT)painted;
    if (pos.Y < 0) pos.Y = 0;
    SetConsoleCursorPosition(h, pos);
}

/* run_step_plain -- the non-TTY or OSR_VERBOSE path: log desc once and run
 * cmd with its output straight on the console. Returns system()'s status. */
static int run_step_plain(const char *desc, const char *cmd) {
    osr_infof("%s", desc);
    return system(cmd);
}

/* spawn_logged -- start `cmd /c <cmd>` (built-ins, pipes and quoting as
 * system() has them) with stdout and stderr in a fresh log_path and stdin
 * inherited, into *pi. 0 when the line is too long or the log file or the
 * process cannot be created. */
static int spawn_logged(const char *cmd, const char *log_path,
                        PROCESS_INFORMATION *pi) {
    STARTUPINFOA si;
    SECURITY_ATTRIBUTES sa;
    HANDLE log_handle;
    char cmdline[8192]; /* cmd.exe's own limit */
    BOOL ok;

    if (strlen("cmd /c ") + strlen(cmd) >= sizeof(cmdline)) return 0;
    sprintf(cmdline, "cmd /c %s", cmd);

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    log_handle = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log_handle == INVALID_HANDLE_VALUE) return 0;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = log_handle;
    si.hStdError = log_handle;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    memset(pi, 0, sizeof(*pi));
    ok =
        CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, pi);
    CloseHandle(log_handle);
    return ok != 0;
}

/* --- the board's Windows half ------------------------------------------- */

static int board_live(void) {
    return stream_is_console(GetStdHandle(STD_OUTPUT_HANDLE))
           && !env_is_set("OSR_VERBOSE");
}

/* board_on_ctrl -- Ctrl+C or a closed console while the cursor is hidden:
 * give it back, then let the default handler end the process. */
static BOOL WINAPI board_on_ctrl(DWORD type) {
    (void)type;
    cursor_show(1);
    return FALSE;
}

static void cursor_show(int on) {
    static int guarded = 0;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_CURSOR_INFO ci;

    if (!on && !guarded) {
        SetConsoleCtrlHandler(board_on_ctrl, TRUE);
        guarded = 1;
    }
    if (GetConsoleCursorInfo(h, &ci)) {
        ci.bVisible = on ? TRUE : FALSE;
        SetConsoleCursorInfo(h, &ci);
    }
}

/* blank_below -- clear n console rows under the cursor, leaving it where it
 * is: what is left of a taller block painted last time. */
static void blank_below(HANDLE h, int n) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    COORD at;
    DWORD written;
    int k;

    if (n <= 0 || !GetConsoleScreenBufferInfo(h, &csbi)) return;
    for (k = 0; k < n; k++) {
        at.X = 0;
        at.Y = (SHORT)(csbi.dwCursorPosition.Y + k);
        if (at.Y >= csbi.dwSize.Y) break;
        FillConsoleOutputCharacterA(h, ' ', (DWORD)csbi.dwSize.X, at, &written);
    }
}

static void board_put(const Str *frame, int live) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    const char *p = str_text(frame);
    int rows = 0;

    fflush(stdout);
    if (!GetConsoleScreenBufferInfo(h, &csbi)) return;
    if (board.painted > 0) {
        COORD top;
        top.X = 0;
        top.Y = (SHORT)(csbi.dwCursorPosition.Y - board.painted);
        if (top.Y < 0) top.Y = 0;
        SetConsoleCursorPosition(h, top);
    }
    while (*p != '\0') {
        const char *tab = strchr(p, '\t');
        const char *nl = strchr(tab, '\n');
        char col[16], text[OSR_STEP_LINE_LEN];
        size_t cl = (size_t)(tab - p);
        size_t tl = (size_t)(nl - tab - 1);
        if (cl >= sizeof(col)) cl = sizeof(col) - 1;
        if (tl >= sizeof(text)) tl = sizeof(text) - 1;
        memcpy(col, p, cl);
        col[cl] = '\0';
        memcpy(text, tab + 1, tl);
        text[tl] = '\0';
        step_write_line(h, text,
                        cl > 0 ? osr_classic_attr(col) : csbi.wAttributes);
        rows++;
        p = nl + 1;
    }
    blank_below(h, board.painted - rows);
    board.painted = live ? rows : 0;
}

/* run_step_board -- run_step_tty under the board: the step is a row of the
 * module's block while it runs, then a row with its time, or the board down
 * with the step in red and its tail framed below. Returns cmd's exit code. */
static int run_step_board(const char *desc, const char *cmd, char *log_path) {
    PROCESS_INFORMATION pi;
    DWORD exit_code;

    if (!spawn_logged(cmd, log_path, &pi)) {
        osr_board_suspend();
        return run_step_plain(desc, cmd);
    }
    board.st0 = now_s();
    for (;;) {
        DWORD wait_result = WaitForSingleObject(pi.hProcess, 200);
        board_paint(desc, log_path);
        if (wait_result == WAIT_OBJECT_0) break;
    }
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    osr_ui_append_log(log_path);
    board_step_end(exit_code == 0, desc);
    if (exit_code != 0) board_fail_tail(20, log_path);
    remove(log_path);
    return (int)exit_code;
}

/* run_step_tty -- the live spinner path: TTY attached, OSR_VERBOSE unset.
 * Returns cmd's exit code; runs it plain when it cannot be spawned. */
static int run_step_tty(HANDLE h, const char *desc, const char *cmd,
                        char *log_path) {
    /* Over 40 lines: spin, then the result line, the cursor and the tail. */
    static const char frames[4] = { '|', '/', '-', '\\' };
    PROCESS_INFORMATION pi;
    int painted;
    unsigned long frame;
    DWORD exit_code;
    CONSOLE_CURSOR_INFO cursor_info;
    BOOL cursor_was_visible;
    char status[OSR_STEP_LINE_LEN];
    char result[OSR_STEP_LINE_LEN];

    if (mine()) return run_step_board(desc, cmd, log_path);
    if (!spawn_logged(cmd, log_path, &pi)) return run_step_plain(desc, cmd);

    cursor_was_visible =
        GetConsoleCursorInfo(h, &cursor_info) && cursor_info.bVisible;
    cursor_show(0);

    painted = 0;
    frame = 0;
    for (;;) {
        DWORD wait_result = WaitForSingleObject(pi.hProcess, 200);
        sprintf(status, "%-*c%.*s", OSR_TAG_WIDTH, frames[frame % 4],
                (int)(sizeof(status) - OSR_TAG_WIDTH - 1), desc);
        step_paint(h, log_path, &painted, status);
        frame++;
        if (wait_result == WAIT_OBJECT_0) break;
    }

    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    step_erase(h, painted);
    /* %.*s: desc is unbounded, the line is not. */
    sprintf(result, "%-*s%.*s", OSR_TAG_WIDTH, exit_code == 0 ? "[ok]" : "[!!]",
            (int)(sizeof(result) - OSR_TAG_WIDTH - 1), desc);
    step_write_line(h, result,
                    exit_code == 0 ? (FOREGROUND_GREEN | FOREGROUND_INTENSITY)
                                   : (FOREGROUND_RED | FOREGROUND_INTENSITY));

    if (cursor_was_visible) cursor_show(1);

    if (exit_code != 0) {
        char tail[OSR_STEP_TAIL_LINES][OSR_STEP_LINE_LEN];
        unsigned long tail_count =
            step_read_tail(log_path, tail, OSR_STEP_TAIL_LINES);
        unsigned long i;
        for (i = 0; i < tail_count; i++) fprintf(stderr, "%s\n", tail[i]);
    }

    osr_ui_append_log(log_path);
    remove(log_path);
    return (int)exit_code;
}

int osr_run_step_cmd(const char *desc, const char *cmd) {
    HANDLE out_handle = GetStdHandle(STD_OUTPUT_HANDLE);

    osr_log_action("[RUN]", cmd);
    if (!stream_is_console(out_handle) || env_is_set("OSR_VERBOSE")) {
        return run_step_plain(desc, cmd);
    }

    {
        char log_path[300];
        step_temp_log_path(log_path, sizeof(log_path));
        if (log_path[0] == '\0') return run_step_plain(desc, cmd);
        return run_step_tty(out_handle, desc, cmd, log_path);
    }
}

int osr_ui_main(int argc, char **argv) {
    /* `osr ui` is a shell-facing surface, and no shell drives this core. */
    (void)argc;
    (void)argv;
    fputs(
        "osr ui: the step window is driven in process here, not from a shell\n",
        stderr);
    return 2;
}

#endif /* _WIN32 */
