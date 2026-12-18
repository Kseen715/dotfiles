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

/* The board (§3): while an install runs on a live terminal, one block at the
 * bottom of the screen repainted in place: the run's elapsed time, the module
 * running now with its rows and its step, and that step's tail. A finished
 * module settles above it as one line with its time, keeping its warnings.
 * Only the process that began it paints it; everywhere else every call below
 * is a no-op that returns 0, and the step window and the log lines print as
 * they always have. POSIX paints it with ANSI escapes, Windows (down to XP)
 * with the console API. */

/* osr_board_begin -- put the board up for a run of total modules, under
 * title. Returns 1 when it is up, 0 when the output is not live. */
int osr_board_begin(const char *title, long total);

/* osr_board_module -- module n of the run starts: the one before it settles
 * as its line. Returns 0 when there is no board. */
int osr_board_module(long n, const char *name);

/* osr_board_end -- the run finished: settle the last module, print the
 * closing `[+] <sentence>` line and every warning again, take the board down.
 * Returns 0 when there is no board, for the caller to print its own line. */
int osr_board_end(const char *sentence);

/* osr_board_suspend -- erase the block, for a child about to write to the
 * terminal itself; the next paint redraws it below what the child wrote. */
void osr_board_suspend(void);

/* osr_board_log_fd -- a new write fd on the run log for a child's output
 * that nothing captures, -1 when there is no board or stdout is not the
 * terminal. The caller closes it. */
int osr_board_log_fd(void);

/* osr_ui_append_log -- append the per-step log to $OSR_LOG, so the run log
 * stays complete. */
void osr_ui_append_log(const char *step_log);

#ifndef _WIN32

#include <sys/types.h>

/* osr_ui_live -- 1 when the live window applies: stdout is a TTY, OSR_VERBOSE
 * is unset and TERM names a terminal that is not dumb (§3 auto-degrade). */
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
