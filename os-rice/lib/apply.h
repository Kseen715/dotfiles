/* lib/apply.h -- the theme-only apply (§6a).
 *
 * `osr theme <name>` re-runs the SAME modules a rice install runs, with every
 * mutating verb neutralized first, rather than keeping a second copy of the
 * mapping from a theme's config/ to the installed path, which would rot. What
 * survives is the file copying, which is what a theme is.
 *
 * C89 + POSIX.
 */
#ifndef OSR_APPLY_H
#define OSR_APPLY_H

/* osr_apply_verbs -- append every verb a theme apply neutralizes, one per line
 * in byte order: each function in lib/ that asks osr_theme_only() before
 * acting, read out of the sources so the list cannot drift from the code. */
void osr_apply_verbs(Str *out);

/* osr_theme_modules -- append the themable modules (lib/modules.c), one per
 * line: the rice's manifest in its order, then those installed since; with
 * rice "" or unknown, every themable module in byte order. Narrowing keeps an
 * apply from writing configs for programs this box does not have. */
void osr_theme_modules(Str *out, const char *rice);

/* osr_apply_theme -- the whole theme-only apply, for a caller that has
 * resolved OSR_USER/OSR_HOME: resolve the theme, neutralize every mutating
 * verb for the rest of this process, run the theme-carrying modules of the
 * recorded rice, the theme's whole-dir configs and the wallpaper, and record
 * the theme in the state file. A failing layer is warned about and skipped,
 * so the desktop is never half-painted. Returns 1.
 * Here rather than in the runner so a test can drive it against a throwaway
 * HOME: the runner resolves OSR_HOME from passwd. */
int osr_apply_theme(const char *name);

#endif /* OSR_APPLY_H */
