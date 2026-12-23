/* modules/pacman-multilib.c -- enable Arch's [multilib] repo, needed for
 * 32-bit packages (steam, lib32-*). Idempotent: the repo is added only once,
 * then the index refreshed. A no-op on non-pacman hosts.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("pacman-multilib", pacman_multilib, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "pacman", NEED_SKIP)

/* pacman_conf -- the file to enable the repo in ($OSR_PACMAN_CONF for the unit
 * tests, §11). */
static const char *pacman_conf(void) {
    return env_str("OSR_PACMAN_CONF", "/etc/pacman.conf");
}

/* has_packages -- can pacman install from [multilib]? Its list comes with a
 * full upgrade, which is the user's to agree to: 0, saying so, without one. */
static int has_packages(void) {
    if (!osr_pacman_has_list(NULL) || osr_pacman_has_list("multilib")) return 1;
    osr_warn("[multilib] is enabled but its package list is not here yet - "
             "run `pacman -Syu`, then this again");
    return 0;
}

int osrm_pacman_multilib(void) {
    char *buf;
    size_t len;
    char *argv[6];
    int enabled = 0;

    buf = slurp(pacman_conf(), &len);
    if (buf != NULL) {
        size_t pos = 0;
        Line l;
        while (!enabled && next_line(buf, len, &pos, &l))
            enabled = l.len == 10 && strncmp(l.start, "[multilib]", 10) == 0;
        free(buf);
    }
    if (enabled) {
        osr_infof("[multilib] already enabled in %s - skipping", pacman_conf());
        return has_packages();
    }
    /* A shell, deliberately: the append IS the mutation, and `sh -c` keeps it
     * one privileged command rather than a read, an edit and a write. */
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)"printf \"\\n[multilib]\\n"
                      "Include = /etc/pacman.d/mirrorlist\\n\" "
                      ">> \"$1\"";
    argv[3] = (char *)"sh";
    argv[4] = (char *)pacman_conf();
    argv[5] = NULL;
    if (!osr_run_step_root("Enabling [multilib] repository", argv)) return 0;
    /* The index does not know about the repo that was just enabled. */
    osr_pkg_refresh();
    return has_packages();
}
