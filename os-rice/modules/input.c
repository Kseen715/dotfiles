/* modules/input.c -- pointer, keyboard and remapping (i3-sugg §5). The X server
 * and xkb data come from modules/xorg.c; this is the layer on top of them:
 * gestures, dual-role keys, numlock, per-window layout.
 *
 *   libinput-gestures  three/four-finger swipes -> i3 workspace switching
 *   xcape              tap Ctrl for Escape, hold it for Ctrl (X11-level)
 *   keyd               the same idea at the kernel level, so it also works in
 *                      a TTY, in games that grab the keyboard, and under
 *                      Wayland
 *   kbdd               remembers the keyboard layout per window
 *   numlockx           numlock on at session start (X has no BIOS state)
 *
 * Deliberately NOT installed: `interception-tools` and `kmonad` are the other
 * two kernel-level remappers, and running two of them at once fights over the
 * same evdev grabs. Pick one: this module installs keyd. `fusuma` is
 * Ruby-gem-only and is not packaged on Void.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("input", input, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

/* in_input_group -- is the riced account a member of the `input` group, by
 * `id -nG <user>`? */
static int in_input_group(void) {
    Str groups;
    char *argv[4];
    const char *p;
    int member = 0;

    str_init(&groups);
    argv[0] = (char *)"id";
    argv[1] = (char *)"-nG";
    argv[2] = (char *)osr_mod_user();
    argv[3] = NULL;
    if (osr_run_capture(argv, &groups)) {
        /* Whole-word: a group called "inputrc" is not the input group. */
        p = str_text(&groups);
        while (!member && (p = strstr(p, "input")) != NULL) {
            int left = p == str_text(&groups) || is_space(p[-1]);
            int right = p[5] == '\0' || is_space(p[5]);
            member = left && right;
            p += 5;
        }
    }
    str_free(&groups);
    return member;
}

/* join_input_group -- add the riced account to `input`, which owns
 * /dev/input: libinput-gestures reads it directly. A failure warns. */
static void join_input_group(void) {
    char *argv[5];

    if (in_input_group()) {
        osr_infof("%s already in the input group - skipping", osr_mod_user());
        return;
    }
    osr_infof(
        "adding %s to the input group (libinput-gestures needs /dev/input)",
        osr_mod_user());
    argv[0] = (char *)"usermod";
    argv[1] = (char *)"-aG";
    argv[2] = (char *)"input";
    argv[3] = (char *)osr_mod_user();
    argv[4] = NULL;
    if (osr_run_root(argv) != 0)
        osr_warnf("could not add %s to input", osr_mod_user());
}

int osrm_input(void) {
    static const char *const pkgs[] = { "xf86-input-libinput",
                                        "xkeyboard-config",
                                        "setxkbmap",
                                        "xorg-xmodmap",
                                        "libinput-gestures",
                                        "xcape",
                                        "keyd",
                                        "kbdd",
                                        "numlockx",
                                        NULL };
    Str src;
    int ok;

    ok = osr_pkg_install_step("Installing input tools", pkgs);
    if (osr_have_cmd("libinput-gestures")) join_input_group();

    ok = osr_install_dotfile("input/libinput-gestures.conf",
                             ".config/libinput-gestures.conf")
         && ok;

    /* keyd is a system daemon with a root-owned config. It is SEEDED, not
     * owned: it remaps keys, and a user who has edited it must not have that
     * overwritten by a rerun. */
    str_init(&src);
    str_addzz(&src, osr_mod_dotfiles(), "/input/keyd-default.conf",
              (const char *)NULL);
    if (!file_exists("/etc/keyd/default.conf") && file_exists(str_text(&src))) {
        osr_info("seeding /etc/keyd/default.conf");
        (void)osr_mkdir_p_root("/etc/keyd");
        (void)osr_cp(str_text(&src), "/etc/keyd/default.conf", 1);
    }
    str_free(&src);

    if (!osr_service_enable("keyd"))
        osr_warn("could not enable keyd (needs a real init)");
    return ok;
}
