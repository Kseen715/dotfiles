/* modules/fans.c -- quiet fan curves, keyed on a temperature that can be
 * trusted.
 *
 * A Super I/O chip (NCT6779D, IT87, ...) drives four or five fan headers, and
 * the BIOS leaves the ones it was never told about at full speed
 * (pwm<N>_enable = 0, pwm<N> = 255), idle or not. hwmon exposes them once the
 * driver is loaded.
 *
 * Only channels reading pwm<N>_enable = 0 are taken over: one on manual (1)
 * was set by a person, and one on the chip's Smart Fan modes (2..5) runs the
 * firmware's own curve. Taking either over would overrule a decision this
 * module did not make.
 *
 * The curve is steered by a CPU die sensor (coretemp, k10temp, zenpower,
 * cpu_thermal), never by the Super I/O board sensors, which routinely
 * misreport (an NCT6779D showing SYSTIN 120C and AUXTIN0 17.5C on an idle box
 * whose CPU is at 48C). With no die sensor the module refuses: a curve keyed
 * on a wrong number is worse than a loud fan. For the same reason the chip's
 * own auto points are no option, and the loop is fancontrol (lm-sensors):
 * packaged everywhere, and fail-open, restoring full speed on exit.
 *
 * The Super I/O driver is not auto-bound (the chip is found by probing a
 * legacy I/O port), and fancontrol naming a missing hwmon fails at boot, so
 * the driver goes into /etc/modules-load.d.
 *
 * The curve, silence-first (all dials are env, defaults below):
 *
 *   <= MINTEMP (45C)  ->  MINPWM (38/255, ~15%)
 *      MAXTEMP (75C)  ->  255, linear between
 *   MINSTART 100      the kick a stalled fan needs to start turning again
 *   MINSTOP  38       the lowest duty that keeps it turning once started
 *
 * A channel without a live tachometer (a three-pin fan, a splitter) is still
 * configured, without an FCFANS entry: fancontrol uses the tacho only to
 * verify spin-up.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* Super I/O chips carry at most this many fan headers; the loop below is over
 * channel numbers, so it needs a ceiling rather than a discovery pass. */
#define FAN_MAX_CH 8

/* A hwmon whose pwm channels this module may take over. */
typedef struct {
    Str dir;     /* <hwmon root>/hwmonN */
    Str base;    /* "hwmonN": the name /etc/fancontrol addresses it by */
    Str name;    /* the hwmon name: nct6779, it8728, ... */
    Str devpath; /* "devices/platform/nct6775.2576", for fancontrol's DEVPATH */
    Str driver;  /* the kernel module behind it, "" when it is not one */
    int ch[FAN_MAX_CH];   /* channel numbers reading pwm<n>_enable = 0 */
    int tach[FAN_MAX_CH]; /* 1 where fan<n>_input reports a live reading */
    int nch;
} Ctl;

/* The temperature the curve is steered by. */
typedef struct {
    Str dir, base, name, devpath;
    int temp; /* the temp<N>_input to read, 0 when none was found */
} Src;

/* CPU die sensors, in preference order. Everything else, every super-I/O
 * board sensor included, is untrusted on purpose; see the header. */
static const char *const trusted[] = { "coretemp", "k10temp",     "zenpower",
                                       "k8temp",   "cpu_thermal", NULL };

/* The paths below are overridable so the unit test can aim them at a
 * fixture tree (§11). */

/* hwmon_root -- the hwmon class directory ($OSR_HWMON_DIR). */
static const char *hwmon_root(void) {
    return env_str("OSR_HWMON_DIR", "/sys/class/hwmon");
}
/* fc_conf -- fancontrol's config file ($OSR_FANCONTROL_CONF). */
static const char *fc_conf(void) {
    return env_str("OSR_FANCONTROL_CONF", "/etc/fancontrol");
}
/* modload_conf -- the drop-in naming the Super I/O driver
 * ($OSR_MODULES_LOAD_CONF). */
static const char *modload_conf(void) {
    return env_str("OSR_MODULES_LOAD_CONF",
                   "/etc/modules-load.d/99-osr-fans.conf");
}

/* min_temp -- at or below this many degrees C a fan runs at min_pwm. */
static long min_temp(void) { return env_long("OSR_FAN_MINTEMP", 45); }
/* max_temp -- at this many degrees C a fan runs at max_pwm. */
static long max_temp(void) { return env_long("OSR_FAN_MAXTEMP", 75); }
/* min_pwm -- the duty (of 255) at and below min_temp. */
static long min_pwm(void) { return env_long("OSR_FAN_MINPWM", 38); }
/* max_pwm -- the duty (of 255) at max_temp. */
static long max_pwm(void) { return env_long("OSR_FAN_MAXPWM", 255); }
/* min_start -- the duty that starts a stalled fan. */
static long min_start(void) { return env_long("OSR_FAN_MINSTART", 100); }
/* min_stop -- the lowest duty that keeps a fan turning. */
static long min_stop(void) { return env_long("OSR_FAN_MINSTOP", 38); }
/* interval -- fancontrol's polling period in seconds. */
static long interval(void) { return env_long("OSR_FAN_INTERVAL", 10); }

/* read_long -- the number in a one-line sysfs file, dflt when the file is
 * absent (half of these attributes are optional on any given chip) or holds
 * anything else. */
static long read_long(const char *path, long dflt) {
    long v;
    return osr_read_long(path, &v) ? v : dflt;
}

/* attr -- "<dir>/<kind><n><suffix>" into out, replacing what it held, the one
 * string shape every read below needs. n <= 0 leaves the number out. */
static void attr(Str *out, const char *dir, const char *kind, int n,
                 const char *suffix) {
    str_setz(out, dir, "/", kind, (const char *)NULL);
    if (n > 0) str_addl(out, (long)n);
    if (suffix != NULL) str_addz(out, suffix);
}

/* sysfs_rel -- what a symlink under a hwmon really points at, as fancontrol
 * wants it: relative to /sys, so "devices/platform/coretemp.0". Everything
 * before "/devices/" is dropped, which is what makes the same code work
 * against a fixture tree rooted somewhere else entirely. */
static void sysfs_rel(Str *out, const char *link) {
    char resolved[OSR_PATH_MAX];
    const char *at;

    if (!osr_absolute_dir(link, resolved, sizeof resolved)) return;
    at = strstr(resolved, "/devices/");
    str_addz(out, at != NULL ? at + 1 : resolved);
}

/* target_name -- the last component of what path resolves to, appended to
 * out: for <hwmon>/device/driver, the kernel module's name. */
static void target_name(Str *out, const char *path) {
    char resolved[OSR_PATH_MAX];
    const char *slash;

    if (!osr_absolute_dir(path, resolved, sizeof resolved)) return;
    slash = strrchr(resolved, '/');
    str_addz(out, slash != NULL ? slash + 1 : resolved);
}

/* ctl_init -- an empty Ctl. */
static void ctl_init(Ctl *c) {
    str_initv(&c->dir, &c->base, &c->name, &c->devpath, &c->driver,
              (Str *)NULL);
    c->nch = 0;
}
/* ctl_free -- release a Ctl's strings. */
static void ctl_free(Ctl *c) {
    str_freev(&c->dir, &c->base, &c->name, &c->devpath, &c->driver,
              (Str *)NULL);
}
/* src_init -- an empty Src. */
static void src_init(Src *s) {
    str_initv(&s->dir, &s->base, &s->name, &s->devpath, (Str *)NULL);
    s->temp = 0;
}
/* src_free -- release a Src's strings. */
static void src_free(Src *s) {
    str_freev(&s->dir, &s->base, &s->name, &s->devpath, (Str *)NULL);
}

/* is_trusted -- is the hwmon name a CPU die sensor? */
static int is_trusted(const char *name) {
    int i;
    for (i = 0; trusted[i] != NULL; i++)
        if (strcmp(name, trusted[i]) == 0) return 1;
    return 0;
}

/* pick_temp -- the temp<N>_input to steer by within a trusted hwmon. The
 * package sensor is the right one where there is one (it is the hottest die
 * reading and the one that moves first); otherwise the lowest-numbered input,
 * which is temp1 on every driver in the list. */
static int pick_temp(const char *dir) {
    Str p, label;
    int n, found = 0;

    str_initv(&p, &label, (Str *)NULL);
    for (n = 1; n <= 32 && !found; n++) {
        attr(&p, dir, "temp", n, "_label");
        str_reset(&label);
        if (!osr_read_trim(&label, str_text(&p))) continue;
        if (strstr(str_text(&label), "Package id") == NULL) continue;
        attr(&p, dir, "temp", n, "_input");
        if (file_exists(str_text(&p))) found = n;
    }
    for (n = 1; n <= 32 && !found; n++) {
        attr(&p, dir, "temp", n, "_input");
        if (file_exists(str_text(&p))) found = n;
    }
    str_freev(&p, &label, (Str *)NULL);
    return found;
}

/* take_channels -- fill c from hwmon dir when it has channels pinned at full
 * speed; name is the hwmon's name. */
static void take_channels(const char *dir, const char *base, const char *name,
                          Ctl *c) {
    Str p;
    int ch[FAN_MAX_CH], tach[FAN_MAX_CH], nch = 0, n;

    str_init(&p);
    for (n = 1; n <= FAN_MAX_CH; n++) {
        attr(&p, dir, "pwm", n, NULL);
        if (!file_exists(str_text(&p))) continue;
        attr(&p, dir, "pwm", n, "_enable");
        /* 0 is "full on, nobody steering". Everything else (manual, the
         * chip's own modes, or the -1 of a driver with no control at all,
         * nouveau on some cards) is left alone. */
        if (read_long(str_text(&p), -1) != 0) continue;
        attr(&p, dir, "fan", n, "_input");
        ch[nch] = n;
        tach[nch] = read_long(str_text(&p), 0) > 0 ? 1 : 0;
        nch++;
    }
    if (nch > 0) {
        memcpy(c->ch, ch, sizeof ch);
        memcpy(c->tach, tach, sizeof tach);
        c->nch = nch;
        str_addz(&c->dir, dir);
        str_addz(&c->base, base);
        str_addz(&c->name, name);
        attr(&p, dir, "device", 0, NULL);
        sysfs_rel(&c->devpath, str_text(&p));
        attr(&p, dir, "device/driver", 0, NULL);
        target_name(&c->driver, str_text(&p));
    }
    str_free(&p);
}

/* scan_one -- fill `c` and/or `s` from one hwmonN directory. A hwmon can be
 * both (a chip with fan headers and a usable temperature), so these are two
 * questions asked of the same directory, not a choice between them. */
static void scan_one(const char *dir, const char *base, Ctl *c, Src *s) {
    Str p, name;
    int t = 0;

    str_initv(&p, &name, (Str *)NULL);
    attr(&p, dir, "name", 0, NULL);
    (void)osr_read_trim(&name, str_text(&p));

    if (s->temp == 0 && is_trusted(str_text(&name))) t = pick_temp(dir);
    if (t > 0) {
        s->temp = t;
        str_addz(&s->dir, dir);
        str_addz(&s->base, base);
        str_addz(&s->name, str_text(&name));
        attr(&p, dir, "device", 0, NULL);
        sysfs_rel(&s->devpath, str_text(&p));
    }

    if (c->nch == 0) take_channels(dir, base, str_text(&name), c);
    str_freev(&p, &name, (Str *)NULL);
}

/* scan_hwmons -- scan_one over every hwmonN under hwmon_root; the first hwmon
 * to answer each question wins. */
static void scan_hwmons(Ctl *c, Src *s) {
    Str list, dir, base;
    size_t pos = 0;
    Line line;

    str_initv(&list, &dir, &base, (Str *)NULL);
    osr_list_dir(&list, hwmon_root(), NULL, NULL);
    while (next_line(str_text(&list), list.len, &pos, &line)) {
        if (line.len < 6 || strncmp(line.start, "hwmon", 5) != 0) continue;
        str_reset(&base);
        str_add(&base, line.start, line.len);
        str_setz(&dir, hwmon_root(), "/", str_text(&base), (const char *)NULL);
        scan_one(str_text(&dir), str_text(&base), c, s);
    }
    str_freev(&list, &dir, &base, (Str *)NULL);
}

/* load_superio -- modprobe the Super I/O drivers by name, as nothing
 * auto-binds them. These two cover consumer and workstation boards; one for
 * a chip that is not there fails cleanly. */
static void load_superio(void) {
    static const char *const drivers[] = { "nct6775", "it87", NULL };
    char *argv[4];
    int i;

    for (i = 0; drivers[i] != NULL; i++) {
        argv[0] = (char *)"modprobe";
        argv[1] = (char *)"-q";
        argv[2] = (char *)drivers[i];
        argv[3] = NULL;
        (void)osr_run_root_quiet(argv);
    }
}

/* scan -- fill c and s from the hwmon tree. When no channel is found, load the
 * Super I/O drivers and look again: nothing may have asked for them. */
static void scan(Ctl *c, Src *s) {
    scan_hwmons(c, s);
    if (c->nch > 0) return;
    load_superio();
    ctl_free(c);
    src_free(s);
    ctl_init(c);
    src_init(s);
    scan_hwmons(c, s);
}

/* per_channel -- one /etc/fancontrol setting line: key, then a
 * `<hwmon>/pwm<n>=<value>` entry per channel of c. */
static void per_channel(Str *out, const char *key, const Ctl *c, long value) {
    int i;
    str_addzz(out, key, "=", (const char *)NULL);
    for (i = 0; i < c->nch; i++) {
        if (i > 0) str_addc(out, ' ');
        str_addzz(out, str_text(&c->base), "/pwm", (const char *)NULL);
        str_addl(out, (long)c->ch[i]);
        str_addc(out, '=');
        str_addl(out, value);
    }
    str_addc(out, '\n');
}

/* conf_text -- the whole /etc/fancontrol for steering c's channels by s,
 * appended to out. The DEVPATH and DEVNAME lines let fancontrol re-find the
 * hwmons after a reboot renumbers them. */
static void conf_text(Str *out, const Ctl *c, const Src *s) {
    /* Over 40 lines: one block per fancontrol setting, in file order. */
    int i, same = strcmp(str_text(&c->base), str_text(&s->base)) == 0;

    str_addz(out, "# managed by os-rice (modules/fans.c) -- regenerate with "
                  "`osr module run fans`\n"
                  "# Only channels that were pinned at full speed "
                  "(pwm<n>_enable = 0) are steered here;\n"
                  "# the curve reads ");
    str_addzz(out, str_text(&s->name),
              ", a CPU die sensor, because this "
              "board's super-I/O\n# temperatures cannot be trusted.\n",
              (const char *)NULL);
    str_addz(out, "INTERVAL=");
    str_addl(out, interval());
    str_addc(out, '\n');

    str_addzz(out, "DEVPATH=", str_text(&c->base), "=", str_text(&c->devpath),
              (const char *)NULL);
    if (!same)
        str_addzz(out, " ", str_text(&s->base), "=", str_text(&s->devpath),
                  (const char *)NULL);
    str_addc(out, '\n');

    str_addzz(out, "DEVNAME=", str_text(&c->base), "=", str_text(&c->name),
              (const char *)NULL);
    if (!same)
        str_addzz(out, " ", str_text(&s->base), "=", str_text(&s->name),
                  (const char *)NULL);
    str_addc(out, '\n');

    str_addz(out, "FCTEMPS=");
    for (i = 0; i < c->nch; i++) {
        if (i > 0) str_addc(out, ' ');
        str_addzz(out, str_text(&c->base), "/pwm", (const char *)NULL);
        str_addl(out, (long)c->ch[i]);
        str_addzz(out, "=", str_text(&s->base), "/temp", (const char *)NULL);
        str_addl(out, (long)s->temp);
        str_addz(out, "_input");
    }
    str_addc(out, '\n');

    /* Only channels with a live tachometer: fancontrol uses it to verify
     * spin-up, and pointing it at a header that always reads 0 would make it
     * declare a healthy fan dead and run everything at full speed. */
    str_addz(out, "FCFANS=");
    {
        int first = 1;
        for (i = 0; i < c->nch; i++) {
            if (!c->tach[i]) continue;
            if (!first) str_addc(out, ' ');
            first = 0;
            str_addzz(out, str_text(&c->base), "/pwm", (const char *)NULL);
            str_addl(out, (long)c->ch[i]);
            str_addzz(out, "=", str_text(&c->base), "/fan", (const char *)NULL);
            str_addl(out, (long)c->ch[i]);
            str_addz(out, "_input");
        }
    }
    str_addc(out, '\n');

    per_channel(out, "MINTEMP", c, min_temp());
    per_channel(out, "MAXTEMP", c, max_temp());
    per_channel(out, "MINSTART", c, min_start());
    per_channel(out, "MINSTOP", c, min_stop());
    per_channel(out, "MINPWM", c, min_pwm());
    per_channel(out, "MAXPWM", c, max_pwm());
}

/* same_text -- does path already hold want? Trailing newlines do not count on
 * either side, and an absent file equals an empty want. */
static int same_text(const char *path, const char *want) {
    char *buf;
    size_t len, wlen = strlen(want);
    int same;

    buf = slurp(path, &len);
    if (buf == NULL) return *want == '\0';
    while (len > 0 && buf[len - 1] == '\n') len--;
    while (wlen > 0 && want[wlen - 1] == '\n') wlen--;
    same = len == wlen && strncmp(buf, want, wlen) == 0;
    free(buf);
    return same;
}

/* What apply_conf writes, as one step, so a half-written config is never
 * left behind a spinner that already said [ok]. */
typedef struct {
    const Ctl *c;
    const Src *s;
} Apply;

/* apply_conf -- osr_step's thunk: write the modules-load.d drop-in (when the
 * channels have a driver) and /etc/fancontrol, as root. Returns 1. */
static int apply_conf(void *ctx) {
    const Apply *a = (const Apply *)ctx;
    char dir[OSR_PATH_MAX];
    Str body;

    /* /etc/modules-load.d is missing on Void, and `tee` into a missing
     * directory fails with a bare ENOENT that reads like a permissions
     * problem. */
    if (str_text(&a->c->driver)[0] != '\0') {
        osr_dirname(modload_conf(), dir, sizeof dir);
        (void)osr_mkdir_p_root(dir);

        str_init(&body);
        str_addz(&body, "# managed by os-rice (modules/fans.c): the super-I/O "
                        "driver behind the fan\n# headers is probed by port, "
                        "not by bus id, so nothing loads it on its own.\n");
        str_addzz(&body, str_text(&a->c->driver), "\n", (const char *)NULL);
        (void)osr_write_root(modload_conf(), str_text(&body));
        str_free(&body);
    }

    str_init(&body);
    conf_text(&body, a->c, a->s);
    (void)osr_write_root(fc_conf(), str_text(&body));
    str_free(&body);
    return 1;
}

/* announce -- one line saying which channels go on which curve. */
static void announce(const Ctl *c, const Src *s) {
    Str msg;
    int i;

    str_init(&msg);
    str_addzz(&msg, "fans: ", str_text(&c->name), " pwm", (const char *)NULL);
    for (i = 0; i < c->nch; i++) {
        if (i > 0) str_addc(&msg, ',');
        str_addl(&msg, (long)c->ch[i]);
    }
    str_addzz(&msg, " pinned full -> curve on ", str_text(&s->name), "/temp",
              (const char *)NULL);
    str_addl(&msg, (long)s->temp);
    str_addz(&msg, "_input: ");
    str_addl(&msg, min_pwm());
    str_addz(&msg, "/255 up to ");
    str_addl(&msg, min_temp());
    str_addz(&msg, "C, 255/255 at ");
    str_addl(&msg, max_temp());
    str_addc(&msg, 'C');
    osr_info(str_text(&msg));
    str_free(&msg);
}

/* steer -- install fancontrol, write the curve for c and s unless it is
 * already in place, and enable the service, restarting it on systemd when
 * the curve changed. Returns 0 when a step failed. */
static int steer(const Ctl *c, const Src *s) {
    static const char *const pkgs[] = { "lm_sensors", "fancontrol", NULL };
    char *argv[4];
    Apply a;
    Str want;
    int ok, changed;

    announce(c, s);
    str_init(&want);
    conf_text(&want, c, s);
    changed = !same_text(fc_conf(), str_text(&want));
    str_free(&want);

    ok = osr_pkg_install_step("Installing fancontrol", pkgs);
    a.c = c;
    a.s = s;
    if (changed)
        ok = osr_step("Writing the fan curve", apply_conf, &a) && ok;
    else
        osr_info("fans: the curve is already the one this module writes, "
                 "leaving it alone");
    if (!osr_service_enable("fancontrol"))
        osr_warn("could not enable fancontrol (needs a real init)");
    /* A running daemon reads the config once, at start. */
    if (changed && strcmp(osr_mod_init(), "systemd") == 0) {
        argv[0] = (char *)"systemctl";
        argv[1] = (char *)"restart";
        argv[2] = (char *)"fancontrol";
        argv[3] = NULL;
        (void)osr_run_root(argv);
    }
    return ok;
}

int osrm_fans(void) {
    const char *virt = env_str("OSR_VIRT", "none");
    Ctl c;
    Src s;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("fans");

    /* A guest has no fans: the host's hwmon is not passed through, and on the
     * rare setup where it is, the host owns that policy. */
    if (strcmp(virt, "none") != 0) {
        osr_infof("fans: %s guest - fans belong to the host, skipping", virt);
        return 1;
    }

    ctl_init(&c);
    src_init(&s);
    scan(&c, &s);

    if (c.nch == 0)
        osr_info(
            "fans: no fan header is pinned at full speed - nothing to "
            "quieten (a chip curve or a manual setting already owns them)");
    else if (s.temp == 0)
        osr_warnf("fans: %s has %d unmanaged fan header(s), but this machine "
                  "exposes no CPU die sensor (coretemp/k10temp/zenpower/"
                  "cpu_thermal) - refusing to build a curve on super-I/O board "
                  "temperatures, which read 120C on a cold board",
                  str_text(&c.name), c.nch);
    else
        ok = steer(&c, &s);

    ctl_free(&c);
    src_free(&s);
    return ok;
}
