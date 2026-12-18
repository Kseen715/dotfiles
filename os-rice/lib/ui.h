/* lib/ui.h -- the live step window, for callers inside the core.
 *
 * Two implementations in lib/ui.c: the POSIX one paints with ANSI escapes
 * around a child it reaps with waitpid, the Windows one with the console API
 * around a CreateProcess handle. The shape of the call differs too, so the two
 * halves of this header are guarded rather than merged into one signature that
 * would fit neither. lib/module.c's osr_run_step drives either.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_UI_H
#define OSR_UI_H

#ifndef _WIN32

#include <sys/types.h>

/* osr_ui_live -- 1 when the live window applies: stdout is a TTY and
 * OSR_VERBOSE is unset (§3 auto-degrade). */
int osr_ui_live(void);

/* osr_ui_spin_child -- repaint the window, tailing log_path, until pid (a
 * child of this process) exits; reaps it and stores its exit code in
 * *exit_status when not NULL (1 when it did not exit normally). Returns the
 * rows the last paint left on screen, for osr_ui_result. */
int osr_ui_spin_child(pid_t pid, const char *desc, const char *log_path,
                      int *exit_status);

/* osr_ui_result -- erase the painted rows and leave one `[ok] <desc>` or
 * `[!!] <desc>` line, then show the cursor again. */
void osr_ui_result(int painted, int ok, const char *desc);

/* osr_ui_fail_tail -- the last n lines of a failed step's log, raw, to
 * stderr. Nothing when the log is missing or empty. */
void osr_ui_fail_tail(long n, const char *log_path);

/* osr_ui_append_log -- append the per-step log to $OSR_LOG, so the run log
 * stays complete. */
void osr_ui_append_log(const char *step_log);

#else /* _WIN32 */

/* osr_run_step_cmd -- run cmd, a whole command line handed to `cmd /c` the way
 * system() would, under a live status line labeled desc. Returns cmd's exit
 * code, 0 on success, and never ends the run: the caller decides
 * (lib/module.c's osr_run_step is the fatal, argv-taking form). Takes a line
 * because that is what its callers hold: a `winget install ...`, a vendor's
 * `irm | iex`. */
int osr_run_step_cmd(const char *desc, const char *cmd);

#endif /* _WIN32 */

#endif /* OSR_UI_H */
