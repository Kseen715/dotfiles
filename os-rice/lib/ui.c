/* lib/ui.c -- the live step window: a dimmed tail of a step's own output with
 * a spinner line under it, repainted in place, collapsing to one [ok]/[!!]
 * line when the step finishes.
 *
 * Two bodies sharing no code: the POSIX one moves the cursor with ANSI
 * escapes, the Windows one with the console API, because an XP or Windows 7
 * console interprets no escape sequence, and unlike color a block that
 * repaints itself has nothing to degrade to. The tag column, the palette and
 * the log lines are lib/common.c's.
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

#include "common.h"
#include "cmds.h"
#include "ui.h"

#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>

#define OSR_TAIL_LINES_DEFAULT 5
#define OSR_SPIN_INTERVAL_NS   200000000L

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

/* --- the same loop, for callers inside the core (ui.h) ------------------- */

int osr_ui_live(void) { return isatty(1) && !env_is_set("OSR_VERBOSE"); }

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
static void cursor_hide_if_tty(void) {
    if (isatty(1)) {
        fputs("\033[?25l", stdout);
        fflush(stdout);
    }
}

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
    for (;;) {
        done = waitpid(pid, &status, WNOHANG);
        if (done == pid || done < 0) break;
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
    result_block(painted, ok ? "[ok]" : "[!!]", ok ? "OSR_GREEN" : "OSR_RED",
                 desc);
}

void osr_ui_fail_tail(long n, const char *log_path) {
    size_t len = 0;
    char *buf = read_tail(log_path, n, &len);
    if (buf == NULL) return;
    fwrite(buf, 1, len, stderr);
    fflush(stderr);
    free(buf);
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

#include "common.h"
#include "cmds.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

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
    char cmdline[1024];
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

    if (!spawn_logged(cmd, log_path, &pi)) return run_step_plain(desc, cmd);

    cursor_was_visible = FALSE;
    if (GetConsoleCursorInfo(h, &cursor_info)) {
        cursor_was_visible = cursor_info.bVisible;
        cursor_info.bVisible = FALSE;
        SetConsoleCursorInfo(h, &cursor_info);
    }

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

    if (cursor_was_visible) {
        cursor_info.bVisible = TRUE;
        SetConsoleCursorInfo(h, &cursor_info);
    }

    if (exit_code != 0) {
        char tail[OSR_STEP_TAIL_LINES][OSR_STEP_LINE_LEN];
        unsigned long tail_count =
            step_read_tail(log_path, tail, OSR_STEP_TAIL_LINES);
        unsigned long i;
        for (i = 0; i < tail_count; i++) fprintf(stderr, "%s\n", tail[i]);
    }

    remove(log_path);
    return (int)exit_code;
}

int osr_run_step_cmd(const char *desc, const char *cmd) {
    HANDLE out_handle = GetStdHandle(STD_OUTPUT_HANDLE);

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
