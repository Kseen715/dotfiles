/* lib/migrate.h -- patch the layers install_layer can never reach.
 *
 * 00-env.zsh and 99-local.zsh are seeded once and are then user territory (§5).
 * That keeps a rice switch non-destructive, but it also means a fix shipped in
 * the repo never reaches a box installed before it. These helpers close that
 * gap without breaking the ownership rule: they only append text that cannot
 * destroy anything, or replace a region that matches, byte for byte, what
 * os-rice itself shipped. A region the user edited fails the exact match and
 * the caller reports it instead of guessing.
 *
 * Every write runs as the riced user, after a one-time <file>.pre-migrate
 * backup.
 *
 * C89 + POSIX.
 */
#ifndef OSR_MIGRATE_H
#define OSR_MIGRATE_H

/* osr_migrate_append -- append a blank line and text to file when detect_ere
 * matches no line in it; a missing file is left alone. Purely additive, so it
 * is safe on a file the user owns. Always returns 1. */
int osr_migrate_append(const char *file, const char *detect_ere,
                       const char *label, const char *text);

/* osr_migrate_replace -- replace the first literal occurrence of old in file
 * with new_text (empty deletes the region); 1 when the file was rewritten.
 * 0 when the file or the region is missing, the region is no longer
 * byte-identical, or the write failed: the caller's cue to warn, not force.
 * Literal, never a regex: these regions are full of $, [, * and backslashes,
 * and the exact match is the whole safety property. A re-run after a success
 * finds no match and returns 0. */
int osr_migrate_replace(const char *file, const char *label, const char *old,
                        const char *new_text);

/* osr_migrate_stale -- warn when detect_ere still matches a code line of file
 * (first non-blank character not '#'): a legacy only the user can resolve.
 * Comments are skipped because the replacement text explains what it
 * replaced, and would otherwise warn forever. Always returns 1. */
int osr_migrate_stale(const char *file, const char *detect_ere,
                      const char *what);

#endif /* OSR_MIGRATE_H */
