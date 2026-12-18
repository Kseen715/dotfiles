/* modules/swap.c -- memory: zram first, disk swap only for the rest. POSIX.
 *
 * Sizing, all MiB. Inputs are files/commands so the whole plan is mockable:
 * OSR_MEMINFO, OSR_PROC_SWAPS, OSR_SWAPFILE, OSR_FSTAB, OSR_ZRAM_CONF,
 * OSR_ZRAMEN_CONF, OSR_SYSCTL_CONF. The four knobs below are the only policy
 * dials.
 *
 *   zram   RAM <  24G -> RAM <= 8G: cover RAM in full (it compresses ~2-3x, so
 *                        this costs far less than its nominal size and keeps a
 *                        small box off the disk entirely)
 *                        RAM >  8G: min(RAM/2, 8G) - past that the CPU cost of
 *                        compressing outweighs the pages saved
 *          RAM >= 24G -> NONE. There is nothing to rescue: the box is not going
 *                        to thrash, and zram's swap device would compete with
 *                        the disk swap that suspend-to-disk resumes from.
 *   disk   RAM <= 16G  -> RAM: sized so hibernation/hybrid-sleep can write the
 *                        whole image (needs `resume=` on the kernel cmdline
 *                        too; this module sizes the space, it does not edit
 *                        the bootloader)
 *          RAM >  16G  -> 16G: hibernating 24G+ means writing 24G+ on every
 *                        sleep - not worth the disk or the wait, so this is
 *                        plain overflow swap and hibernation is off the table
 *   priority    zram 100, disk swapfile 10 - both live at once, and the kernel
 *                        fills the higher priority first: pages go to
 *                        RAM-speed compressed swap and only spill to the disk
 *                        when zram is full. (A swap PARTITION keeps whatever
 *                        priority its own fstab line gives it; that line is
 *                        the user's, not ours.)
 *   swappiness  zram present -> 100 + page-cluster=0 (compressed swap is cheap
 *                        and single-page, so lean on it - the disk stays out of
 *                        the way by priority, not by a timid swappiness)
 *               no zram      -> 10 (disk swap under a game/compile is stutter;
 *                        keep it for emergencies, not for routine reclaim)
 *
 * An existing swap PARTITION counts in full toward the disk target; only the
 * remainder becomes a swapfile on the root fs (the system drive, normally the
 * fastest one). That file is capped at half the free space there and rounded up
 * to whole GiB; a deficit under 1G buys nothing, so no file is made.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

/* MKSWAPFILE -- (re)create and enable the swapfile, run as
 * `sh -c MKSWAPFILE sh <file> <MiB> <priority>`: one root shell, because the
 * lock fd and the fallback chain do not survive separate escalations. */
static const char MKSWAPFILE[] =
    "set -e\n"
    /* A slow dd fallback looks hung, the natural reaction is to run the
     * module again, and two concurrent writes to one file corrupt both. */
    "exec 9>\"$1.lock\"\n"
    "if command -v flock >/dev/null 2>&1 && ! flock -n 9; then\n"
    "  echo \"swap: another run is already building $1 - skipping\" >&2\n"
    "  exit 0\n"
    "fi\n"
    "swapoff \"$1\" 2>/dev/null || true\n"
    "rm -f \"$1\"\n"
    /* mkswap --file creates the file itself: it fallocates (instant) and sets
     * nocow on btrfs. A pre-created file makes it fail ("cannot set
     * permissions on swap file: Success"). util-linux older than 2.38 has no
     * --file, so the fallback allocates by hand; mkswap's stderr stays
     * visible, as the only explanation of why. */
    "if ! mkswap -U clear --size \"$2M\" --file \"$1\"; then\n"
    "  rm -f \"$1\"\n"
    "  touch \"$1\"\n"
    "  chattr +C \"$1\" 2>/dev/null || true\n"
    "  chmod 600 \"$1\"\n"
    "  fallocate -l \"$2M\" \"$1\" 2>/dev/null ||\n"
    "    dd if=/dev/zero of=\"$1\" bs=1M count=\"$2\"\n"
    "  mkswap \"$1\"\n"
    "fi\n"
    "chmod 600 \"$1\"\n"
    "swapon --priority \"$3\" \"$1\"\n"
    "rm -f \"$1.lock\"\n";

/* Plan -- the measured machine plus the plan drawn from it, all MiB. */
typedef struct {
    long ram, ram_tier;
    long zram_want, zram_pct, zram_active;
    long disk_want, file_want;
    long have_zram, have_part, have_file;
    long free;
    long swappiness;
} Plan;

/* swapfile_path -- $OSR_SWAPFILE, else /swapfile. */
static const char *swapfile_path(void) {
    return env_str("OSR_SWAPFILE", "/swapfile");
}
/* meminfo_path -- $OSR_MEMINFO, else /proc/meminfo. */
static const char *meminfo_path(void) {
    return env_str("OSR_MEMINFO", "/proc/meminfo");
}
/* swaps_path -- $OSR_PROC_SWAPS, else /proc/swaps. */
static const char *swaps_path(void) {
    return env_str("OSR_PROC_SWAPS", "/proc/swaps");
}
/* fstab_path -- $OSR_FSTAB, else /etc/fstab. */
static const char *fstab_path(void) {
    return env_str("OSR_FSTAB", "/etc/fstab");
}
/* zconf_path -- $OSR_ZRAM_CONF, else the zram-generator drop-in. */
static const char *zconf_path(void) {
    return env_str("OSR_ZRAM_CONF", "/etc/systemd/zram-generator.conf");
}
/* zramen_path -- $OSR_ZRAMEN_CONF, else Void's zramen conf. */
static const char *zramen_path(void) {
    return env_str("OSR_ZRAMEN_CONF", "/etc/sv/zramen/conf");
}
/* sysctl_path -- $OSR_SYSCTL_CONF, else this module's sysctl drop-in. */
static const char *sysctl_path(void) {
    return env_str("OSR_SYSCTL_CONF", "/etc/sysctl.d/99-osr-swap.conf");
}

/* file_prio -- the swapfile's swap priority, below zram's 100. */
static long file_prio(void) { return env_long("OSR_SWAPFILE_PRIO", 10); }

/* gib_up -- round a MiB figure up to a whole GiB. */
static long gib_up(long mib) { return (mib + 1023) / 1024 * 1024; }

/* field -- the nth whitespace-separated field of a line, "" past the end. */
static void field(Str *out, const char *start, size_t len, int n) {
    size_t i = 0;
    int seen = 0;
    while (i < len) {
        size_t s;
        while (i < len && is_space(start[i])) i++;
        s = i;
        while (i < len && !is_space(start[i])) i++;
        if (i == s) break;
        if (++seen == n) {
            str_add(out, start + s, i - s);
            return;
        }
    }
}

/* mem_total -- MemTotal in MiB, 0 when absent, -1 when unreadable. */
static long mem_total(const char *path) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    long mib = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return -1;
    while (next_line(buf, len, &pos, &line)) {
        if (line.len < 9 || strncmp(line.start, "MemTotal:", 9) != 0) continue;
        {
            Str v;
            str_init(&v);
            field(&v, line.start, line.len, 2);
            mib = atol(str_text(&v)) / 1024;
            str_free(&v);
        }
        break;
    }
    free(buf);
    return mib;
}

/* read_swaps -- what is active now. /proc/swaps sizes are KiB; zram shows up as
 * a "partition" named /dev/zramN, so match the name before the type. */
static void read_swaps(Plan *p) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    int first = 1;

    p->have_zram = p->have_part = p->have_file = 0;
    buf = slurp(swaps_path(), &len);
    if (buf == NULL) return;
    while (next_line(buf, len, &pos, &line)) {
        Str name, type, size;
        long m;
        if (first) { /* the header line */
            first = 0;
            continue;
        }
        str_initv(&name, &type, &size, (Str *)NULL);
        field(&name, line.start, line.len, 1);
        field(&type, line.start, line.len, 2);
        field(&size, line.start, line.len, 3);
        m = atol(str_text(&size)) / 1024;
        if (strncmp(str_text(&name), "/dev/zram", 9) == 0)
            p->have_zram += m;
        else if (strcmp(str_text(&type), "partition") == 0)
            p->have_part += m;
        else
            p->have_file += m;
        str_freev(&name, &type, &size, (Str *)NULL);
    }
    free(buf);
}

/* free_mib -- the Available column of `df -Pk <dir>`, in MiB. */
static long free_mib(const char *dir) {
    Str out;
    char *argv[4];
    long mib = 0;

    str_init(&out);
    argv[0] = (char *)"df";
    argv[1] = (char *)"-Pk";
    argv[2] = (char *)dir;
    argv[3] = NULL;
    if (osr_run_capture(argv, &out)) {
        size_t pos = 0;
        Line line;
        if (next_line(str_text(&out), out.len, &pos, &line)
            && next_line(str_text(&out), out.len, &pos, &line)) {
            Str v;
            str_init(&v);
            field(&v, line.start, line.len, 4);
            mib = atol(str_text(&v)) / 1024;
            str_free(&v);
        }
    }
    str_free(&out);
    return mib;
}

/* size_zram -- the zram size the RAM tier wants, whether this init can
 * provide it, zramen's percentage form of it, and the swappiness that
 * follows from what the machine ends up with. */
static void size_zram(Plan *p) {
    long zram_off_at = env_long("OSR_ZRAM_OFF_AT", 24576);
    int zram_reachable;

    if (p->ram_tier >= zram_off_at)
        p->zram_want = 0;
    else if (p->ram_tier <= 8192)
        p->zram_want = p->ram_tier;
    else if (p->ram_tier / 2 > 8192)
        p->zram_want = 8192;
    else
        p->zram_want = p->ram_tier / 2;

    /* zram is a kernel module and init-agnostic; its setter is not: systemd
     * has zram-generator, runit has Void's zramen, and an init with neither
     * gets no zram. */
    zram_reachable = strcmp(osr_mod_init(), "systemd") == 0
                     || strcmp(osr_mod_init(), "runit") == 0;
    p->zram_active = (p->zram_want > 0 && zram_reachable) ? 1 : 0;

    /* zramen takes a PERCENTAGE of RAM plus an absolute MB ceiling. The
     * percentage carries the shape and ZRAM_MAX_SIZE pins the 8G ceiling
     * exactly, because a percentage of the real MemTotal would drift off the
     * tier. */
    p->zram_pct = (p->ram_tier > 0) ? p->zram_want * 100 / p->ram_tier : 0;
    if (p->zram_pct > 100) p->zram_pct = 100;

    /* zram is cheap and page-at-a-time; disk swap under load is stutter. */
    p->swappiness = p->zram_active ? 100 : 10;
}

/* size_file -- the swapfile the disk can afford: the disk target less any
 * swap partition, rounded up to whole GiB, then capped by free space; under
 * 1 GiB is none. Reads the active swap and the free space into p too. */
static void size_file(Plan *p) {
    long reserve = env_long("OSR_SWAP_RESERVE", 2048);
    long need, avail, cap, room;
    char dir[OSR_PATH_MAX];

    read_swaps(p);
    osr_dirname(swapfile_path(), dir, sizeof(dir));
    p->free = free_mib(dir);

    need = p->disk_want - p->have_part;
    if (need < 0) need = 0;
    need = gib_up(need);
    /* The current swapfile is deleted before a new one is written, so its
     * blocks are free space too. Two limits, whichever bites first: never take
     * more than half of what is available (a ratio, for big disks), and always
     * leave the reserve behind (an absolute floor: half of a nearly-full disk
     * is still not enough room to survive an update). */
    avail = p->free + p->have_file;
    cap = avail / 2;
    room = avail - reserve;
    if (cap > room) cap = room;
    if (cap < 0) cap = 0;
    if (need > cap) {
        osr_warnf(
            "swap: want %ldM of swapfile but only %ldM is spendable on %s - capping",
            need, cap, dir);
        need = cap / 1024 * 1024;
    }
    if (need < 1024) need = 0;
    p->file_want = need;
}

/* swap_plan -- read the machine and fill the plan. Pure measurement plus
 * arithmetic: it mutates nothing. Dies when MemTotal cannot be read. */
static void swap_plan(Plan *p) {
    long hib_max = env_long("OSR_HIBERNATE_MAX_RAM", 16384);
    long disk_cap = env_long("OSR_SWAP_MAX", 16384);

    p->ram = mem_total(meminfo_path());
    if (p->ram < 0) osr_die("swap: cannot read %s", meminfo_path());
    if (p->ram <= 0) osr_die("swap: no MemTotal in %s", meminfo_path());

    /* Tier on the INSTALLED size, not MemTotal: the kernel/firmware reserve a
     * few hundred MiB, so a 24G machine reports ~23.4G and would fall a tier
     * short. RAM ships in 2GiB steps, so rounding up to the next 2GiB recovers
     * the number on the spec sheet without ever inventing a tier. */
    p->ram_tier = (p->ram + 2047) / 2048 * 2048;
    p->disk_want = (p->ram_tier <= hib_max) ? p->ram_tier : disk_cap;

    size_zram(p);
    size_file(p);
}

/* zram_conf -- the zram-generator drop-in for the computed size. A literal
 * size, not an expression, so the plan and the config can never disagree. */
static void zram_conf(Str *out, const Plan *p) {
    str_addz(out,
             "# managed by os-rice (modules/swap.c)\n[zram0]\nzram-size = ");
    str_addl(out, p->zram_want);
    str_addz(out, "\ncompression-algorithm = zstd\nswap-priority = 100\n");
}

/* zramen_conf -- Void's zramen reads /etc/sv/zramen/conf as plain shell. Keys
 * are the ones the packaged conf documents (ZRAM_SIZE is a percentage,
 * ZRAM_MAX_SIZE an MB cap); zstd and priority 100 keep it in step with the
 * zram-generator drop-in so both inits land on the same policy. */
static void zramen_conf(Str *out, const Plan *p) {
    str_addzz(out, "# managed by os-rice (modules/swap.c)\n",
              "export ZRAM_COMP_ALGORITHM=zstd\n", "export ZRAM_PRIORITY=100\n",
              "export ZRAM_SIZE=", (const char *)NULL);
    str_addl(out, p->zram_pct);
    str_addz(out, "\nexport ZRAM_MAX_SIZE=");
    str_addl(out, p->zram_want);
    str_addc(out, '\n');
}

/* sysctl_conf -- how hard the kernel leans on whatever swap it ended up
 * with. */
static void sysctl_conf(Str *out, const Plan *p) {
    str_addz(out, "# managed by os-rice (modules/swap.c)\nvm.swappiness = ");
    str_addl(out, p->swappiness);
    str_addc(out, '\n');
    /* zram is single-page and cheap: reading ahead 8 pages per fault only
     * wastes decompression. Irrelevant (and unset) when swap is a disk -
     * including the case where zram was WANTED but the init could not provide
     * it. */
    if (p->zram_active) str_addz(out, "vm.page-cluster = 0\n");
}

/* same_text -- does path hold want? Trailing newlines do not count on either
 * side, and a missing file holds "". */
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

/* apply_zramen -- osr_step body: write zramen's conf from the Plan in ctx,
 * then enable and restart the service. Always 1. */
static int apply_zramen(void *ctx) {
    const Plan *p = (const Plan *)ctx;
    Str body;
    char *argv[5];

    str_init(&body);
    zramen_conf(&body, p);
    (void)osr_write_root(zramen_path(), str_text(&body));
    str_free(&body);
    (void)osr_service_enable("zramen");
    /* The service only reads conf at start, so a resize needs a restart. `sv`
     * is a no-op-with-a-message when the service was only just linked. */
    argv[0] = (char *)"sv";
    argv[1] = (char *)"restart";
    argv[2] = (char *)"zramen";
    argv[3] = NULL;
    (void)osr_run_root_quiet(argv);
    return 1;
}

/* apply_zram -- osr_step body: write the zram-generator drop-in from the
 * Plan in ctx, then restart the zram unit. Always 1. */
static int apply_zram(void *ctx) {
    const Plan *p = (const Plan *)ctx;
    Str body;
    char *argv[4];

    str_init(&body);
    zram_conf(&body, p);
    (void)osr_write_root(zconf_path(), str_text(&body));
    str_free(&body);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"daemon-reload";
    argv[2] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"restart";
    argv[2] = (char *)"systemd-zram-setup@zram0.service";
    argv[3] = NULL;
    (void)osr_run_root(argv);
    return 1;
}

/* disable_zram -- tear down zram we configured earlier (a RAM upgrade past the
 * threshold, or a retuned knob). Only ever removes OUR drop-in. */
static int disable_zram(void *ctx) {
    char *argv[4];
    (void)ctx;
    argv[0] = (char *)"rm";
    argv[1] = (char *)"-f";
    argv[2] = (char *)zconf_path();
    argv[3] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"daemon-reload";
    argv[2] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"swapoff";
    argv[1] = (char *)"/dev/zram0";
    argv[2] = NULL;
    (void)osr_run_root(argv);
    return 1;
}

/* apply_sysctl -- osr_step body: write the sysctl drop-in from the Plan in
 * ctx and load it now. Always 1. */
static int apply_sysctl(void *ctx) {
    const Plan *p = (const Plan *)ctx;
    Str body;
    char dir[OSR_PATH_MAX];
    char *argv[4];

    /* mkdir first: Void ships no /etc/sysctl.d, and `tee` into a missing
     * directory fails with a bare "No such file or directory". It is still the
     * right target: Void's runit core-service 08-sysctl.sh applies its *.conf
     * files at every boot, and /etc/sysctl.conf is the admin's. */
    osr_dirname(sysctl_path(), dir, sizeof(dir));
    (void)osr_mkdir_p_root(dir);

    str_init(&body);
    sysctl_conf(&body, p);
    (void)osr_write_root(sysctl_path(), str_text(&body));
    str_free(&body);

    argv[0] = (char *)"sysctl";
    argv[1] = (char *)"-p";
    argv[2] = (char *)sysctl_path();
    argv[3] = NULL;
    (void)osr_run_root(argv);
    return 1;
}

/* make_file -- osr_step body: (re)create the swapfile at the Plan's
 * file_want MiB and enable it, through MKSWAPFILE as root. 1 when it exited
 * 0. */
static int make_file(void *ctx) {
    const Plan *p = (const Plan *)ctx;
    Str mib, prio;
    char *argv[8];
    int rc;

    str_initv(&mib, &prio, (Str *)NULL);
    str_addl(&mib, p->file_want);
    str_addl(&prio, file_prio());
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)MKSWAPFILE;
    argv[3] = (char *)"sh";
    argv[4] = (char *)swapfile_path();
    argv[5] = mib.p;
    argv[6] = prio.p;
    argv[7] = NULL;
    rc = osr_run_root(argv);
    str_freev(&mib, &prio, (Str *)NULL);
    return rc == 0;
}

/* add_fstab -- osr_ensure_line writes as OSR_USER; /etc/fstab needs root. */
static int add_fstab(void *ctx) {
    Str line;
    int ok;
    (void)ctx;
    str_init(&line);
    str_addzz(&line, swapfile_path(),
              " none swap defaults,pri=", (const char *)NULL);
    str_addl(&line, file_prio());
    str_addz(&line, " 0 0\n");
    ok = osr_append_root(fstab_path(), str_text(&line));
    str_free(&line);
    return ok;
}

/* fstab_has_swapfile -- `grep -q "^[[:space:]]*$OSR_SWAPFILE[[:space:]]"`. */
static int fstab_has_swapfile(void) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    size_t n = strlen(swapfile_path());
    int found = 0;

    buf = slurp(fstab_path(), &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        size_t i = 0;
        while (i < line.len && is_space(line.start[i])) i++;
        if (line.len - i > n && strncmp(line.start + i, swapfile_path(), n) == 0
            && is_space(line.start[i + n]))
            found = 1;
    }
    free(buf);
    return found;
}

/* container_guest -- is virt a container or WSL guest? Such a guest does
 * not own the memory it runs on: the host owns swap and zram. */
static int container_guest(const char *virt) {
    static const char *const guests[] = {
        "docker",         "podman", "lxc",    "lxc-libvirt",
        "systemd-nspawn", "wsl",    "openvz", NULL
    };
    size_t i;

    for (i = 0; guests[i] != NULL; i++)
        if (strcmp(virt, guests[i]) == 0) return 1;
    return 0;
}

/* zram_step -- run apply on p in a step titled desc, unless zram is active
 * and path already holds want. 0 when the step failed. */
static int zram_step(Plan *p, const char *path, const Str *want,
                     const Str *desc, int (*apply)(void *ctx)) {
    if (p->have_zram > 0 && same_text(path, str_text(want))) {
        osr_infof("zram already active at %ldM, skipping", p->zram_want);
        return 1;
    }
    return osr_step(str_text(desc), apply, p);
}

/* swap_zram -- zram as planned: torn down past the RAM threshold, else set
 * up through this init's setter. 0 when a step failed. */
static int swap_zram(Plan *p) {
    static const char *const zram_generator[] = { "zram-generator", NULL };
    static const char *const zramen[] = { "zramen", NULL };
    Str want, desc;
    int ok = 1;

    str_initv(&want, &desc, (Str *)NULL);
    if (p->zram_want == 0) {
        osr_infof(
            "swap: %ldM RAM is at/above the %ldM zram threshold - no zram "
            "(keeps suspend-to-disk clean)",
            p->ram, env_long("OSR_ZRAM_OFF_AT", 24576));
        if (p->have_zram > 0 || file_exists(zconf_path()))
            ok = osr_step("Disabling zram", disable_zram, NULL);
    } else if (strcmp(osr_mod_init(), "systemd") == 0) {
        ok = osr_pkg_install_step("Installing zram-generator", zram_generator);
        zram_conf(&want, p);
        str_addz(&desc, "Configuring zram (");
        str_addl(&desc, p->zram_want);
        str_addz(&desc, "M)");
        ok = zram_step(p, zconf_path(), &want, &desc, apply_zram) && ok;
    } else if (strcmp(osr_mod_init(), "runit") == 0) {
        ok = osr_pkg_install_step("Installing zramen", zramen);
        zramen_conf(&want, p);
        str_addz(&desc, "Configuring zram via zramen (");
        str_addl(&desc, p->zram_want);
        str_addz(&desc, "M, ");
        str_addl(&desc, p->zram_pct);
        str_addz(&desc, "% of RAM)");
        ok = zram_step(p, zramen_path(), &want, &desc, apply_zramen) && ok;
    } else {
        osr_warnf(
            "swap: no zram setter for init=%s (systemd uses zram-generator, "
            "runit uses zramen) - skipping zram",
            *osr_mod_init() != '\0' ? osr_mod_init() : "unknown");
    }
    str_freev(&want, &desc, (Str *)NULL);
    return ok;
}

/* swap_disk -- create the planned swapfile unless one of that size is active,
 * and list it in fstab once. 0 when a step failed. */
static int swap_disk(Plan *p) {
    Str desc;
    int ok;

    if (p->file_want == 0) {
        osr_infof(
            "swap: %ldM of swap partition covers the %ldM target, no swapfile needed",
            p->have_part, p->disk_want);
        return 1;
    }
    if (p->have_file == p->file_want) {
        osr_infof("swap: %s already %ldM, skipping", swapfile_path(),
                  p->file_want);
        return 1;
    }

    str_init(&desc);
    str_addzz(&desc, "Creating ", swapfile_path(), " (", (const char *)NULL);
    str_addl(&desc, p->file_want);
    str_addz(&desc, "M)");
    ok = osr_step(str_text(&desc), make_file, p);
    if (fstab_has_swapfile()) {
        osr_infof("swap: %s already in %s", swapfile_path(), fstab_path());
    } else {
        str_setz(&desc, "Adding ", swapfile_path(), " to ", fstab_path(),
                 (const char *)NULL);
        ok = osr_step(str_text(&desc), add_fstab, NULL) && ok;
    }
    str_free(&desc);
    return ok;
}

/* swap_sysctl -- write the swappiness drop-in unless it already says the
 * same. 0 when the step failed. */
static int swap_sysctl(Plan *p) {
    Str want, desc;
    int ok = 1;

    str_initv(&want, &desc, (Str *)NULL);
    sysctl_conf(&want, p);
    if (same_text(sysctl_path(), str_text(&want))) {
        osr_infof("swap: vm.swappiness already %ld, skipping", p->swappiness);
    } else {
        str_addz(&desc, "Setting vm.swappiness=");
        str_addl(&desc, p->swappiness);
        ok = osr_step(str_text(&desc), apply_sysctl, p);
    }
    str_freev(&want, &desc, (Str *)NULL);
    return ok;
}

/* report_hibernation -- say whether the disk swap can hold a hibernation
 * image (zram cannot). */
static void report_hibernation(const Plan *p) {
    long disk_total = (p->file_want > 0) ? p->have_part + p->file_want
                                         : p->have_part + p->have_file;

    if (disk_total >= p->ram)
        osr_infof("swap: %ldM of disk swap >= RAM - hibernation fits (add "
                  "resume=<swap dev> [+ resume_offset= for a swapfile] to the "
                  "kernel cmdline to actually use it)",
                  disk_total);
    else
        osr_infof(
            "swap: %ldM of disk swap < %ldM RAM - suspend-to-RAM only, no hibernation",
            disk_total, p->ram);
}

int osrm_swap(void) {
    const char *virt = env_str("OSR_VIRT", "none");
    Plan p;
    int ok;

    if (container_guest(virt)) {
        osr_infof("swap: %s guest - the host owns swap/zram, skipping", virt);
        return 1;
    }

    swap_plan(&p);
    osr_infof("swap: ram=%ldM | zram want=%ldM have=%ldM | disk want=%ldM "
              "have partition=%ldM file=%ldM free=%ldM -> swapfile %ldM",
              p.ram, p.zram_want, p.have_zram, p.disk_want, p.have_part,
              p.have_file, p.free, p.file_want);

    ok = swap_zram(&p);
    ok = swap_disk(&p) && ok;
    ok = swap_sysctl(&p) && ok;
    report_hibernation(&p);
    return ok;
}
