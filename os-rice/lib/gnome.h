/* lib/gnome.h -- GNOME session detection and custom-keybinding plumbing, the C
 * port of lib/gnome.sh. One copy for every module that wants a Win-key
 * shortcut in a GNOME session (wofi's Super+R, cliphist's Super+V, whatever
 * comes next).
 *
 * A GNOME session has no compositor config file to write a keybind into the
 * way a Hyprland or i3 rice does; the shortcut lives in dconf, under
 * org.gnome.settings-daemon.plugins.media-keys, and is registered through
 * gsettings. Two steps, always in this order:
 *
 *   1. osr_gnome_free_binding("<Super>r")
 *   2. osr_gnome_keybind("wofi", "Application Launcher", "<Super>r", "sh -c
 * '...'")
 *
 * Everything here is idempotent and safe to re-run.
 *
 * C89 + POSIX.
 */
#ifndef OSR_GNOME_H
#define OSR_GNOME_H

/* osr_gnome_is_session -- 1 when this is a GNOME session. Two variables are
 * read because Ubuntu sets XDG_CURRENT_DESKTOP=ubuntu:GNOME while upstream
 * GNOME sets plain GNOME, and a display manager may only set
 * XDG_SESSION_DESKTOP. */
int osr_gnome_is_session(void);

/* osr_gsettings -- the gsettings to run, as an argv[0].
 *
 * Not the literal "gsettings": PATH order decides which glib answers, and a
 * Homebrew or Nix glib earlier on PATH is built without the dconf GIO module.
 * It still exits 0 -- it writes to its own keyfile backend under
 * ~/.config/glib-2.0/settings, which nothing in the session reads -- so a
 * theme apply reported success while the desktop kept its old colours, and
 * even reading the key back through the same binary agreed with the write.
 * The session's settings live in the session's dconf, so prefer the system
 * binary and fall back to PATH only where there is none. */
const char *osr_gsettings(void);

/* osr_gnome_free_binding -- unbind every GNOME Shell / mutter key holding this
 * chord, so a custom shortcut can take it: an upstream keybinding on the same
 * chord silently WINS over a custom one, leaving a dead shortcut with nothing
 * to see. The key list is derived from what gsettings reports rather than
 * hand-kept, so a key that gains the binding in a future GNOME is freed the
 * day it does. The match is the binding quoted on both sides, so freeing
 * "<Super>r" leaves "<Shift><Super>r" -- a different chord in the same list --
 * alone. */
int osr_gnome_free_binding(const char *binding);

/* osr_gnome_keybind -- register a custom shortcut at
 * .../custom-keybindings/<id>/. Idempotent: a path already in the parent list
 * is left as it is.
 *
 * gnome-settings-daemon splits command with shell-style ARGV parsing but never
 * runs a shell of its own, so anything with a pipe or an `||` in it has to be
 * spelled as an explicit `sh -c '...'` by the caller. */
int osr_gnome_keybind(const char *id, const char *name, const char *binding,
                      const char *command);

/* osr_gnome_unkeybind -- remove the custom shortcut registered at
 * .../custom-keybindings/<id>/: drop its path from the parent list and reset
 * the child schema, so no orphan name/binding/command is left behind.
 * Returns 1 when there was one to remove, 0 when there was not.
 *
 * WHY this exists, when osr_gnome_free_binding already frees a chord: that one
 * only clears GNOME Shell and mutter keys. It cannot touch a CUSTOM shortcut,
 * because a custom shortcut is not a key holding a chord -- it is a whole
 * dconf path in a shared list. Two custom shortcuts on one chord is a state
 * gsettings accepts and GNOME resolves arbitrarily: one of them silently never
 * fires, and which one is not defined. So a module taking a chord that another
 * module's custom shortcut already holds has to remove that entry, not just
 * free the chord -- which is what the launcher modules do to each other's
 * Super+R (last one installed owns it).
 *
 * Idempotent: an id that is not in the list is not an error.
 */
int osr_gnome_unkeybind(const char *id);

/* osr_gnome_extension_install -- install one extensions.gnome.org extension by
 * UUID for the Shell major this box runs, then enable it. extensions.gnome.org
 * serves a DIFFERENT zip per Shell major, so the version goes into the query
 * and there is no version-independent download URL to hardcode.
 *
 * Best effort in both halves (§9): the download runs inside a step of its own
 * that reports and continues rather than ending the install, because a rice
 * must not die on an unreachable extensions site, and enabling only sticks once
 * the Shell has loaded the new extension -- on a live session that means a
 * logout (Wayland) or Alt+F2 r (X11), which is what the warning says. Returns 1
 * when the extension is now installed on disk.
 */
int osr_gnome_extension_install(const char *desc, const char *uuid);

#endif /* OSR_GNOME_H */
