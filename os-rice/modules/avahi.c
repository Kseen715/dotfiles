/* modules/avahi.c -- mDNS/zeroconf (i3-sugg §7.1). This is what makes
 * `.local` hostnames resolve, driverless network printers appear in CUPS, and
 * KDE Connect / LocalSend find peers at all.
 *
 * Two halves: the daemon (avahi) and the NSS plugin (nss-mdns). The daemon
 * alone is a half-configuration: the printer shows up in the CUPS web UI but
 * nothing can resolve its name, because /etc/nsswitch.conf still has no `mdns`
 * entry. The edit below is idempotent and only touches the hosts: line (§2).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("avahi", avahi, OSR_POSIX, NOT_THEMABLE)

#define NSSWITCH "/etc/nsswitch.conf"

/* is_hosts -- is l the hosts: line of nsswitch.conf? */
static int is_hosts(const Line *l) {
    return l->len >= 6 && strncmp(l->start, "hosts:", 6) == 0;
}

/* hosts_has_mdns -- does the first hosts: line of buf name an mdns source? */
static int hosts_has_mdns(const char *buf, size_t len) {
    Str line;
    size_t pos = 0;
    Line l;
    int found = 0;

    str_init(&line);
    while (next_line(buf, len, &pos, &l)) {
        if (!is_hosts(&l)) continue;
        str_add(&line, l.start, l.len);
        found = strstr(str_text(&line), "mdns") != NULL;
        break;
    }
    str_free(&line);
    return found;
}

/* add_mdns -- buf into out with mdns4_minimal first on its first hosts:
 * line, before dns, and [NOTFOUND=return] so a negative mDNS answer does not
 * stall every lookup (upstream's ordering). */
static void add_mdns(Str *out, const char *buf, size_t len) {
    size_t pos = 0;
    Line l;
    int rewrote = 0;

    while (next_line(buf, len, &pos, &l)) {
        if (!rewrote && is_hosts(&l)) {
            const char *p = l.start + 6;
            const char *end = l.start + l.len;
            str_addz(out, "hosts:");
            while (p < end && (*p == ' ' || *p == '\t')) str_addc(out, *p++);
            str_addz(out, "mdns4_minimal [NOTFOUND=return] ");
            str_add(out, p, (size_t)(end - p));
            rewrote = 1;
        } else {
            str_add(out, l.start, l.len);
        }
        str_addc(out, '\n');
    }
}

int osrm_avahi(void) {
    static const char *const pkgs[] = { "avahi", "nss-mdns", NULL };
    char *argv[4];
    char *buf;
    size_t len;
    Str out;
    int ok;

    ok = osr_pkg_install_step("Installing Avahi (mDNS)", pkgs);

    buf = slurp(NSSWITCH, &len);
    if (buf != NULL && hosts_has_mdns(buf, len)) {
        osr_info(NSSWITCH " already resolves mdns - skipping");
    } else if (buf != NULL) {
        osr_info("adding mdns4_minimal to the hosts: line in " NSSWITCH);
        (void)osr_cp(NSSWITCH, NSSWITCH ".bak", 1);
        str_init(&out);
        add_mdns(&out, buf, len);
        /* Written beside the original and moved into place: a half-written
         * nsswitch.conf is a box that cannot resolve anything. A move of a
         * file that never got written fails on its own and changes nothing. */
        (void)osr_write_root(NSSWITCH ".new", str_text(&out));
        argv[0] = (char *)"mv";
        argv[1] = (char *)NSSWITCH ".new";
        argv[2] = (char *)NSSWITCH;
        argv[3] = NULL;
        (void)osr_run_root(argv);
        str_free(&out);
    }
    free(buf);

    if (!osr_service_enable("avahi-daemon"))
        osr_warn("could not enable avahi-daemon (needs a real init)");
    return ok;
}
