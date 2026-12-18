/* lib/detect.c -- detect the host once: `osr detect <what>`.
 *
 *   all                every fact, as shell assignments to eval
 *   ram                the RAM facets (the runner re-probes them after sudo)
 *   cpu|gpu|npu|virt   the individual probes, same shape
 *   gpu-chip <vendor>  the chip codename of the first <vendor> GPU
 *
 * Sets OSR_DISTRO/OSR_PKG/OSR_INIT plus the release, arch and config-path
 * facets the pkgmap qualifiers (§1) and the preconditions (§10) read, then
 * the hardware facets (§7): CPU, RAM, GPU/NPU vendor, virtualization.
 *
 * The two bodies share only the variable NAMES, which lib/pkgmap's
 * `name@facet` keys and a rice's `require:` lines read: a name must mean the
 * same on both. POSIX answers from /etc/os-release, /proc, /sys, lscpu,
 * lspci -mm, dmidecode (with a `sudo -n` retry) and systemd-detect-virt, each
 * silent and command-guarded; Windows from the registry and a few system
 * calls. The OSR_OS_RELEASE, OSR_MEMINFO, OSR_DRM, OSR_ACCEL, ... overrides
 * make it testable.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "common.h"
#include "cmds.h"
#include "module.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <ctype.h>
#include <glob.h>
#include <sys/utsname.h>
#endif

/* Facts -- everything detected, until it is published. */
typedef struct {
    Str distro, id_like, codename, version_id, version;
    Str arch, arch_deb, pkg, init, etc_default;
    Str cpu_vendor, cpu_model, cpu_arch;
    long cpu_cores, cpu_threads;
    Str ram_total, ram_type, ram_speed;
    long ram_sticks, ram_channels;
    Str gpu_vendor, gpu_model, gpu_devices;
    long gpu_count;
    Str npu_vendor;
    long npu_count;
    Str virt;
} Facts;

/* facts_init -- every fact empty or zero. */
static void facts_init(Facts *f) {
    str_initv(&f->distro, &f->id_like, &f->codename, &f->version_id,
              &f->version, &f->arch, &f->arch_deb, &f->pkg, &f->init,
              &f->etc_default, &f->cpu_vendor, &f->cpu_model, &f->cpu_arch,
              (Str *)NULL);
    f->cpu_cores = 0;
    f->cpu_threads = 0;
    str_initv(&f->ram_total, &f->ram_type, &f->ram_speed, (Str *)NULL);
    f->ram_sticks = 0;
    f->ram_channels = 0;
    str_initv(&f->gpu_vendor, &f->gpu_model, &f->gpu_devices, (Str *)NULL);
    f->gpu_count = 0;
    str_init(&f->npu_vendor);
    f->npu_count = 0;
    str_init(&f->virt);
}

/* Sink -- where a detected fact goes: a shell assignment for a caller to eval,
 * or this process's environment. Both bodies publish through the emitters
 * below, so the set of names, the contract between the two, is written once:
 * a consumer must see every name whatever the answer, or "unset" and "no such
 * device" become the same thing. */
typedef void (*Sink)(void *ctx, const char *name, const char *value);

/* sh_sink -- a fact as NAME='value' appended to the Str at ctx. */
static void sh_sink(void *ctx, const char *name, const char *value) {
    sh_assign((Str *)ctx, name, value);
}

/* env_sink -- a fact set in this process's environment; ctx is unused. */
static void env_sink(void *ctx, const char *name, const char *value) {
    (void)ctx;
    osr_setenv(name, value);
}

/* emit_num -- put a number, in decimal. */
static void emit_num(Sink put, void *ctx, const char *name, long v) {
    Str s;
    str_init(&s);
    str_addl(&s, v);
    put(ctx, name, str_text(&s));
    str_free(&s);
}

/* emit_cpu -- the five OSR_CPU_* facts. */
static void emit_cpu(Sink put, void *ctx, const Facts *f) {
    put(ctx, "OSR_CPU_VENDOR", str_text(&f->cpu_vendor));
    put(ctx, "OSR_CPU_MODEL", str_text(&f->cpu_model));
    put(ctx, "OSR_CPU_ARCH", str_text(&f->cpu_arch));
    emit_num(put, ctx, "OSR_CPU_CORES", f->cpu_cores);
    emit_num(put, ctx, "OSR_CPU_THREADS", f->cpu_threads);
}

/* emit_ram -- the five OSR_RAM_* facts. */
static void emit_ram(Sink put, void *ctx, const Facts *f) {
    put(ctx, "OSR_RAM_TOTAL", str_text(&f->ram_total));
    put(ctx, "OSR_RAM_TYPE", str_text(&f->ram_type));
    put(ctx, "OSR_RAM_SPEED", str_text(&f->ram_speed));
    emit_num(put, ctx, "OSR_RAM_STICKS", f->ram_sticks);
    emit_num(put, ctx, "OSR_RAM_CHANNELS", f->ram_channels);
}

/* emit_gpu -- the four OSR_GPU_* facts. */
static void emit_gpu(Sink put, void *ctx, const Facts *f) {
    put(ctx, "OSR_GPU_VENDOR", str_text(&f->gpu_vendor));
    put(ctx, "OSR_GPU_MODEL", str_text(&f->gpu_model));
    emit_num(put, ctx, "OSR_GPU_COUNT", f->gpu_count);
    put(ctx, "OSR_GPU_DEVICES", str_text(&f->gpu_devices));
}

/* emit_npu -- the two OSR_NPU_* facts. */
static void emit_npu(Sink put, void *ctx, const Facts *f) {
    put(ctx, "OSR_NPU_VENDOR", str_text(&f->npu_vendor));
    emit_num(put, ctx, "OSR_NPU_COUNT", f->npu_count);
}

/* emit_release -- the ten os-release/arch facets; only `all` publishes them. */
static void emit_release(Sink put, void *ctx, const Facts *f) {
    put(ctx, "OSR_DISTRO", str_text(&f->distro));
    put(ctx, "OSR_PKG", str_text(&f->pkg));
    put(ctx, "OSR_INIT", str_text(&f->init));
    put(ctx, "OSR_CODENAME", str_text(&f->codename));
    put(ctx, "OSR_VERSION_ID", str_text(&f->version_id));
    put(ctx, "OSR_VERSION", str_text(&f->version));
    put(ctx, "OSR_ID_LIKE", str_text(&f->id_like));
    put(ctx, "OSR_ARCH", str_text(&f->arch));
    put(ctx, "OSR_ARCH_DEB", str_text(&f->arch_deb));
    put(ctx, "OSR_ETC_DEFAULT", str_text(&f->etc_default));
}

#ifndef _WIN32

/* --- little helpers ------------------------------------------------------ */

/* run_capture -- a command's stdout, stderr discarded (`lscpu 2>/dev/null`),
 * malloc'd for the caller to free; NULL when it cannot be started. */
static char *run_capture(const char *cmd) {
    Str line;
    FILE *fp;
    Str out;
    int c;

    str_init(&line);
    str_addzz(&line, cmd, " 2>/dev/null", (const char *)NULL);
    fp = popen(str_text(&line), "r");
    str_free(&line);
    if (fp == NULL) return NULL;
    str_init(&out);
    while ((c = fgetc(fp)) != EOF) str_addc(&out, (char)c);
    pclose(fp);
    str_addc(&out, '\0'); /* allocated even when the command printed nothing */
    return out.p;
}

/* trim_field -- a `key: value` field's value, blanks trimmed off both ends. */
static void trim_field(Str *out, const char *s) {
    const char *end;
    while (*s == ' ' || *s == '\t') s++;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
        end--;
    str_add(out, s, (size_t)(end - s));
}

/* field_after -- the value of the first "<label>" line of a `key: value`
 * listing (lscpu's output), trimmed, appended to out; 0 when there is none.
 * A NULL text has no lines. */
static int field_after(Str *out, const char *text, const char *label) {
    size_t len = text != NULL ? strlen(text) : 0;
    size_t pos = 0;
    Line line;
    size_t llen = strlen(label);

    while (next_line(text != NULL ? text : "", len, &pos, &line)) {
        if (line.len > llen && strncmp(line.start, label, llen) == 0) {
            Str value;
            str_init(&value);
            str_add(&value, line.start + llen, line.len - llen);
            trim_field(out, str_text(&value));
            str_free(&value);
            return 1;
        }
    }
    return 0;
}

/* uniq_add -- append item to a space-separated list unless it is already
 * there; 1 when it was appended. */
static int uniq_add(Str *list, const char *item) {
    const char *p = str_text(list);
    size_t ilen = strlen(item);
    while (*p != '\0') {
        const char *start = p;
        while (*p != '\0' && *p != ' ') p++;
        if ((size_t)(p - start) == ilen && strncmp(start, item, ilen) == 0)
            return 0;
        while (*p == ' ') p++;
    }
    if (list->len > 0) str_addc(list, ' ');
    str_addz(list, item);
    return 1;
}

/* contains -- is needle in hay? A NULL hay holds nothing. */
static int contains(const char *hay, const char *needle) {
    return hay != NULL && strstr(hay, needle) != NULL;
}

/* norm_gpu -- a vendor/model string to a canonical tag. */
static const char *norm_gpu(const char *text) {
    if (contains(text, "NVIDIA") || contains(text, "nVidia")
        || contains(text, "GeForce") || contains(text, "Quadro")
        || contains(text, "Tesla") || contains(text, "RTX")
        || contains(text, "GTX"))
        return "NVIDIA";
    if (contains(text, "AMD") || contains(text, "ATI")
        || contains(text, "Radeon"))
        return "AMD";
    if (contains(text, "Intel") || contains(text, "HD Graphics")
        || contains(text, "Iris") || contains(text, "Arc"))
        return "Intel";
    if (contains(text, "VMware") || contains(text, "VMWARE")) return "VMware";
    if (contains(text, "VirtualBox") || contains(text, "VBOX"))
        return "VirtualBox";
    if (contains(text, "QEMU") || contains(text, "virtio")
        || contains(text, "Red Hat") || contains(text, "QXL"))
        return "QEMU";
    if (contains(text, "Microsoft") || contains(text, "Hyper-V"))
        return "Microsoft";
    if (contains(text, "Cirrus")) return "Cirrus";
    /* Device-tree compatible strings, for SoCs with no PCI GPU at all: the
     * Pi's "brcm,bcm2711-vc5", a Mali "arm,mali-g52", "qcom,adreno". */
    if (contains(text, "brcm") || contains(text, "Broadcom")
        || contains(text, "vc4") || contains(text, "vc5")
        || contains(text, "v3d"))
        return "Broadcom";
    if (contains(text, "mali") || contains(text, "arm,")) return "ARM";
    if (contains(text, "qcom") || contains(text, "adreno")) return "Qualcomm";
    if (contains(text, "img,") || contains(text, "powervr"))
        return "Imagination";
    return "Unknown";
}

/* quoted_field -- field n of an lspci -mm line split on '"'. Fields are
 * numbered from 1, so the quoted strings land on the even ones (4 = vendor,
 * 6 = device). */
static void quoted_field(Str *out, const char *line, int n) {
    int f = 1;
    const char *start = line;
    const char *p;
    for (p = line;; p++) {
        if (*p == '"' || *p == '\0') {
            if (f == n) {
                str_add(out, start, (size_t)(p - start));
                return;
            }
            if (*p == '\0') return;
            f++;
            start = p + 1;
        }
    }
}

/* --- the facts ----------------------------------------------------------- */

/* os_release_value -- KEY's value as a shell sourcing /etc/os-release sees
 * it: quotes come off and a later assignment wins. */
static void os_release_value(Str *out, const char *key) {
    char *buf;
    size_t len;
    size_t pos = 0;
    Line line;
    size_t klen = strlen(key);

    buf = slurp(env_str("OSR_OS_RELEASE", "/etc/os-release"), &len);
    if (buf == NULL) return;
    while (next_line(buf, len, &pos, &line)) {
        const char *p = line.start;
        size_t remaining = line.len;
        if (remaining <= klen || strncmp(p, key, klen) != 0 || p[klen] != '=')
            continue;
        p += klen + 1;
        remaining -= klen + 1;
        str_reset(out);
        if (remaining >= 2 && (*p == '"' || *p == '\'')
            && p[remaining - 1] == *p) {
            str_add(out, p + 1, remaining - 2);
        } else {
            str_add(out, p, remaining);
        }
    }
    free(buf);
}

/* detect_release -- the os-release facets; all empty when the file cannot
 * be read. */
static void detect_release(Facts *f) {
    os_release_value(&f->distro, "ID");
    os_release_value(&f->id_like, "ID_LIKE");
    os_release_value(&f->codename, "VERSION_CODENAME");
    os_release_value(&f->version_id, "VERSION_ID");
    os_release_value(&f->version, "VERSION");
}

/* detect_arch -- uname's machine, and the Debian name for it. */
static void detect_arch(Facts *f) {
    struct utsname u;
    if (uname(&u) == 0) str_addz(&f->arch, u.machine);
    if (strcmp(str_text(&f->arch), "x86_64") == 0)
        str_addz(&f->arch_deb, "amd64");
    else if (strcmp(str_text(&f->arch), "aarch64") == 0)
        str_addz(&f->arch_deb, "arm64");
    else if (strcmp(str_text(&f->arch), "armv7l") == 0)
        str_addz(&f->arch_deb, "armhf");
    else
        str_addz(&f->arch_deb, str_text(&f->arch));
}

/* word_in_list -- is word one of the words in the distro id or ID_LIKE? */
static int word_in_list(const Facts *f, const char *word) {
    Str hay;
    int found;
    str_init(&hay);
    str_addzz(&hay, " ", str_text(&f->distro), " ", str_text(&f->id_like), " ",
              (const char *)NULL);
    {
        Str needle;
        str_init(&needle);
        str_addzz(&needle, " ", word, " ", (const char *)NULL);
        found = contains(str_text(&hay), str_text(&needle));
        str_free(&needle);
    }
    str_free(&hay);
    return found;
}

/* detect_pkg -- the package manager. The binary probe is authoritative (a
 * Debian derivative still has apt-get); the os-release words decide only when
 * none is installed. */
static void detect_pkg(Facts *f) {
    /* Termux before apt-get, which it also ships: its package names are its
     * own and it has no sudo. */
    if (osr_on_termux())
        str_addz(&f->pkg, "termux");
    else if (osr_path_lookup("apt-get", NULL))
        str_addz(&f->pkg, "apt");
    else if (osr_path_lookup("dnf", NULL))
        str_addz(&f->pkg, "dnf");
    else if (osr_path_lookup("pacman", NULL))
        str_addz(&f->pkg, "pacman");
    else if (osr_path_lookup("apk", NULL))
        str_addz(&f->pkg, "apk");
    else if (osr_path_lookup("xbps-install", NULL))
        str_addz(&f->pkg, "xbps");
    else if (osr_path_lookup("emerge", NULL))
        str_addz(&f->pkg, "portage");
    else if (word_in_list(f, "debian") || word_in_list(f, "ubuntu"))
        str_addz(&f->pkg, "apt");
    else if (word_in_list(f, "fedora") || word_in_list(f, "rhel"))
        str_addz(&f->pkg, "dnf");
    else if (word_in_list(f, "arch"))
        str_addz(&f->pkg, "pacman");
    else if (word_in_list(f, "alpine"))
        str_addz(&f->pkg, "apk");
    else if (word_in_list(f, "void"))
        str_addz(&f->pkg, "xbps");
    else if (word_in_list(f, "gentoo"))
        str_addz(&f->pkg, "portage");
}

/* detect_init -- the init system, by evidence rather than PID 1's name (a
 * container's PID 1 is a shell), and the config dir its family uses. */
static void detect_init(Facts *f) {
    if (osr_path_lookup("systemctl", NULL) && dir_exists("/run/systemd/system"))
        str_addz(&f->init, "systemd");
    else if (osr_path_lookup("rc-service", NULL))
        str_addz(&f->init, "openrc");
    else if (osr_path_lookup("sv", NULL) && dir_exists("/var/service"))
        str_addz(&f->init, "runit");
    else if (osr_path_lookup("systemctl", NULL))
        str_addz(&f->init, "systemd");
    else if (osr_path_lookup("rc-update", NULL))
        str_addz(&f->init, "openrc");
    else
        str_addz(&f->init, "sysvinit");

    /* The system config dir varies by distro FAMILY, not per package. */
    if (strcmp(str_text(&f->init), "openrc") == 0)
        str_addz(&f->etc_default, "/etc/conf.d");
    else if (dir_exists("/etc/sysconfig"))
        str_addz(&f->etc_default, "/etc/sysconfig");
    else
        str_addz(&f->etc_default, "/etc/default");
}

/* dt_soc -- the SoC name from the device tree's `compatible` list, "" on a
 * box without one (every PC). The list runs most-specific first
 * ("raspberrypi,4-model-b" then "brcm,bcm2711"), so the LAST entry is the
 * chip; its vendor prefix is dropped and the rest upper-cased: "BCM2711". */
static int dt_soc(Str *out) {
    char *buf;
    size_t len;
    const char *last;
    const char *chip;
    Str path;

    str_init(&path);
    str_addzz(&path, env_str("OSR_DEVICETREE", "/proc/device-tree"),
              "/compatible", (const char *)NULL);
    buf = slurp(str_text(&path), &len);
    str_free(&path);
    if (buf == NULL) return 0;
    /* NUL-separated, and usually NUL-terminated: step back off the trailer. */
    while (len > 0 && buf[len - 1] == '\0') len--;
    last = buf;
    {
        size_t i;
        for (i = 0; i + 1 < len; i++)
            if (buf[i] == '\0') last = buf + i + 1;
    }
    chip = strchr(last, ',');
    chip = (chip != NULL) ? chip + 1 : last;
    while (*chip != '\0') {
        str_addc(out, (char)toupper((unsigned char)*chip));
        chip++;
    }
    free(buf);
    return out->len > 0;
}

/* arm_core_name -- the marketing name for a "CPU part" id as /proc/cpuinfo
 * prints it, for ARM's own implementer (0x41). Other implementers (Apple,
 * Qualcomm's own cores) get no table: an unnamed part turns the whole
 * heterogeneous report off rather than printing a raw hex id at somebody. */
static const char *arm_core_name(const char *part) {
    static const char *table[] = {
        "0xd03", "Cortex-A53",  "0xd04", "Cortex-A35",  "0xd05", "Cortex-A55",
        "0xd07", "Cortex-A57",  "0xd08", "Cortex-A72",  "0xd09", "Cortex-A73",
        "0xd0a", "Cortex-A75",  "0xd0b", "Cortex-A76",  "0xd0c", "Neoverse-N1",
        "0xd0d", "Cortex-A77",  "0xd40", "Neoverse-V1", "0xd41", "Cortex-A78",
        "0xd44", "Cortex-X1",   "0xd46", "Cortex-A510", "0xd47", "Cortex-A710",
        "0xd48", "Cortex-X2",   "0xd49", "Neoverse-N2", "0xd4d", "Cortex-A715",
        "0xd4e", "Cortex-X3",   "0xd4f", "Neoverse-V2", "0xd80", "Cortex-A520",
        "0xd81", "Cortex-A720", "0xd82", "Cortex-X4",   NULL,    NULL
    };
    int i;
    for (i = 0; table[i] != NULL; i += 2)
        if (strcmp(table[i], part) == 0) return table[i + 1];
    return NULL;
}

/* cpuinfo_field -- the value of `key` on one /proc/cpuinfo line, lower-cased
 * ("CPU part\t: 0xD08" -> "0xd08"), or 0 when the line is a different key. */
static int cpuinfo_field(Str *out, const char *line, const char *key) {
    const char *p = line;
    size_t klen = strlen(key);

    if (strncmp(p, key, klen) != 0) return 0;
    p += klen;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    str_reset(out);
    while (*p != '\0' && *p != ' ' && *p != '\t')
        str_addc(out, (char)tolower((unsigned char)*p++));
    return out->len > 0;
}

/* str_add_ghz -- kHz as the two-decimal GHz everybody quotes: 1800000 ->
 * "1.80GHz". Integer math (no float in this unit), truncating, because a
 * clock rounded up reads as a spec the chip does not have. */
static void str_add_ghz(Str *s, long khz) {
    char buf[64];
    sprintf(buf, "%ld.%02ldGHz", khz / 1000000, (khz % 1000000) / 10000);
    str_addz(s, buf);
}

/* cpu_max_khz -- cpu<n>'s policy maximum, 0 when cpufreq is absent (a VM, a
 * kernel with no scaling driver). $OSR_SYSCPU points the tree elsewhere for
 * the tests. */
static long cpu_max_khz(long cpu) {
    Str path;
    char *buf;
    size_t len;
    long khz = 0;

    str_init(&path);
    str_addzz(&path, env_str("OSR_SYSCPU", "/sys/devices/system/cpu"), "/cpu",
              (const char *)NULL);
    str_addl(&path, cpu);
    str_addz(&path, "/cpufreq/cpuinfo_max_freq");
    buf = slurp(str_text(&path), &len);
    str_free(&path);
    if (buf != NULL) {
        khz = strtol(buf, NULL, 10);
        free(buf);
    }
    return khz;
}

/* CoreGroup -- one kind of core in a heterogeneous CPU: how many there are
 * and how fast that cluster is allowed to run. Both the ARM and the x86 probe
 * fill these; core_groups_render turns them into the one string a person
 * reads. */
typedef struct {
    const char *name;
    long count;
    long khz;
} CoreGroup;

#define CORE_GROUPS_MAX 8

/* core_groups_render -- "4x Cortex-A55 @ 1.80GHz + 4x Cortex-A76 @ 2.40GHz",
 * appended to out. */
static void core_groups_render(Str *out, const CoreGroup *g, int n) {
    int i;
    for (i = 0; i < n; i++) {
        if (i > 0) str_addz(out, " + ");
        str_addl(out, g[i].count);
        str_addzz(out, "x ", g[i].name, (const char *)NULL);
        /* Per cluster: the halves of a hybrid CPU do not run at one speed,
         * and lscpu's one "CPU max MHz" is the fast cluster's. */
        if (g[i].khz > 0) {
            str_addz(out, " @ ");
            str_add_ghz(out, g[i].khz);
        }
    }
}

/* group_add -- fold one CPU into the group for `name`, tracking that
 * cluster's highest cpufreq maximum. Returns 0 when there are more kinds of
 * core than anything real ships, which turns the whole report off. */
static int group_add(CoreGroup *g, int *n, const char *name, long cpu) {
    long one;
    int i;

    for (i = 0; i < *n; i++)
        if (strcmp(g[i].name, name) == 0) break;
    if (i == *n) {
        if (*n == CORE_GROUPS_MAX) return 0;
        g[i].name = name;
        g[i].count = 0;
        g[i].khz = 0;
        (*n)++;
    }
    g[i].count++;
    /* Every CPU in a cluster shares one policy, so any member's maximum is the
     * cluster's; take the highest seen in case a board pins one. */
    one = cpu >= 0 ? cpu_max_khz(cpu) : 0;
    if (one > g[i].khz) g[i].khz = one;
    return 1;
}

/* arm_core_groups -- big.LITTLE, from the per-processor "CPU part" lines of
 * /proc/cpuinfo: lscpu names one model for a mixed chip (an RK3588's four
 * A55s and four A76s read "Cortex-A55"). The number of kinds of core, 0 when
 * this is not an ARM chip whose every part arm_core_name knows. */
static int arm_core_groups(CoreGroup *g) {
    char *info;
    size_t len, pos = 0;
    Line line;
    long cpu = -1;
    int n = 0;
    int arm = 1;
    Str l, val;

    info = slurp(env_str("OSR_CPUINFO", "/proc/cpuinfo"), &len);
    if (info == NULL) return 0;
    str_initv(&l, &val, (Str *)NULL);
    while (arm && next_line(info, len, &pos, &line)) {
        const char *name;
        str_reset(&l);
        str_add(&l, line.start, line.len);
        /* "processor : 2" opens each block; the part lines below it are that
         * CPU's, and its number is what indexes the cpufreq tree. */
        if (cpuinfo_field(&val, str_text(&l), "processor")) {
            cpu = strtol(str_text(&val), NULL, 10);
            continue;
        }
        if (cpuinfo_field(&val, str_text(&l), "CPU implementer")) {
            if (strcmp(str_text(&val), "0x41") != 0) arm = 0;
            continue;
        }
        if (!cpuinfo_field(&val, str_text(&l), "CPU part")) continue;
        name = arm_core_name(str_text(&val));
        if (name == NULL) {
            arm = 0;
            break;
        }
        if (!group_add(g, &n, name, cpu)) {
            arm = 0;
            break;
        }
    }
    str_freev(&val, &l, (Str *)NULL);
    free(info);
    return arm ? n : 0;
}

/* cpu_has_l3 -- does this CPU see a level-3 cache? On Intel's tiled hybrids
 * (Meteor Lake and up) the LP E-cores sit on the SoC tile with no L3, while
 * the PMU lists them in cpu_atom with the other E-cores. Missing cache sysfs
 * (a VM) answers yes, so no core is mislabelled. */
static int cpu_has_l3(long cpu) {
    int i;
    int seen = 0;

    for (i = 0; i < 10; i++) {
        Str path;
        char *buf;
        size_t len;
        str_init(&path);
        str_addzz(&path, env_str("OSR_SYSCPU", "/sys/devices/system/cpu"),
                  "/cpu", (const char *)NULL);
        str_addl(&path, cpu);
        str_addz(&path, "/cache/index");
        str_addl(&path, (long)i);
        str_addz(&path, "/level");
        buf = slurp(str_text(&path), &len);
        str_free(&path);
        if (buf == NULL) continue;
        seen = 1;
        if (strtol(buf, NULL, 10) == 3) {
            free(buf);
            return 1;
        }
        free(buf);
    }
    return seen ? 0 : 1;
}

/* x86_group -- one PMU device's cpu list ("0-15,24-31" under
 * /sys/devices/cpu_core/cpus) folded in as one kind of core. An absent file
 * is the normal case: only a hybrid chip has these devices at all. */
static void x86_group(CoreGroup *g, int *n, const char *dev, const char *name) {
    Str path;
    char *buf;
    size_t len;
    const char *p;

    str_init(&path);
    str_addzz(&path, env_str("OSR_SYSDEV", "/sys/devices"), "/", dev, "/cpus",
              (const char *)NULL);
    buf = slurp(str_text(&path), &len);
    str_free(&path);
    if (buf == NULL) return;
    /* "0-15,24-31": comma-separated singles and inclusive ranges. */
    p = buf;
    while (*p != '\0') {
        long lo, hi, i;
        if (*p < '0' || *p > '9') {
            p++;
            continue;
        }
        lo = strtol(p, (char **)&p, 10);
        hi = lo;
        if (*p == '-') hi = strtol(p + 1, (char **)&p, 10);
        for (i = lo; i <= hi; i++) {
            /* The atom PMU covers both kinds of small core; the L3 is what
             * tells them apart. */
            const char *kind = name;
            if (strcmp(name, "E-core") == 0 && !cpu_has_l3(i))
                kind = "LP E-core";
            if (!group_add(g, n, kind, i)) break;
        }
    }
    free(buf);
}

/* x86_core_groups -- Intel's hybrid chips (12th gen and up). Their brand
 * string says nothing about the split and lscpu prints one model name, but
 * the kernel exposes the two PMUs separately: cpu_core is the P-cores,
 * cpu_atom the E-cores. Same shape as the ARM probe, different evidence. */
static int x86_core_groups(CoreGroup *g) {
    int n = 0;
    x86_group(g, &n, "cpu_core", "P-core");
    x86_group(g, &n, "cpu_atom", "E-core");
    return n;
}

/* cpu_core_types -- the heterogeneous-CPU report, from whichever probe this
 * architecture answers. On ARM the core names ARE the model lscpu printed, so
 * the mix replaces it ("4x Cortex-A55 @ 1.80GHz + 4x Cortex-A76 @ 2.40GHz");
 * on x86 the brand string is the model and the mix is extra, so it is
 * appended. A homogeneous CPU (one group, or no probe) is left alone. */
static void cpu_core_types(Facts *f) {
    CoreGroup g[CORE_GROUPS_MAX];
    int n;

    n = arm_core_groups(g);
    if (n > 1) {
        str_reset(&f->cpu_model);
        core_groups_render(&f->cpu_model, g, n);
        return;
    }
    n = x86_core_groups(g);
    if (n > 1) {
        if (f->cpu_model.len > 0) str_addc(&f->cpu_model, ' ');
        core_groups_render(&f->cpu_model, g, n);
    }
}

/* cpu_soc_name -- the device tree's SoC in front of the model: on ARM lscpu's
 * "Model name" is the core ("Cortex-A72"), so this makes it
 * "BCM2711 Cortex-A72". */
static void cpu_soc_name(Facts *f) {
    Str soc;
    str_init(&soc);
    if (dt_soc(&soc)) {
        if (f->cpu_model.len > 0) {
            str_addc(&soc, ' ');
            str_addz(&soc, str_text(&f->cpu_model));
        }
        str_reset(&f->cpu_model);
        str_addz(&f->cpu_model, str_text(&soc));
    }
    str_free(&soc);
}

/* cpu_clock -- "CPU max MHz: 1800.0000" -> " @ 1.80GHz", appended only when
 * the model carries no clock: Intel and most AMD brand strings do, an ARM
 * core name never does. A heterogeneous chip gets its fastest cluster's. */
static void cpu_clock(Facts *f, const char *lscpu) {
    Str mhz;
    long v;

    if (contains(str_text(&f->cpu_model), "GHz")
        || contains(str_text(&f->cpu_model), "MHz"))
        return;
    str_init(&mhz);
    if (field_after(&mhz, lscpu, "CPU max MHz:") && mhz.len > 0) {
        v = strtol(str_text(&mhz), NULL, 10);
        if (v > 0) {
            str_addz(&f->cpu_model, " @ ");
            str_add_ghz(&f->cpu_model, v * 1000);
        }
    }
    str_free(&mhz);
}

/* cpu_lscpu -- vendor, model, arch and counts from lscpu's output (NULL
 * reads as none). */
static void cpu_lscpu(Facts *f, const char *cpu) {
    Str tmp;

    str_init(&tmp);
    field_after(&f->cpu_vendor, cpu, "Vendor ID:");
    /* Squeezed here, once: Intel pads its brand string inside the name. */
    if (field_after(&tmp, cpu, "Model name:")) {
        str_reset(&f->cpu_model);
        str_add_squeezed(&f->cpu_model, str_text(&tmp), tmp.len);
    }
    str_reset(&tmp);
    if (field_after(&tmp, cpu, "Architecture:") && tmp.len > 0) {
        str_reset(&f->cpu_arch);
        str_addz(&f->cpu_arch, str_text(&tmp));
    }
    /* `CPU(s)` counts threads; cores are sockets x cores per socket. */
    str_reset(&tmp);
    if (field_after(&tmp, cpu, "CPU(s):") && tmp.len > 0)
        f->cpu_threads = strtol(str_text(&tmp), NULL, 10);
    str_reset(&tmp);
    if (field_after(&tmp, cpu, "Core(s) per socket:") && tmp.len > 0) {
        long per = strtol(str_text(&tmp), NULL, 10);
        long sockets = 1;
        Str s;
        str_init(&s);
        if (field_after(&s, cpu, "Socket(s):") && s.len > 0)
            sockets = strtol(str_text(&s), NULL, 10);
        str_free(&s);
        f->cpu_cores = per * sockets;
    }
    str_free(&tmp);
}

/* detect_cpu -- the CPU facets: lscpu where there is one, the core mix, the
 * SoC and the clock. No topology reported means cores = threads. */
static void detect_cpu(Facts *f) {
    char *cpu = NULL;

    str_reset(&f->cpu_arch);
    str_addz(&f->cpu_arch, str_text(&f->arch));
    if (osr_path_lookup("lscpu", NULL)) {
        cpu = run_capture("lscpu");
        cpu_lscpu(f, cpu);
    }
    cpu_core_types(f);
    cpu_soc_name(f);
    cpu_clock(f, cpu);
    free(cpu);
    if (f->cpu_cores == 0) f->cpu_cores = f->cpu_threads;
}

/* dmi17 -- `<cmd_prefix> -t 17`'s type-17 DMI records, malloc'd, or NULL
 * when it printed none. An unprivileged dmidecode still prints its banner,
 * so a real record is demanded, or the sudo retry would never fire. */
static char *dmi17(const char *cmd_prefix) {
    Str cmd;
    char *out;
    str_init(&cmd);
    str_addzz(&cmd, cmd_prefix, " -t 17", (const char *)NULL);
    out = run_capture(str_text(&cmd));
    str_free(&cmd);
    if (out == NULL) return NULL;
    if (!contains(out, "Memory Device")) {
        free(out);
        return NULL;
    }
    return out;
}

/* ram_edac -- what the memory-controller driver knows, the only per-module
 * evidence without DMI: one mc* per controller (a channel), one dimm* per
 * populated rank, dimm_mem_type naming the technology ("LPDDR4"). A Pi has
 * the mc directory with nothing under it, which is what ram_soc is for. */
static void ram_edac(Facts *f) {
    const char *root = env_str("OSR_EDAC", "/sys/devices/system/edac/mc");
    Str p;
    glob_t g;
    size_t i;

    str_init(&p);
    str_addzz(&p, root, "/mc*/dimm*/dimm_mem_type", (const char *)NULL);
    if (glob(str_text(&p), 0, NULL, &g) == 0) {
        for (i = 0; i < g.gl_pathc; i++) {
            char *buf;
            size_t len;
            buf = slurp(g.gl_pathv[i], &len);
            if (buf == NULL) continue;
            buf[strcspn(buf, "\r\n")] = '\0';
            f->ram_sticks++;
            if (f->ram_type.len == 0 && buf[0] != '\0'
                && strncmp(buf, "Unknown", 7) != 0)
                str_addz(&f->ram_type, buf);
            free(buf);
        }
        globfree(&g);
    }
    str_free(&p);
    if (f->ram_sticks == 0) return;
    str_init(&p);
    str_addzz(&p, root, "/mc*", (const char *)NULL);
    if (glob(str_text(&p), 0, NULL, &g) == 0) {
        f->ram_channels = (long)g.gl_pathc;
        globfree(&g);
    }
    str_free(&p);
}

/* ram_soc -- type and rating of soldered memory, from the SoC's datasheet:
 * with no DMI, SPD or (on a Pi) EDAC, nothing on the box reports them. Only
 * empty facts are filled, and an unknown chip leaves them empty.
 * ponytail: a table, not a probe -- add a row when a board turns up. */
static void ram_soc(Facts *f) {
    static const char *table[] = { "BCM2835", "LPDDR2",    "400",     "BCM2836",
                                   "LPDDR2",  "400",       "BCM2837", "LPDDR2",
                                   "900",     "BCM2837B0", "LPDDR2",  "900",
                                   "BCM2711", "LPDDR4",    "3200",    "BCM2712",
                                   "LPDDR4X", "4267",      NULL,      NULL,
                                   NULL };
    Str soc;
    int i;

    str_init(&soc);
    if (dt_soc(&soc)) {
        for (i = 0; table[i] != NULL; i += 3) {
            if (strcmp(table[i], str_text(&soc)) != 0) continue;
            if (f->ram_type.len == 0) str_addz(&f->ram_type, table[i + 1]);
            if (f->ram_speed.len == 0) {
                str_addzz(&f->ram_speed, table[i + 2], "MT/s",
                          (const char *)NULL);
            }
            break;
        }
    }
    str_free(&soc);
}

/* ram_total -- MemTotal as "7.19GiB": two decimals, integer math only.
 * MemTotal is a bit under the installed size (firmware and kernel
 * reservations), and the fraction shows it. */
static void ram_total(Facts *f) {
    char *mi;
    size_t len;
    Str kb;

    mi = slurp(env_str("OSR_MEMINFO", "/proc/meminfo"), &len);
    if (mi == NULL) return;
    str_init(&kb);
    if (field_after(&kb, mi, "MemTotal:") && kb.len > 0) {
        long v = strtol(str_text(&kb), NULL, 10);
        char buf[64];
        sprintf(buf, "%ld.%02ldGiB", v / 1048576,
                (v % 1048576) * 100 / 1048576);
        str_addz(&f->ram_total, buf);
    }
    str_free(&kb);
    free(mi);
}

/* ram_dmi -- the type-17 records, retried through a cached sudo ticket
 * (`sudo -n` never prompts) when unprivileged; malloc'd, or NULL. */
static char *ram_dmi(void) {
    Str dmidec;
    char *dmi = NULL;

    str_init(&dmidec);
    if (osr_path_lookup("dmidecode", &dmidec)) {
        dmi = dmi17(str_text(&dmidec));
        /* The resolved path: sudo's secure_path could pick another one. */
        if (dmi == NULL && osr_path_lookup("sudo", NULL)) {
            Str via;
            str_init(&via);
            str_addzz(&via, "sudo -n ", str_text(&dmidec), (const char *)NULL);
            dmi = dmi17(str_text(&via));
            str_free(&via);
        }
    }
    str_free(&dmidec);
    return dmi;
}

/* dmi_speed -- the larger of best and every number after a "Speed:" on line
 * ("Speed: 3200 MT/s", "Configured Memory Speed: 2933 MT/s"). */
static long dmi_speed(const char *line, long best) {
    const char *p = line;
    while ((p = strstr(p, "Speed:")) != NULL) {
        const char *v = p + 6;
        while (*v == ' ' || *v == '\t') v++;
        if (*v >= '0' && *v <= '9') {
            long s = strtol(v, NULL, 10);
            if (s > best) best = s;
        }
        p += 6;
    }
    return best;
}

/* dmi_channel -- the character after "Channel" in a locator line
 * ("ChannelA-DIMM0", "Channel B") added to the channels list; 1 when it was
 * new. */
static int dmi_channel(Str *channels, const char *line) {
    const char *c = strstr(line, "Channel");
    char one[2];

    if (c == NULL) return 0;
    c += 7;
    if (*c == ' ') c++;
    if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z')
          || (*c >= '0' && *c <= '9')))
        return 0;
    one[0] = *c;
    one[1] = '\0';
    return uniq_add(channels, one);
}

/* ram_from_dmi -- sticks, type, speed and channels from type-17 records. A
 * slot counts once its Size shows a number ("No Module Installed" is an empty
 * slot), and the lines after it belong to that slot. Speed is the highest of
 * any populated slot. */
static void ram_from_dmi(Facts *f, const char *dmi) {
    /* Over 40 lines: one pass over the records, one branch per field. */
    size_t len = strlen(dmi);
    size_t pos = 0;
    Line line;
    int populated = 0;
    long speed = 0;
    Str l, key, channels;

    str_initv(&l, &key, &channels, (Str *)NULL);
    while (next_line(dmi, len, &pos, &line)) {
        const char *t;
        const char *rest;

        str_reset(&l);
        str_add(&l, line.start, line.len);
        t = str_text(&l);
        if (strncmp(t, "Memory Device", 13) == 0) populated = 0;
        str_reset(&key);
        rest = t;
        while (*rest == ' ' || *rest == '\t') rest++;
        while (*rest != '\0' && *rest != ' ' && *rest != '\t')
            str_addc(&key, *rest++);
        while (*rest == ' ' || *rest == '\t') rest++;

        if (strcmp(str_text(&key), "Size:") == 0) {
            populated = (*rest >= '0' && *rest <= '9');
            if (populated) f->ram_sticks++;
        } else if (populated && strcmp(str_text(&key), "Type:") == 0
                   && f->ram_type.len == 0
                   && ((*rest >= 'A' && *rest <= 'Z')
                       || (*rest >= 'a' && *rest <= 'z'))
                   && strncmp(rest, "Unknown", 7) != 0) {
            trim_field(&f->ram_type, rest);
        } else if (populated && contains(t, "Speed:")) {
            speed = dmi_speed(t, speed);
        } else if (populated && contains(t, "Locator:")) {
            f->ram_channels += dmi_channel(&channels, t);
        }
    }
    if (speed > 0) {
        str_addl(&f->ram_speed, speed);
        str_addz(&f->ram_speed, "MT/s");
    }
    str_freev(&l, &key, &channels, (Str *)NULL);
}

/* detect_ram -- the RAM facets: MemTotal, then DMI; without DMI, or a DMI
 * naming no module, the memory controller's view and then the SoC table,
 * each filling only what is still empty. */
static void detect_ram(Facts *f) {
    char *dmi;

    str_reset(&f->ram_total);
    str_reset(&f->ram_type);
    str_reset(&f->ram_speed);
    f->ram_sticks = 0;
    f->ram_channels = 0;

    ram_total(f);
    dmi = ram_dmi();
    if (dmi != NULL) {
        ram_from_dmi(f, dmi);
        free(dmi);
    }
    if (f->ram_sticks == 0) ram_edac(f);
    if (f->ram_type.len == 0 || f->ram_speed.len == 0) ram_soc(f);
}

/* each_vendor_id -- fn on the first line of each <dir>/<pattern> file, in
 * glob order. */
static void each_vendor_id(const char *dir, const char *pattern,
                           void (*fn)(const char *id, void *ctx), void *ctx) {
    Str p;
    glob_t g;
    size_t i;

    str_init(&p);
    str_addzz(&p, dir, "/", pattern, (const char *)NULL);
    if (glob(str_text(&p), GLOB_NOCHECK, NULL, &g) == 0) {
        for (i = 0; i < g.gl_pathc; i++) {
            char *buf;
            size_t len;
            if (!file_exists(g.gl_pathv[i])) continue;
            buf = slurp(g.gl_pathv[i], &len);
            if (buf == NULL) continue;
            buf[strcspn(buf, "\r\n")] = '\0';
            fn(buf, ctx);
            free(buf);
        }
        globfree(&g);
    }
    str_free(&p);
}

/* gpu_from_sysfs -- one GPU from a DRM card's PCI vendor id; an id not
 * listed here is skipped. */
static void gpu_from_sysfs(const char *id, void *ctx) {
    Facts *f = (Facts *)ctx;
    const char *n = NULL;
    if (strcmp(id, "0x10de") == 0)
        n = "NVIDIA";
    else if (strcmp(id, "0x1002") == 0)
        n = "AMD";
    else if (strcmp(id, "0x8086") == 0)
        n = "Intel";
    else if (strcmp(id, "0x15ad") == 0)
        n = "VMware";
    else if (strcmp(id, "0x1af4") == 0)
        n = "QEMU";
    else if (strcmp(id, "0x1414") == 0)
        n = "Microsoft";
    if (n == NULL) return;
    uniq_add(&f->gpu_vendor, n);
    /* sysfs knows the vendor id, never the codename -- empty chip, which every
     * family classifier reads as "unknown" -> current-gen driver. */
    if (f->gpu_devices.len > 0) str_addc(&f->gpu_devices, '\n');
    str_addzz(&f->gpu_devices, n, "|", (const char *)NULL);
    f->gpu_count++;
}

/* gpu_from_dt -- a DRM device with no PCI vendor id, named by its device-tree
 * `compatible` ("brcm,bcm2711-vc5"): an SoC GPU. Display and render cores are
 * separate DRM nodes of ONE such GPU (a Pi 4 shows both bcm2711-vc5 and
 * 2711-v3d), so count one and let the display node's name win over the render
 * core's. ponytail: one SoC GPU assumed; nothing ships two. */
static void gpu_from_dt(const char *compat, void *ctx) {
    Facts *f = (Facts *)ctx;
    const char *tag = norm_gpu(compat);
    const char *chip = strchr(compat, ',');

    if (strcmp(tag, "Unknown") == 0) return;
    chip = (chip != NULL) ? chip + 1 : compat;
    if (f->gpu_count > 0) {
        if (contains(chip, "v3d")
            || !contains(str_text(&f->gpu_devices), "v3d"))
            return;
        str_reset(&f->gpu_vendor);
        str_reset(&f->gpu_model);
        str_reset(&f->gpu_devices);
    }
    uniq_add(&f->gpu_vendor, tag);
    str_addzz(&f->gpu_model, tag, " ", chip, (const char *)NULL);
    str_addzz(&f->gpu_devices, tag, "|", chip, (const char *)NULL);
    f->gpu_count = 1;
}

/* npu_from_sysfs -- one NPU from an accel device's PCI vendor id. */
static void npu_from_sysfs(const char *id, void *ctx) {
    Facts *f = (Facts *)ctx;
    const char *n;
    if (strcmp(id, "0x8086") == 0)
        n = "Intel";
    else if (strcmp(id, "0x1022") == 0 || strcmp(id, "0x1002") == 0)
        n = "AMD";
    else if (strcmp(id, "0x10de") == 0)
        n = "NVIDIA";
    else
        n = "Unknown";
    uniq_add(&f->npu_vendor, n);
    f->npu_count++;
}

/* lspci_lines -- `lspci -mm`, malloc'd, or NULL without lspci. Callers pick
 * the class lines they want. */
static char *lspci_lines(void) {
    if (!osr_path_lookup("lspci", NULL)) return NULL;
    return run_capture("lspci -mm");
}

/* lspci_tag -- the norm_gpu tag of an lspci -mm line's vendor and device. */
static const char *lspci_tag(const char *line) {
    Str vendor, dev;
    const char *tag;

    str_initv(&vendor, &dev, (Str *)NULL);
    quoted_field(&vendor, line, 4);
    quoted_field(&dev, line, 6);
    str_addzz(&vendor, " ", str_text(&dev), (const char *)NULL);
    tag = norm_gpu(str_text(&vendor));
    str_freev(&vendor, &dev, (Str *)NULL);
    return tag;
}

/* gpu_from_lspci -- one GPU from its lspci -mm line: the vendor tag, the
 * marketing name into the model list, the codename into gpu_devices. */
static void gpu_from_lspci(Facts *f, const char *line) {
    const char *tag = lspci_tag(line);
    const char *lbr;
    const char *rbr;
    const char *sp;
    Str dev, model;

    str_initv(&dev, &model, (Str *)NULL);
    quoted_field(&dev, line, 6);
    uniq_add(&f->gpu_vendor, tag);

    /* lspci names a chip by codename with the marketing name bracketed
     * ("Kaby Lake-S GT2 [HD Graphics 630]"): the bracket is the part anyone
     * recognizes. No stutter: "Intel Arc A770", not "Intel Intel Arc". */
    lbr = strchr(str_text(&dev), '[');
    rbr = lbr != NULL ? strchr(lbr, ']') : NULL;
    if (lbr != NULL && rbr != NULL)
        str_add(&model, lbr + 1, (size_t)(rbr - lbr - 1));
    else
        str_addz(&model, str_text(&dev));
    if (f->gpu_model.len > 0) str_addz(&f->gpu_model, ", ");
    if (strncmp(str_text(&model), tag, strlen(tag)) != 0)
        str_addzz(&f->gpu_model, tag, " ", (const char *)NULL);
    str_addz(&f->gpu_model, str_text(&model));

    /* The codename precedes the bracket ("Navi 22 [Radeon RX 6700 XT]"). */
    sp = strstr(str_text(&dev), " [");
    if (f->gpu_devices.len > 0) str_addc(&f->gpu_devices, '\n');
    str_addzz(&f->gpu_devices, tag, "|", (const char *)NULL);
    str_add(&f->gpu_devices, str_text(&dev),
            sp != NULL ? (size_t)(sp - str_text(&dev)) : dev.len);
    f->gpu_count++;
    str_freev(&dev, &model, (Str *)NULL);
}

/* detect_gpu -- the GPU facets: lspci's display controllers, else the DRM
 * cards' PCI vendor ids, else their device-tree names. */
static void detect_gpu(Facts *f) {
    char *out;

    str_reset(&f->gpu_vendor);
    str_reset(&f->gpu_model);
    str_reset(&f->gpu_devices);
    f->gpu_count = 0;

    out = lspci_lines();
    if (out != NULL) {
        size_t len = strlen(out);
        size_t pos = 0;
        Line line;
        Str l;

        str_init(&l);
        while (next_line(out, len, &pos, &line)) {
            str_reset(&l);
            str_add(&l, line.start, line.len);
            if (contains(str_text(&l), "VGA compatible controller")
                || contains(str_text(&l), "3D controller"))
                gpu_from_lspci(f, str_text(&l));
        }
        str_free(&l);
        free(out);
    }

    if (f->gpu_vendor.len == 0) {
        each_vendor_id(env_str("OSR_DRM", "/sys/class/drm"),
                       "card*/device/vendor", gpu_from_sysfs, f);
    }
    if (f->gpu_vendor.len == 0) {
        each_vendor_id(env_str("OSR_DRM", "/sys/class/drm"),
                       "card*/device/of_node/compatible", gpu_from_dt, f);
    }
}

/* detect_npu -- the NPU facets: the accel class's PCI vendor ids, else
 * lspci's processing accelerators. */
static void detect_npu(Facts *f) {
    char *out;
    size_t len;
    size_t pos = 0;
    Line line;
    Str l;

    str_reset(&f->npu_vendor);
    f->npu_count = 0;
    each_vendor_id(env_str("OSR_ACCEL", "/sys/class/accel"),
                   "accel*/device/vendor", npu_from_sysfs, f);
    if (f->npu_vendor.len > 0) return;
    out = lspci_lines();
    if (out == NULL) return;
    len = strlen(out);
    str_init(&l);
    while (next_line(out, len, &pos, &line)) {
        str_reset(&l);
        str_add(&l, line.start, line.len);
        if (!contains(str_text(&l), "Processing accelerators")) continue;
        uniq_add(&f->npu_vendor, lspci_tag(str_text(&l)));
        f->npu_count++;
    }
    str_free(&l);
    free(out);
}

/* detect_virt -- systemd-detect-virt's answer, else a hypervisor lscpu names,
 * else "none". */
static void detect_virt(Facts *f) {
    static const char *const hv[] = { "VMware",     "vmware", "VirtualBox",
                                      "virtualbox", "KVM",    "kvm",
                                      "QEMU",       "qemu",   NULL };
    char *out;
    int i;

    str_reset(&f->virt);
    if (osr_path_lookup("systemd-detect-virt", NULL)) {
        out = run_capture("systemd-detect-virt");
        if (out != NULL) {
            trim_field(&f->virt, out);
            str_trim_trailing(&f->virt, '\n');
            free(out);
        }
    }
    if (f->virt.len == 0) str_addz(&f->virt, "none");
    if (strcmp(str_text(&f->virt), "none") != 0
        || !osr_path_lookup("lscpu", NULL))
        return;
    out = run_capture("lscpu");
    for (i = 0; out != NULL && hv[i] != NULL; i += 2) {
        if (contains(out, hv[i])) {
            str_setz(&f->virt, hv[i + 1], (const char *)NULL);
            break;
        }
    }
    free(out);
}

/* detect_all -- every probe, in the order `osr detect all` runs them, published
 * through `put`. Returns 0 when no package manager was found, the one case the
 * caller warns about. */
static int detect_all(Sink put, void *ctx, Facts *f) {
    detect_release(f);
    detect_arch(f);
    detect_pkg(f);
    detect_init(f);
    emit_release(put, ctx, f);
    detect_cpu(f);
    emit_cpu(put, ctx, f);
    detect_ram(f);
    emit_ram(put, ctx, f);
    detect_gpu(f);
    emit_gpu(put, ctx, f);
    detect_npu(f);
    emit_npu(put, ctx, f);
    detect_virt(f);
    put(ctx, "OSR_VIRT", str_text(&f->virt));
    return f->pkg.len != 0;
}

/* detect_what -- the probes `what` names ("all", "cpu", "ram", "gpu", "npu",
 * "virt") into f, published through put. -1 for an unknown what, 0 when
 * "all" found no package manager, else 1. */
static int detect_what(const char *what, Sink put, void *ctx, Facts *f) {
    if (strcmp(what, "all") == 0) return detect_all(put, ctx, f);
    if (strcmp(what, "cpu") == 0) {
        detect_arch(f);
        detect_cpu(f);
        emit_cpu(put, ctx, f);
    } else if (strcmp(what, "ram") == 0) {
        detect_ram(f);
        emit_ram(put, ctx, f);
    } else if (strcmp(what, "gpu") == 0) {
        detect_gpu(f);
        emit_gpu(put, ctx, f);
    } else if (strcmp(what, "npu") == 0) {
        detect_npu(f);
        emit_npu(put, ctx, f);
    } else if (strcmp(what, "virt") == 0) {
        detect_virt(f);
        put(ctx, "OSR_VIRT", str_text(&f->virt));
    } else {
        return -1;
    }
    return 1;
}

void osr_detect_export(const char *what) {
    Facts f;

    facts_init(&f);
    if (detect_what(what, env_sink, NULL, &f) == 0)
        osr_warnf("could not detect a package manager (OSR_DISTRO='%s')",
                  str_text(&f.distro));
}

int osr_gpu_chip(Str *out, const char *vendor) {
    const char *devices = env_str("OSR_GPU_DEVICES", "");
    size_t len = strlen(devices);
    size_t pos = 0;
    Line line;
    size_t vlen = strlen(vendor);
    int found = 0;

    while (!found && next_line(devices, len, &pos, &line)) {
        if (line.len >= vlen && strncmp(line.start, vendor, vlen) == 0
            && line.start[vlen] == '|') {
            str_add(out, line.start + vlen + 1, line.len - vlen - 1);
            found = 1;
        }
    }
    return found;
}

/* cmd_gpu_chip -- `osr detect gpu-chip <vendor>`: the codename and a newline,
 * or no output at all; exit 0 either way. */
static int cmd_gpu_chip(const char *vendor) {
    Str out;
    str_init(&out);
    if (osr_gpu_chip(&out, vendor)) str_addc(&out, '\n');
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* usage -- the subcommands on stderr; exit status 2. */
static int usage(void) {
    fputs("usage: osr detect <subcommand>\n\n", stderr);
    fputs("  all                every fact, as shell assignments\n", stderr);
    fputs("  cpu | ram | gpu | npu | virt   one probe's facts\n", stderr);
    fputs("  gpu-chip <vendor>  the chip codename of the first such GPU\n",
          stderr);
    return 2;
}

int osr_detect_main(int argc, char **argv) {
    Facts f;
    Str out;
    int rc;

    if (argc < 2) return usage();
    if (strcmp(argv[1], "gpu-chip") == 0 && argc == 3)
        return cmd_gpu_chip(argv[2]);

    facts_init(&f);
    str_init(&out);
    rc = detect_what(argv[1], sh_sink, &out, &f);
    if (rc < 0) {
        str_free(&out);
        return usage();
    }
    out_flush(&out);
    str_free(&out);
    if (rc == 0)
        osr_warnf("could not detect a package manager (OSR_DISTRO='%s')",
                  str_text(&f.distro));
    return 0;
}

#else /* _WIN32 */

/* --- the Windows body ------------------------------------------------------
 *
 * The same names (§1a, §10), from the registry and a few system calls:
 *
 *   OSR_DISTRO      windows
 *   OSR_VERSION_ID  the product major, 11 or 10       (~ a distro's version)
 *   OSR_CODENAME    DisplayVersion, e.g. 24H2         (~ trixie, noble)
 *   OSR_ARCH        x86_64 | arm64 | x86              (the same three names)
 *   OSR_PKG         windows: the map, lib/pkgmap/windows.map, as `apt` names
 *                   apt.map. Which of scoop/choco/winget serves a package is
 *                   a per-row decision, not a property of the machine.
 *   OSR_INIT        scm, the one service manager there is
 *
 * No GPU or NPU probe yet: "not detected" is honest where a wrong vendor is
 * not, and every consumer handles it, as a Linux box with no lspci gives it.
 * ------------------------------------------------------------------------ */

#define OSR_WINVER_KEY "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define OSR_CPU_KEY    "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"

#ifndef PROCESSOR_ARCHITECTURE_ARM64
#define PROCESSOR_ARCHITECTURE_ARM64 12
#endif

/* reg -- one HKLM REG_SZ value into out, empty when it is not there. */
static void reg(Str *out, const char *subkey, const char *value) {
    char buf[512];
    str_reset(out);
    if (osr_reg_read_str(HKEY_LOCAL_MACHINE, subkey, value, buf, sizeof(buf))) {
        str_addz(out, buf);
    }
}

/* detect_release -- the release facets, from the registry. */
static void detect_release(Facts *f) {
    Str tmp;

    str_init(&tmp);
    str_addz(&f->distro, "windows");
    str_addz(&f->pkg, "windows");
    str_addz(&f->init, "scm");

    /* DisplayVersion is the modern name (21H2 onward); ReleaseId is what
     * older builds wrote instead. Either one is the codename analogue. */
    reg(&tmp, OSR_WINVER_KEY, "DisplayVersion");
    if (tmp.len == 0) reg(&tmp, OSR_WINVER_KEY, "ReleaseId");
    str_add(&f->codename, str_text(&tmp), tmp.len);

    /* Windows 11 still reports major version 10, so the build number is the
     * only honest way to tell the two apart: 22000 is the threshold. */
    reg(&tmp, OSR_WINVER_KEY, "CurrentBuild");
    str_addz(&f->version_id,
             (tmp.len > 0 && atoi(str_text(&tmp)) >= 22000) ? "11" : "10");

    /* OSR_VERSION is os-release's VERSION on POSIX; here, the build. */
    str_add(&f->version, str_text(&tmp), tmp.len);

    str_free(&tmp);
}

/* detect_arch -- the machine's native architecture, in OSR_ARCH's names. */
static void detect_arch(Facts *f) {
    SYSTEM_INFO si;

    /* Not GetSystemInfo: under WOW64 it reports the EMULATED architecture,
     * and an arm64 machine would pick the x86_64 row. */
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: str_addz(&f->arch, "x86_64"); break;
    case PROCESSOR_ARCHITECTURE_ARM64: str_addz(&f->arch, "arm64"); break;
    case PROCESSOR_ARCHITECTURE_INTEL: str_addz(&f->arch, "x86"); break;
    default: break;
    }
}

/* detect_cpu -- model, vendor and thread count; cores stay 0. */
static void detect_cpu(Facts *f) {
    SYSTEM_INFO si;
    Str tmp;

    str_init(&tmp);
    /* Squeezed: Intel pads its brand string inside the name. */
    reg(&tmp, OSR_CPU_KEY, "ProcessorNameString");
    str_add_squeezed(&f->cpu_model, str_text(&tmp), tmp.len);
    reg(&tmp, OSR_CPU_KEY, "VendorIdentifier");
    str_add(&f->cpu_vendor, str_text(&tmp), tmp.len);
    str_add(&f->cpu_arch, str_text(&f->arch), f->arch.len);
    str_free(&tmp);

    /* dwNumberOfProcessors counts threads. Cores would need
     * GetLogicalProcessorInformation; 0 beats a guess a benchmark divides
     * by. */
    GetNativeSystemInfo(&si);
    f->cpu_threads = (long)si.dwNumberOfProcessors;
}

/* detect_ram -- the total, in whole GiB rounded ("16G"). Type, speed, sticks
 * and channels would come from SMBIOS, which nothing here reads yet. */
static void detect_ram(Facts *f) {
    MEMORYSTATUSEX mem;

    mem.dwLength = sizeof(mem);
    if (!GlobalMemoryStatusEx(&mem)) return;

    str_addl(&f->ram_total,
             (long)((mem.ullTotalPhys + (1024UL * 1024UL * 512UL))
                    / (1024UL * 1024UL * 1024UL)));
    str_addz(&f->ram_total, "G");
}

/* detect_virt -- is this a virtual machine? Left unanswered rather than
 * guessed: the reliable tells (hypervisor CPUID leaf, SMBIOS manufacturer)
 * are each a probe of their own, and "" is exactly what systemd-detect-virt
 * gives on a machine it cannot classify. */
static void detect_virt(Facts *f) { (void)f; }

/* detect_all -- every probe, published through the shared emitters, the
 * empty GPU and NPU names included. 0 when no package manager was set. */
static int detect_all(Sink put, void *ctx, Facts *f) {
    detect_release(f);
    detect_arch(f);
    emit_release(put, ctx, f);

    detect_cpu(f);
    emit_cpu(put, ctx, f);

    detect_ram(f);
    emit_ram(put, ctx, f);

    emit_gpu(put, ctx, f);
    emit_npu(put, ctx, f);

    detect_virt(f);
    put(ctx, "OSR_VIRT", str_text(&f->virt));
    return f->pkg.len != 0;
}

void osr_detect_export(const char *what) {
    Facts f;

    /* Nothing here is expensive or privileged, so there is no reason to probe
     * one facet at a time -- the POSIX branch splits them because its RAM
     * probe needs a sudo ticket the runner has not warmed yet. */
    (void)what;
    facts_init(&f);
    detect_all(env_sink, NULL, &f);
}

int osr_gpu_chip(Str *out, const char *vendor) {
    (void)out;
    (void)vendor;
    return 0;
}

/* usage -- the subcommands on stderr; exit status 2. */
static int usage(void) {
    fputs("usage: osr detect <what>\n\n", stderr);
    fputs("  all              every fact, as shell assignments to eval\n",
          stderr);
    fputs("  gpu-chip <v>     the chip codename of the first <v> GPU\n",
          stderr);
    return 2;
}

int osr_detect_main(int argc, char **argv) {
    Facts f;
    Str out;

    if (argc < 2) return usage();
    if (strcmp(argv[1], "gpu-chip") == 0 && argc == 3)
        return 1; /* never detected */
    if (strcmp(argv[1], "all") != 0) return usage();

    facts_init(&f);
    str_init(&out);
    detect_all(sh_sink, &out, &f);
    out_flush(&out);
    str_free(&out);
    return 0;
}

#endif /* _WIN32 */
