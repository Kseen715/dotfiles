/* lib/gnome.h -- GNOME session detection, custom keybindings and Shell
 * extensions, one copy for every module that wants a Win-key shortcut in a
 * GNOME session (wofi's Super+R, cliphist's Super+V).
 *
 * GNOME has no compositor config file to write a keybind into: the shortcut
 * lives in dconf, under org.gnome.settings-daemon.plugins.media-keys, and is
 * registered through gsettings. Two steps, always in this order:
 *
 *   1. osr_gnome_free_binding("<Super>r")
 *   2. osr_gnome_keybind("wofi", "Application Launcher", "<Super>r",
 *                        "sh -c '...'")
 *
 * Everything here is idempotent and safe to re-run.
 *
 * C89 + POSIX.
 */
#ifndef OSR_GNOME_H
#define OSR_GNOME_H

/* osr_gnome_is_session -- 1 when XDG_CURRENT_DESKTOP or XDG_SESSION_DESKTOP
 * names GNOME: Ubuntu sets "ubuntu:GNOME", upstream plain "GNOME", and some
 * display managers set only the session variable. */
int osr_gnome_is_session(void);

/* osr_gsettings -- the gsettings to run, as an argv[0], in static storage.
 * The system binary when PATH finds a Homebrew, Nix, Flatpak or Snap one
 * first: that glib lacks the dconf GIO module, so it writes a keyfile nothing
 * in the session reads and still exits 0. */
const char *osr_gsettings(void);

/* osr_gnome_free_binding -- unbind every GNOME Shell / mutter key holding this
 * chord, since a built-in binding on the same chord silently wins over a
 * custom one. The keys come from what gsettings lists, and the match is the
 * chord in quotes, so "<Shift><Super>r" survives freeing "<Super>r".
 * Best effort; returns 1. */
int osr_gnome_free_binding(const char *binding);

/* osr_gnome_keybind -- register a custom shortcut at
 * .../custom-keybindings/<id>/ and append it to the shared list; an id already
 * in the list is left as it is. gnome-settings-daemon splits command into
 * argv but runs no shell, so a pipe or `||` needs an explicit `sh -c '...'`.
 * Returns 1. */
int osr_gnome_keybind(const char *id, const char *name, const char *binding,
                      const char *command);

/* osr_gnome_keybind_upgrade -- replace custom shortcut <id>'s command with
 * command when it is exactly old_command, the one an earlier os-rice wrote:
 * a command the user changed is theirs. Returns 1 when it was replaced. */
int osr_gnome_keybind_upgrade(const char *id, const char *old_command,
                              const char *command);

/* osr_gnome_unkeybind -- remove the custom shortcut at
 * .../custom-keybindings/<id>/: drop its path from the list and reset its
 * keys. Returns 1 when there was one, 0 when not (not an error). Two custom
 * shortcuts on one chord make GNOME fire one at random, so a module taking a
 * chord another module's shortcut holds removes that entry (the launchers do
 * this to each other's Super+R). */
int osr_gnome_unkeybind(const char *id);

/* osr_gnome_extension_install -- install one extensions.gnome.org extension by
 * UUID for this box's Shell major (the site serves a different zip per
 * major), then enable it. Best effort (§9): a failed download is reported and
 * the run continues. Enabling takes effect after a logout (Wayland) or
 * Alt+F2 r (X11). Returns 1 when the extension is installed on disk. */
int osr_gnome_extension_install(const char *desc, const char *uuid);

#endif /* OSR_GNOME_H */
