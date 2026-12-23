/* modules/ufw.c -- host firewall (i3-sugg §7.1). ufw over raw nftables rules
 * because the rules a desktop needs are three lines, and gufw gives you a GUI
 * for the fourth.
 *
 * Policy is deliberately conservative and set only while ufw is inactive: deny
 * inbound, allow outbound. Rewriting an existing ruleset on every rerun would
 * silently undo whatever the machine's owner opened (§2 - never override user
 * state). The service is enabled, but that is the only mutation on a rerun.
 *
 * This closes mDNS (5353/udp) and KDE Connect (1714-1764) by default; a
 * desktop that needs them adds `ufw allow 5353/udp` and
 * `ufw allow 1714:1764/udp` (and /tcp) itself.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("ufw", ufw, OSR_POSIX, NOT_THEMABLE)

/* ufw_active -- 1 when `ufw status` reports an active firewall. */
static int ufw_active(void) {
    char *argv[] = { (char *)"ufw", (char *)"status", NULL };
    Str status;
    int active;

    str_init(&status);
    (void)osr_run_root_capture(argv, &status);
    active = strstr(str_text(&status), "Status: active") != NULL;
    str_free(&status);
    return active;
}

/* set_first_policy -- deny incoming, allow outgoing, then enable ufw. Each
 * failure is a warning: the module's result is the package install. */
static void set_first_policy(void) {
    char *argv[6];

    osr_info("setting the default ufw policy (deny in, allow out)");
    argv[0] = (char *)"ufw";
    argv[1] = (char *)"--force";
    argv[2] = (char *)"default";
    argv[3] = (char *)"deny";
    argv[4] = (char *)"incoming";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) osr_warn("ufw default deny incoming failed");
    argv[3] = (char *)"allow";
    argv[4] = (char *)"outgoing";
    if (osr_run_root(argv) != 0) osr_warn("ufw default allow outgoing failed");
    argv[2] = (char *)"enable";
    argv[3] = NULL;
    if (osr_run_root(argv) != 0) osr_warn("could not enable ufw");
}

int osrm_ufw(void) {
    static const char *const pkgs[] = { "ufw", "gufw", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing ufw", pkgs);
    if (osr_have_cmd("ufw")) {
        /* This module gives a box its first policy; it does not own the
         * firewall. */
        if (ufw_active())
            osr_info("ufw already active - leaving the existing ruleset alone");
        else
            set_first_policy();
    }
    if (!osr_service_enable("ufw"))
        osr_warn("could not enable the ufw service (needs a real init)");
    return ok;
}
