/* modules/logging.c -- a system log that SURVIVES A CRASH.
 *
 * A stock Void install logs the kernel ring to /var/log/dmesg.log at every
 * boot and overwrites it at the next one, and runs no syslog daemon at all, so
 * after a hard lock there is nothing to read: the file on disk describes the
 * boot that came AFTER the crash. Only fixable before the crash, hence an
 * install-time module.
 *
 * Per init, because the missing piece differs:
 *   runit   - no syslog daemon at all: socklog (the socket reader) + nanoklogd
 *             (the kernel-ring reader). Void ships both as socklog-void.
 *   systemd - journald is already running but defaults to Storage=auto, which
 *             means volatile until /var/log/journal exists. Creating the
 *             directory is the documented way to make it persistent; the
 *             drop-in states the intent.
 *   others  - openrc/sysvinit boxes ship a syslog daemon by default; say what
 *             was skipped rather than install a second one over it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("logging", logging, OSR_POSIX, NOT_THEMABLE)

#define JOURNALD_DROPIN "/etc/systemd/journald.conf.d/10-osr-persistent.conf"

/* log_runit -- socklog: socklog-unix reads /dev/log (everything that calls
 * syslog()), nanoklogd reads /dev/kmsg (the kernel ring, where a GPU or ACPI
 * failure is recorded). Both, or a crash's messages go unlogged. */
static int log_runit(void) {
    static const char *const socklog[] = { "socklog-void", NULL };
    int ok;

    /* _try: `socklog-void` is Void's name, and a runit box from another
     * distro (Artix, Hyperbola) may have neither the package nor a pkgmap
     * row. The service step below still reports the failure by name
     * ("package ships no runit service"). */
    ok = osr_pkg_install_step_try("Installing socklog (persistent system log)",
                                  socklog);
    ok = osr_service_enable("socklog-unix") && ok;
    ok = osr_service_enable("nanoklogd") && ok;
    osr_info("kernel log now persists in /var/log/socklog/kernel/");
    return ok;
}

/* log_systemd -- make journald persistent: create /var/log/journal and state
 * Storage=persistent in a drop-in, then restart journald. */
static int log_systemd(void) {
    char *argv[4];
    int ok;

    ok = osr_mkdir_p_root("/var/log/journal");
    ok = osr_mkdir_p_root("/etc/systemd/journald.conf.d") && ok;
    ok =
        osr_write_root(
            JOURNALD_DROPIN,
            "# Managed by os-rice (modules/logging.c).\n"
            "# Keep the journal across reboots, so the log of a crash outlives it.\n"
            "[Journal]\n"
            "Storage=persistent\n")
        && ok;
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"restart";
    argv[2] = (char *)"systemd-journald";
    argv[3] = NULL;
    (void)osr_run_root(argv);
    osr_info(
        "journal is persistent - `journalctl -b -1` reads the boot before a crash");
    return ok;
}

int osrm_logging(void) {
    const char *init = osr_mod_init();

    if (strcmp(init, "runit") == 0) return log_runit();
    if (strcmp(init, "systemd") == 0) return log_systemd();

    osr_warnf(
        "init '%s' ships its own syslog daemon - not installing a second one; "
        "check that /var/log survives a reboot before trusting it",
        init);
    return 1;
}
