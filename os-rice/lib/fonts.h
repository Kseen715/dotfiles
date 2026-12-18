/* lib/fonts.h -- Nerd Font installation, shared by the modules that want the
 * glyphs (terminals, prompts and theming).
 *
 * Best-effort by contract on both systems: a font is cosmetic, so a failure
 * warns and the module carries on rather than aborting a rice (§2). An
 * already registered family is a skip, and a skip is a success.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_FONTS_H
#define OSR_FONTS_H

/* osr_install_nerd_font -- ensure the Nerd Font variant of `name` (e.g.
 * "JetBrainsMono"; NULL or "" for that default) is installed.
 * POSIX: the release zip from ryanoasis/nerd-fonts, unpacked into the user's
 * font directory as OSR_USER (§8), then fc-cache. Always returns 1.
 * Windows: scoop's nerd-fonts bucket, else choco. Returns 0 when neither
 * manager is there or both failed. */
int osr_install_nerd_font(const char *name);

/* osr_step_nerd_font -- the "Installing JetBrains Mono Nerd Font" step of a
 * module that wants the glyphs. Returns the step's result. */
int osr_step_nerd_font(void);

#ifdef _WIN32
/* osr_font_installed -- is a font family whose name contains `name`,
 * case-insensitively, registered? Windows only: the POSIX side asks
 * fontconfig inside osr_install_nerd_font. */
int osr_font_installed(const char *name);
#endif

#endif /* OSR_FONTS_H */
