/* lib/common.h -- the shared kit behind the core, one header on both systems:
 * Str buffers, the environment read the way sh reads it, printf's %b, the log
 * line shape, small file and path helpers, and running other programs.
 * lib/common.c has a POSIX and a Win32 body only where a kernel answers.
 *
 * Some helpers reproduce sh on purpose (word splitting, `printf %b`, a missing
 * value reading as empty): the formats and manifests they parse were written
 * against sh's rules.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_COMMON_H
#define OSR_COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------
 * Str -- a grow-on-append byte buffer, always NUL-terminated once used
 * ------------------------------------------------------------------ */
typedef struct {
    char *p;
    size_t len;
    size_t cap;
} Str;

/* osr_die_oom -- print "out of memory" and exit 1: the one answer to a
 * failed allocation. */
void osr_die_oom(void);
/* str_init -- an empty Str, with nothing allocated yet. */
void str_init(Str *s);
/* str_add -- append n bytes; dies on out of memory. */
void str_add(Str *s, const char *b, size_t n);
/* str_addz -- append a NUL-terminated string. */
void str_addz(Str *s, const char *z);
/* str_addc -- append one byte. */
void str_addc(Str *s, char c);
/* str_addl -- append n in decimal. */
void str_addl(Str *s, long n);
/* str_setz -- reset, then append every argument up to a required NULL:
 *   str_setz(&path, home, "/.config/", name, (const char *)NULL);
 * A missing NULL walks off the argument list. */
void str_setz(Str *s, const char *first, ...);
/* str_addzz -- str_setz without the reset. */
void str_addzz(Str *s, const char *first, ...);
/* str_addlines -- append each string of a NULL-terminated array: the form for
 * text longer than the 509 bytes C89 promises a single literal. */
void str_addlines(Str *s, const char *const lines[]);
/* str_reset -- empty the buffer, keeping the allocation. */
void str_reset(Str *s);
/* str_free -- release the buffer; s is left empty and reusable. */
void str_free(Str *s);
/* str_initv -- str_init each buffer up to a NULL:
 * str_initv(&src, &dst, (Str *)NULL). */
void str_initv(Str *first, ...);
/* str_freev -- str_free each buffer up to a NULL. */
void str_freev(Str *first, ...);
/* str_text -- the bytes, never NULL (an untouched Str reads as ""). */
const char *str_text(const Str *s);
/* str_trim_trailing -- drop trailing bytes equal to c, as `$(...)` drops
 * trailing newlines. */
void str_trim_trailing(Str *s, char c);
/* str_add_squeezed -- append len bytes with every whitespace run collapsed to
 * one space and the ends trimmed. For the CPU model: Intel pads its brand
 * string inside the name ("i7-8550U  CPU"), and lscpu passes it on as is. */
void str_add_squeezed(Str *s, const char *p, size_t len);

/* out_flush -- write everything composed so far in one go, then flush. */
void out_flush(Str *s);
/* err_flush -- the same, to stderr. */
void err_flush(Str *s);

/* sh_quote -- append 'value' with sh single-quote escaping, so any byte
 * survives an eval. */
void sh_quote(Str *out, const char *value);
/* sh_assign -- append NAME='value' and a newline, for a shell to eval. */
void sh_assign(Str *out, const char *name, const char *value);

/* ---------------------------------------------------------------------
 * printf %b
 * ------------------------------------------------------------------ */

/* expand_b -- append s with printf's `%b` applied: backslash escapes are
 * interpreted (octal is `\0ddd`; an unknown escape stays literal, as in dash
 * and bash). Returns 1 when a `\c` stopped output: the caller drops the rest
 * of that printf, its newline included, as the shell would. */
int expand_b(Str *out, const char *s);

/* ---------------------------------------------------------------------
 * environment, terminal, palette
 * ------------------------------------------------------------------ */

/* env_str -- getenv, with sh's "unset and empty are the same" reading
 * (`${VAR:-}`): dflt for either. */
const char *env_str(const char *name, const char *dflt);
/* env_is_set -- is the variable set and non-empty? */
int env_is_set(const char *name);
/* env_long -- numeric env var; anything sh's `[ x -gt 0 ]` could not use
 * (empty, non-numeric, trailing junk) reads as dflt. */
long env_long(const char *name, long dflt);

/* color -- a palette variable (OSR_RED, OSR_NC, ...) as the environment holds
 * it: the LITERAL text '\033[0;31m', still to be run through expand_b. */
const char *color(const char *name);

/* fd_is_open -- is this descriptor open? */
int fd_is_open(int fd);
/* query_fd -- which descriptor answers "is stdout a terminal?": fd 3 when
 * open (a caller inside `$(...)` dups the shell's real stdout there), else
 * fd 1. Always 1 on Windows, where no shell wraps the core. */
int query_fd(void);

#define OSR_COLOR_NONE    0
#define OSR_COLOR_ANSI    1
#define OSR_COLOR_CLASSIC 2
/* osr_color_mode -- how fd can be colored: OSR_COLOR_ANSI (escapes),
 * OSR_COLOR_CLASSIC (an old Windows console: color only through the console
 * API) or OSR_COLOR_NONE (a pipe, a file, NO_COLOR). POSIX never returns
 * CLASSIC; a caller asking "any color?" compares against NONE. */
int osr_color_mode(int fd);

/* osr_paint_tagged -- log_line's shape printed to stream through whatever the
 * terminal supports: composed ANSI, or the console API on an old Windows
 * console. prefix may be NULL. A caller composing its own text wants
 * log_line. */
void osr_paint_tagged(FILE *stream, const char *color_env, const char *tag,
                      const char *prefix, const char *msg);
#ifdef _WIN32
/* osr_classic_attr -- the console attribute (a WORD) standing in for one
 * palette color, for an old console that takes no escapes. Keyed by the
 * palette variable rather than by the tag, so a new tag needs no entry. */
unsigned short osr_classic_attr(const char *color_env);
#endif

/* osr_term_cols_raw -- the terminal's own width, 0 when nothing can say. The
 * kernel/console half of term_cols; the $COLUMNS override and the floor are
 * applied by term_cols around it. */
long osr_term_cols_raw(void);

/* osr_palette_names -- the six palette variable names. */
#define OSR_PALETTE_COUNT 6
extern const char *const osr_palette_names[OSR_PALETTE_COUNT];
/* osr_palette_values -- the six LITERAL escape strings when color applies,
 * six empty strings when it does not: `[ -t 1 ] && [ -z "${NO_COLOR:-}" ]`,
 * asked of fd. */
const char *const *osr_palette_values(int fd);

/* term_cols -- $COLUMNS, else the terminal's own width, else 80, without
 * forking tput; widths under 20 fall back to 80. */
long term_cols(void);

/* ---------------------------------------------------------------------
 * the log line shape
 * ------------------------------------------------------------------ */

/* OSR_TAG_WIDTH -- every line this installer prints reserves this many
 * columns for its bracketed tag, so the messages all start in the same
 * column: the log tags' `%-8s`, the step tags ([ok]/[!!]/[--]) and the
 * spinner frame alike. */
#define OSR_TAG_WIDTH 8

/* tag_pad -- append the spaces that carry a tag of `tag_len` visible
 * columns out to OSR_TAG_WIDTH (at least one, so a tag at or past the
 * width still separates from its message). Call it AFTER the $OSR_NC
 * reset: the padding is not part of the colored run. */
void tag_pad(Str *out, size_t tag_len);

/* log_line -- printf '%b%-8s%b%s\n' "$color" "$tag" "$OSR_NC" "$msg",
 * appended to out. color_env names the palette variable ("OSR_CYAN"), tag
 * is the bracketed label ("[INFO]"), prefix is the runner's "[03/12] "
 * step counter or NULL. The message is a plain `%s`: log text is data. */
void log_line(Str *out, const char *color_env, const char *tag,
              const char *prefix, const char *msg);
/* osr_log_hook -- when set, every log line is offered to it first (tag and
 * message, no prefix); a nonzero return means it was shown, and the line is
 * not printed. lib/ui.c's board sets it while it is up. */
extern int (*osr_log_hook)(const char *tag, const char *msg);
/* osr_info -- an [INFO] line on stdout, printed now. */
void osr_info(const char *msg);
/* osr_warn -- a [WARN] line on stderr, printed now. */
void osr_warn(const char *msg);
/* osr_debug_line -- a [DEBUG] line on stderr, only when $OSR_DEBUG is set: a
 * theme apply skips dozens of steps by design, and printing each one would
 * bury the lines that say what changed. */
void osr_debug_line(const char *msg);
/* osr_success_line -- a [DONE] line on stdout, printed now. */
void osr_success_line(const char *msg);
/* osr_error_line -- an [ERROR] line on stderr. Does not exit: osr_die is the
 * fatal form. */
void osr_error_line(const char *msg);

/* osr_action_log -- the file every action is recorded in, kept across runs:
 * $OSR_ACTION_LOG, else /var/log/os-rice.log when this process may append to
 * it, else os-rice-uid<uid>.log under osr_tmpdir() (os-rice.log on Windows,
 * whose %TEMP% is per user). Resolved once per process. */
const char *osr_action_log(void);
/* osr_log_action -- append "<date> <time> [<pid>] <tag> <msg>" to the action
 * log. Every log line and every command run passes through it. A log that
 * cannot be written is skipped: recording never fails the caller. */
void osr_log_action(const char *tag, const char *msg);
/* osr_log_argv -- osr_log_action("[RUN]", ...) of argv, each word that a
 * shell would split sh-quoted, so the line can be pasted back. */
void osr_log_argv(char *const argv[]);

/* OSR_LOG_MSG_MAX -- how much of one formatted log line is kept. Log text is
 * a message, not a document: everything printed through these is a status
 * line, a path, or a package name. */
#define OSR_LOG_MSG_MAX 2048

/* osr_ver_cmp -- component-wise numeric compare, -1/0/1.
 * Missing components count as 0 (3 == 3.0.0, and 3.21 < 3.21.3), and each
 * component keeps its leading digits only, which is what makes 15-SP5,
 * 3.24_alpha and Ubuntu's 24.04 comparable at all. */
int osr_ver_cmp(const char *a, const char *b);

/* osr_infof -- osr_info with a printf format, cut at OSR_LOG_MSG_MAX. Here
 * and in the four below, the formatted text is never itself used as a
 * format. */
void osr_infof(const char *fmt, ...);
/* osr_info_installed -- "<name>[ <detail>] already installed - skipping", the
 * one wording for it. detail is the version or whatever else tells this
 * install apart; NULL or "" for none. */
void osr_info_installed(const char *name, const char *detail);
/* osr_debugf -- osr_debug_line with a printf format. */
void osr_debugf(const char *fmt, ...);
/* osr_warnf -- osr_warn with a printf format. */
void osr_warnf(const char *fmt, ...);
/* osr_successf -- osr_success_line with a printf format. */
void osr_successf(const char *fmt, ...);
/* osr_die -- osr_error_line with a printf format, then exit 1: the one fatal
 * path. */
void osr_die(const char *fmt, ...);

/* osr_meter_line -- one progress line on stdout, "  <label> 12 MiB / 340
 * MiB (3%)", label cut to fit $OSR_COLS so the numbers never fall off. Whole
 * lines rather than a \r-redrawn meter: the step window is a tail over a log
 * file, where a redraw reads as one endless line. */
void osr_meter_line(const char *label, long done, long total);

/* ---------------------------------------------------------------------
 * small file helpers every command needs
 * ------------------------------------------------------------------ */

/* slurp -- a whole file as a malloc'd NUL-terminated buffer (*len excludes
 * the NUL), NULL when it cannot be read. The caller frees it. */
char *slurp(const char *path, size_t *len);
/* file_exists -- `[ -f path ]`: a regular file, or a symlink to one. */
int file_exists(const char *path);
/* dir_exists -- `[ -d path ]`. */
int dir_exists(const char *path);
/* file_is_exec -- path exists and its owner may execute it; on Windows,
 * that it exists. */
int file_is_exec(const char *path);
/* osr_on_termux -- is this process running inside Termux? Debian-shaped
 * (apt, dpkg) but an Android app: its own package names under `pkg`
 * (lib/pkgmap/termux.map), and no root or sudo, so "as root" is "as us".
 * Probed once; 0 on Windows. */
int osr_on_termux(void);
/* osr_path_taken -- is anything at all at this path, a dangling symlink
 * included? Unlike file_exists: a seed-once layer must not overwrite a
 * deliberate link. */
int osr_path_taken(const char *path);
/* osr_absolute_dir -- an existing directory's canonical absolute path, the
 * `cd -- "$dir" && pwd` that turns a relative pick into something storable.
 * 0 when it cannot be resolved, and the caller keeps what it had. */
int osr_absolute_dir(const char *dir, char *out, unsigned long out_sz);
/* Line -- one line of a buffer, as next_line hands it out. */
typedef struct {
    const char *start;
    size_t len; /* without the newline */
    int had_newline;
} Line;
/* next_line -- the line of buf at *pos into out, advancing *pos past it; 0
 * at the end. A final line without a newline is still a line, as to sed. */
int next_line(const char *buf, size_t buf_len, size_t *pos, Line *out);
/* has_line -- is text one of the lines of list? */
int has_line(const Str *list, const char *text);
/* add_line -- append text as a line unless it is one already; 1 when it was
 * added. */
int add_line(Str *list, const char *text);
/* osr_split_words -- cut s in place at whitespace and store each word in argv
 * from argv[argc] on; returns the new count. argv must have the room, which
 * strlen(s) / 2 + 1 words always is. */
size_t osr_split_words(char *s, char **argv, size_t argc);
/* next_word -- the next whitespace-separated word at *p into word, advancing
 * *p past it; 0 when none is left. */
int next_word(const char **p, Str *word);
/* osr_read_trim -- a file's contents with surrounding whitespace removed,
 * appended to out; 1 when it was readable. For short sysfs values. */
int osr_read_trim(Str *out, const char *path);
/* osr_read_long -- osr_read_trim, then strtol over the WHOLE string; 0 when
 * the file is missing or holds anything else: acting on a half-parsed value
 * is worse than acting on none. */
int osr_read_long(const char *path, long *out);
/* osr_read_ulong -- osr_read_long with strtoul. */
int osr_read_ulong(const char *path, unsigned long *out);

/* is_space -- POSIX [[:space:]] in the C locale. */
int is_space(char c);

/* ends_with -- does s end in suffix? Case-sensitive. */
int ends_with(const char *s, const char *suffix);

/* OSR_PATH_MAX -- how long a path this tree is willing to compose. Not the
 * platform's own limit: it is the size of the fixed buffers a module or a
 * builder declares, chosen to hold any real config path with room to spare,
 * and the helpers below refuse rather than truncate when a path exceeds it. */
#define OSR_PATH_MAX 1024

/* osr_copy_bounded -- copy src into dst. Like the two below, 0 and an EMPTY
 * dst when it does not fit: a truncated path acts on the wrong file. */
int osr_copy_bounded(char *dst, unsigned long dst_sz, const char *src);
/* osr_append_bounded -- append suffix to dst; 0 and an empty dst when it does
 * not fit. */
int osr_append_bounded(char *dst, unsigned long dst_sz, const char *suffix);
/* osr_path_join -- a, '/', b into out, with no second separator when a ends
 * in one; 0 and an empty out when it does not fit. '/' on both systems: every
 * Windows API this tree calls takes it. */
int osr_path_join(char *out, unsigned long out_sz, const char *a,
                  const char *b);
/* osr_dir_of -- out set to `dirname path`: "." without a separator, the root
 * for a file in it. */
void osr_dir_of(Str *out, const char *path);
/* osr_dirname -- the directory holding path, "." when it has none. Both
 * separators count: argv[0] on Windows carries whichever was typed. Unlike
 * the helpers above, cut short to fit out. */
void osr_dirname(const char *path, char *out, unsigned long out_sz);
/* osr_basename -- the last component, as a pointer into path itself. */
const char *osr_basename(const char *path);

/* osr_home -- the riced account's home: $OSR_HOME first (a sudo'd or
 * elevated run is not that account), else $HOME or %USERPROFILE%. */
const char *osr_home(void);
/* osr_mkdir_parents -- `mkdir -p`, without the fork; 0 when the last
 * component could not be made. A bare drive letter ("C:") is skipped. */
int osr_mkdir_parents(const char *dir);
/* osr_copy_file -- copy src over dst, creating dst's parent tree first; 1 on
 * success. Overwrites unconditionally: a caller that must not clobber an
 * edit wants osr_seed_file (lib/module.h). */
int osr_copy_file(const char *src, const char *dst);
/* base_of -- `basename "$p"`: the last component, trailing slashes ignored. */
void base_of(Str *out, const char *path);
/* osr_files_equal -- `cmp -s a b`: both readable and byte for byte equal. */
int osr_files_equal(const char *a, const char *b);

/* ---------------------------------------------------------------------
 * running other programs
 * ------------------------------------------------------------------ */

/* osr_path_lookup -- `command -v <name>`: is there an executable of that name
 * on $PATH? The resolved path is appended to out when out is not NULL. */
int osr_path_lookup(const char *name, Str *out);
/* osr_run_quiet -- run argv with stdout and stderr on /dev/null, returning its
 * exit status (127 when it could not run), for a probe whose output is
 * noise. */
int osr_run_quiet(char *const argv[]);

#ifndef _WIN32
#include <sys/types.h>
/* osr_fork -- fork() with stdout and stderr flushed first, so the child does
 * not write the parent's buffered output a second time. */
pid_t osr_fork(void);
/* osr_wait -- wait for pid to end: its exit status, 1 when a signal ended it,
 * -1 when it could not be waited for. */
int osr_wait(pid_t pid);
#endif

/* ---------------------------------------------------------------------
 * the process, the filesystem, the terminal
 * ------------------------------------------------------------------ */

/* osr_setenv -- set name=value in this process's environment, which every
 * child inherits: the runner detects the facts once and every module sees
 * them. */
void osr_setenv(const char *name, const char *value);
/* osr_unsetenv -- remove name from this process's environment. */
void osr_unsetenv(const char *name);

/* osr_pid -- this process's id. */
long osr_pid(void);

/* osr_tmpdir -- where a scratch file goes: $TMPDIR, else /tmp, or on Windows
 * %TEMP%, %TMP%, then ".". $TMPDIR is honoured on both, so a test's sandbox
 * is obeyed wherever it runs. */
const char *osr_tmpdir(void);

/* osr_tmp_file -- a new empty file of this process's under osr_tmpdir(), its
 * name made of stem and suffix, its path into out; 0, warned, when it cannot
 * be made. Every account may read it; the caller removes it. */
int osr_tmp_file(Str *out, const char *stem, const char *suffix);

/* osr_scratch_fd -- len bytes of text in a private scratch file
 * (osr_tmp_file's name), as a descriptor rewound to the start,
 * or -1. The name is gone once the file is open; osr_scratch_close frees it.
 * For feeding a child more than a pipe holds: a pipe written to before the
 * child runs would wedge the writer. */
int osr_scratch_fd(const char *tag, const char *text, size_t len);

/* osr_scratch_close -- close what osr_scratch_fd handed out (on Windows, the
 * close deletes the file). A negative fd is ignored. */
void osr_scratch_close(int fd);

/* osr_list_dir -- the names in dir, sorted, appended one per line. With
 * marker: the subdirectories holding a file of that name (a theme is a
 * directory with a theme.list). With strip_suffix: the files ending in it,
 * suffix removed. With neither: every entry. Dot names are never listed, and
 * a missing dir lists nothing. */
void osr_list_dir(Str *out, const char *dir, const char *marker,
                  const char *strip_suffix);

/* osr_interactive -- is there a person at the other end, in both directions?
 * A picker has to print a prompt AND read an answer. */
int osr_interactive(void);

/* osr_tty_open -- the controlling terminal past any redirection, or NULL: a
 * picker's stdin or stdout may be a pipe carrying the answer. Returns the
 * read half, and the write half through out_stream (may be NULL). On POSIX
 * both are one FILE, so the caller closes it once. */
FILE *osr_tty_open(FILE **out_stream);

#endif /* OSR_COMMON_H */
