/* modules/gnome-layout.c -- switch keyboard layouts with Alt+Shift, without the
 * Shell's switcher popup, in a GNOME session.
 *
 * GNOME's own Super+Space opens InputSourcePopup, and SwitcherPopup.show()
 * takes a modal grab (Main.pushModal) on the press itself, before the 150 ms
 * popup delay. The focused window loses the keyboard for that moment, and
 * Chromium/Electron, JetBrains and some Qt apps do not put the caret back in
 * the text field: every layout switch costs a click to keep typing.
 *
 * A modifier-only XKB toggle takes the other route: mutter catches it and emits
 * modifiers-accelerator-activated, which the Shell answers with
 * _modifiersSwitcher(): the next source, activated directly, no popup, no
 * grab. grp:alt_shift_toggle is on mutter's list of those toggles; a non-
 * modifier one such as grp:win_space_toggle is not, which is why Super+Space
 * cannot be kept this way. Super+Space stays bound; it just keeps the popup.
 *
 * Appends to xkb-options rather than replacing it, so a compose key or other
 * option the user set is kept, and leaves a list that already holds a grp:
 * toggle alone: that toggle is the user's choice, and two fight.
 *
 * No package: mutter is the GNOME session. Inert outside GNOME. C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/gnome.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("gnome-layout", gnome_layout, OSR_POSIX, NOT_THEMABLE)
/* A GNOME setting: elsewhere nothing reads it. */
OSR_NEED("desktop", "==", "gnome", NEED_SKIP)

#define GL_SCHEMA "org.gnome.desktop.input-sources"
#define GL_TOGGLE "grp:alt_shift_toggle"

/* with_toggle -- the xkb-options list existing (as gsettings prints it) with
 * the Alt+Shift toggle appended, into value. */
static void with_toggle(Str *value, const Str *existing) {
    size_t len = existing->len;

    /* Every real XKB option is group:name, so a ":" is the sign there is
     * something to keep; the empty list has several spellings ("@as []",
     * "[]") and none of them holds one. */
    if (strchr(str_text(existing), ':') == NULL) {
        str_addz(value, "['" GL_TOGGLE "']");
        return;
    }
    if (len > 0 && str_text(existing)[len - 1] == ']') len--;
    str_add(value, str_text(existing), len);
    str_addz(value, ", '" GL_TOGGLE "']");
}

int osrm_gnome_layout(void) {
    Str existing;
    Str value;
    char *argv[6];
    int rc;

    str_initv(&existing, &value, (Str *)NULL);
    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"get";
    argv[2] = (char *)GL_SCHEMA;
    argv[3] = (char *)"xkb-options";
    argv[4] = NULL;
    (void)osr_run_user_capture(argv, &existing);
    str_trim_trailing(&existing, '\n');

    if (strstr(str_text(&existing), "grp:") != NULL) {
        osr_infof("  a layout toggle is already set: %s", str_text(&existing));
        str_freev(&existing, &value, (Str *)NULL);
        return 1;
    }

    with_toggle(&value, &existing);
    argv[1] = (char *)"set";
    argv[4] = (char *)str_text(&value);
    argv[5] = NULL;
    rc = osr_run_step_user("Switching layouts with Alt+Shift (no popup)", argv);
    str_freev(&existing, &value, (Str *)NULL);
    return rc;
}
