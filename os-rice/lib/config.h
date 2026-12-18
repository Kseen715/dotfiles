/* lib/config.h -- layered config by ownership.
 *
 * §5. Every config is split along ownership layers with distinct lifecycles,
 * and os-rice writes only what it owns:
 *
 *   00-env   user/machine   seeded once if absent, then kept
 *   10/20-*  dotfiles       overwrite on update, rice-independent
 *   90-*     rice           swapped on rice switch
 *   99-local machine        seeded empty once, never touched
 *
 * Where a single target file is unavoidable (.zshrc, .xprofile) os-rice owns
 * only a marked block; where the app has no include mechanism at all
 * (starship.toml, settings.json) the installed file is COMPOSED from a
 * dotfiles base plus a rice fragment, and is generated output either way --
 * edit the base or the fragment, never the result.
 *
 * Theme templates are lib/render.c's (osr_theme_source) and lib/module.c's
 * (osr_install_theme_layer); this unit is the layering, composing,
 * app-version-adapting and wallpaper half.
 *
 * Return 1 for success. A missing source a caller relies on (a base, a
 * palette) and a failed merge are fatal: osr_die.
 *
 * C89 + POSIX.
 */
#ifndef OSR_CONFIG_H
#define OSR_CONFIG_H

#include "common.h"

/* --- seeded layers (00-env, 99-local) ------------------------------------- */
/* osr_seed_once -- copy src to dst as the riced user only when nothing is at
 * dst (a dangling symlink counts as something). After that dst is the
 * machine's and os-rice never rewrites it. */
int osr_seed_once(const char *src, const char *dst);
/* osr_seed_empty -- create dst empty when nothing is there (99-local). */
int osr_seed_empty(const char *dst);

/* --- owned blocks inside a file os-rice does not own ---------------------- */
/* osr_compose_block -- append to out what path should hold with the os-rice
 * block `name` holding body: everything outside the markers verbatim, the
 * region between them replaced, appended when there is none yet. This is
 * osr_ensure_block without the write (`osr user compose-block`). */
void osr_compose_block(Str *out, const char *path, const char *name,
                       const char *body);
/* osr_ensure_block -- osr_compose_block written back to path as the riced
 * user, creating its directory. Returns 1 on success. */
int osr_ensure_block(const char *path, const char *name, const char *body);

/* osr_install_zsh_loader -- own the block in zshrc that sources every *.zsh
 * in rc_dir in lexical order (§5). */
int osr_install_zsh_loader(const char *rc_dir, const char *zshrc);
/* osr_install_zsh_zshenv -- own the block in zshenv that sets
 * skip_global_compinit=1: only .zshenv runs before Debian's global compinit.
 */
int osr_install_zsh_zshenv(const char *zshenv);
/* osr_install_xprofile_loader -- own the block in xprofile that sources
 * every *.sh in dir in lexical order (§5). */
int osr_install_xprofile_loader(const char *dir, const char *xprofile);

/* --- composed configs (no include mechanism) ------------------------------ */
/* osr_compose_json_config -- install at dst the dotfiles base with the rice
 * fragment's top-level keys merged over it (python3). No fragment or no
 * python3 installs the base alone (§9). Dies when base is missing or the
 * merge fails. */
int osr_compose_json_config(const char *base, const char *frag,
                            const char *dst);
/* osr_compose_starship_config -- install at dst the base up to its default
 * palette table (which must stay last in the file) followed by the rice's
 * frag. Dies when either is missing. */
int osr_compose_starship_config(const char *base, const char *frag,
                                const char *dst);

/* --- configs adapted to the installed app (§9: degrade, never break) ------ */
/* osr_install_foot_palette -- install the palette src at dst, its
 * [colors-dark]/[colors-light] sections renamed [colors]/[colors2] unless
 * the installed foot is 1.26+: an older foot refuses to start on them. */
int osr_install_foot_palette(const char *src, const char *dst);
/* osr_install_alacritty_config -- install src at dst, its [general] header
 * dropped for Alacritty 0.13 (0.14 moved `import` into it, and 0.13 would
 * ignore the whole file). Below 0.13 it warns that the file is ignored. */
int osr_install_alacritty_config(const char *src, const char *dst);

/* --- whole directories ---------------------------------------------------- */
/* osr_apply_config -- copy themes/<theme>/config/<name> into
 * ~/.config/<name>, for the theme.list `config:` directive. A theme without
 * it is warned about and returns 1. */
int osr_apply_config(const char *name);

/* --- Mozilla profiles ---------------------------------------------------- */
/* osr_mozilla_profiles -- append every profile directory under root
 * (~/.mozilla/firefox) to out, one per line: from profiles.ini when there is
 * one, else the *.default* and *.dev-edition* directories. */
void osr_mozilla_profiles(Str *out, const char *root);
/* osr_install_mozilla_layer -- user.js and/or chrome/userChrome.css into
 * every profile. Either path may be NULL or "". A profile-less app warns
 * rather than guessing a name the app would ignore. Returns 1. */
int osr_install_mozilla_layer(const char *root, const char *user_js,
                              const char *user_chrome);

/* --- .desktop launcher switches ------------------------------------------ */
#ifndef _WIN32
/* osr_desktop_add_flags -- add the switches flags to every launcher in
 * $OSR_DESKTOP_DIRS matching pattern ("*chromium*.desktop"), through a copy in
 * ~/.local/share/applications, which XDG ranks above the vendor's (§5). The
 * copy is rebuilt from the vendor file each run and keeps every caller's
 * switches under its own id (the module; two callers must not share one).
 * Returns how many launchers matched: 0 means the app is not installed. */
int osr_desktop_add_flags(const char *id, const char *pattern,
                          const char *flags);
#endif

/* --- wallpaper: one resolution, one installed copy (§6) ------------------
 *
 * Four consumers want the same answer (hyprpaper's `preload =`, hyprland's
 * `env = WALLPAPER_PATH`, gtklock's background, the recorded state), so it is
 * resolved once here, installed once into a user-owned directory, and every
 * consumer is handed the same absolute path.
 *
 * Both systems link these; only osr_wallpaper_set_live has two bodies
 * (SystemParametersInfo on Windows). `osr wallpaper` (lib/wallpaper.c) is the
 * command over them.
 */

/* osr_is_image -- 1 for an existing file whose extension says image
 * (case-sensitive: .jpg .jpeg .png .webp .bmp .gif and the uppercase .JPG
 * .JPEG .PNG .WEBP). By extension, so a theme's wallpapers/README.txt is
 * never painted. */
int osr_is_image(const char *path);

/* osr_theme_wallpapers -- append every image in theme_dir/wallpapers to out,
 * one per line, sorted. The first is the default; the picker scrolls the rest.
 */
void osr_theme_wallpapers(Str *out, const char *theme_dir);

/* osr_theme_wallpaper -- out set to the wallpaper the current theme should
 * use, "" when it ships none. A recorded per-theme choice that still exists
 * wins over the theme default, so a pick survives switching away and back. */
void osr_theme_wallpaper(Str *out);

/* osr_install_wallpaper -- install the current theme's wallpaper; out set to
 * where it landed, "" when there is none. */
void osr_install_wallpaper(Str *out);

/* osr_install_wallpaper_file -- copy src into ~/Pictures/Wallpapers (unless
 * an identical copy is there); out set to the installed path. The configs
 * point at that copy, so the wallpaper survives moving the repo. */
void osr_install_wallpaper_file(Str *out, const char *src);

/* osr_install_wallpaper_layer -- install a config layer carrying the
 * {{WALLPAPER_PATH}} placeholder, substituting the installed wallpaper. A
 * theme with no wallpaper substitutes empty: the config still lands. */
int osr_install_wallpaper_layer(const char *src, const char *dst);

/* osr_wallpaper_set_live -- hand the image to whichever setter this session
 * has (swww, hyprpaper, feh). Best-effort: a headless box has nothing to
 * paint and that is not a failure (§9). */
void osr_wallpaper_set_live(const char *img);

/* osr_wallpaper_record -- write the applied wallpaper down, the one place
 * that does: ~/.config/osr/wallpaper for non-shell consumers, and the
 * `wallpaper` key of the state file. */
void osr_wallpaper_record(const char *img);

/* osr_apply_wallpaper -- install, record and paint the theme's wallpaper,
 * the whole theme-apply step; record-only when headless. Returns 1. */
int osr_apply_wallpaper(void);

/* osr_wallpaper_library -- append every image the user can choose between to
 * out, one per line: the theme's own first, then ~/Pictures/Wallpapers,
 * deduplicated by basename. */
void osr_wallpaper_library(Str *out);

/* osr_choose_wallpaper -- make path the current theme's wallpaper: record the
 * choice, install a copy into the library, paint it. out set to the installed
 * path; logging goes to stderr, because stdout is the answer. Dies when path
 * is not an image. */
void osr_choose_wallpaper(Str *out, const char *path);

#endif /* OSR_CONFIG_H */
