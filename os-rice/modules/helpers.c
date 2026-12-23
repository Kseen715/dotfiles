/* modules/helpers.c -- the "preferred application" layer: which program the
 * rest of the desktop launches when it needs a terminal or a file manager, and
 * a guarantee that the answer resolves to something installed.
 *
 * Every desktop environment has this and i3 has none of it. Thunar's "Open
 * Terminal Here" runs `exo-open --launch TerminalEmulator`, and exo resolves
 * that role through ~/.config/xfce4/helpers.rc; outside XFCE nothing writes
 * that file, so the menu entry silently does nothing.
 *
 *   1. exo            the resolver itself (Debian splits the tools out as
 *                     exo-utils; apt.map carries the row)
 *   2. a helper entry osr-term (i3/scripts/term.sh) is the session's one
 *      for osr-term   terminal launcher, and nothing ships the X-XFCE-Helper
 *                     .desktop exo needs to expand it. Pointing the role at
 *                     osr-term rather than at a terminal directly gives exo
 *                     the same degrade-to-something-that-runs behaviour as
 *                     $mod+Return.
 *   3. xterm          the escape hatch: every terminal a rice picks is
 *                     GPU-accelerated and can fail where the rest of the
 *                     session works, and then a plain terminal is the way to
 *                     find out why.
 *
 * Both files are seeded, not installed as layers (§5): which terminal opens is
 * a preference, and the user editing helpers.rc must be the last word.
 *
 * Linux-only; there is no #ifdef _WIN32 half. C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("helpers", helpers, OSR_POSIX, NOT_THEMABLE)

/* The role -> helper-id map exo reads. The values are helper IDS, not binaries:
 * exo expands each through a .desktop under /usr/share/xfce4/helpers/. */
static const char helpers_rc[] =
    "# Seeded once by os-rice (modules/helpers.c) - yours to edit, never rewritten.\n"
    "# Role -> helper id. exo-open --launch <role> resolves through this file;\n"
    "# the ids expand via /usr/share/xfce4/helpers/<id>.desktop.\n"
    "TerminalEmulator=osr-term\n"
    "FileManager=Thunar\n";

/* The helper entry upstream does not ship. X-XFCE-CommandsWithParameter is the
 * form used when a caller passes a command to run in the new terminal ("Open
 * Terminal Here" passes none, and falls back to X-XFCE-Commands). */
static const char osrterm_helper[] =
    "[Desktop Entry]\n"
    "Version=1.0\n"
    "Encoding=UTF-8\n"
    "Type=X-XFCE-Helper\n"
    "X-XFCE-Category=TerminalEmulator\n"
    "X-XFCE-CommandsWithParameter=osr-term -e \"%s\";\n"
    "X-XFCE-Commands=osr-term;\n"
    "Icon=utilities-terminal\n"
    "Name=Terminal\n";

int osrm_helpers(void) {
    static const char *const pkgs[] = { "exo", "xterm", NULL };
    Str path;
    int ok;

    ok = osr_pkg_install_step("Installing desktop helper resolution", pkgs);

    str_init(&path);
    str_addzz(&path, osr_mod_home(), "/.config/xfce4/helpers.rc",
              (const char *)NULL);
    if (!osr_seed_file(str_text(&path), helpers_rc)) {
        osr_warnf(
            "could not seed %s - Thunar's \"Open Terminal Here\" will do nothing",
            str_text(&path));
        ok = 0;
    }
    str_free(&path);

    /* Root-owned on purpose: a helper id is resolved from the system dir, and
     * the per-user ~/.local/share/xfce4/helpers path is not read by every exo
     * build. A seed never overwrites, so a distro that starts shipping this id
     * wins. OSR_XFCE_HELPERS_DIR is for the unit test (§11). */
    str_init(&path);
    str_addzz(&path,
              env_str("OSR_XFCE_HELPERS_DIR", "/usr/share/xfce4/helpers"),
              "/osr-term.desktop", (const char *)NULL);
    if (!osr_seed_file_root(str_text(&path), osrterm_helper)) {
        osr_warnf(
            "could not write the osr-term helper entry - "
            "set TerminalEmulator in ~/.config/xfce4/helpers.rc to a packaged terminal");
        ok = 0;
    }
    str_free(&path);
    return ok;
}
