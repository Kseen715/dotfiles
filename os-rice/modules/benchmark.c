/* modules/benchmark.c -- everything `osr benchmark cpu` needs to produce a
 * number, including a power and temperature reading.
 *
 * The workload is the easy half. stress-ng is packaged everywhere and is the
 * only common stressor with a --verify mode, which is what the undervolt
 * stability ladder needs later (lib/undervolt.c builds on this module rather
 * than repeating it).
 *
 * The sensors are the hard half, and what is usually missing is a driver
 * rather than hardware: `intel_rapl_msr` registers the powercap tree RAPL is
 * read from, and k10temp/coretemp publish the package temperature. Where
 * nothing loaded them, /sys/class/powercap is empty. This module loads them
 * and keeps them loaded.
 *
 * Some machines have no readable sensor (a VM, a container, a board whose
 * super-I/O chip nothing supports); `osr benchmark sensors` says which.
 *
 * Everything here is best-effort: a missing sensor degrades the report to
 * throughput-only, which is useful on its own, and never fails the module.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <glob.h>
#include <stddef.h>
#include <unistd.h>

OSR_MODULE("benchmark", benchmark, OSR_POSIX, NOT_THEMABLE)

/* The modules-load.d drop-in persist_sensor_modules writes, verbatim. */
static const char *const MODULES_LOAD_CONF =
    "# Written by os-rice (modules/benchmark.c).\n"
    "# The powercap RAPL driver: without it /sys/class/powercap is empty\n"
    "# and osr benchmark cpu has no power source to read.\n"
    "intel_rapl_msr\n";

/* load_sensor_modules -- osr_step's thunk: modprobe the RAPL powercap driver
 * (it serves AMD Zen too, so whatever the vendor) and the vendor's
 * temperature driver (both of them for an unknown vendor). Usually
 * autoloaded, but not in a VM, a container or a trimmed kernel. A built-in
 * driver loads as a success, a missing one is a note. Returns 1. */
static int load_sensor_modules(void *ctx) {
    const char *vendor = env_str("OSR_CPU_VENDOR", "");
    const char *mods[6];
    char *argv[3];
    size_t i, n = 0;

    (void)ctx;
    /* intel_rapl_common is pulled in by intel_rapl_msr anyway; named for the
     * reader. */
    mods[n++] = "msr";
    mods[n++] = "intel_rapl_common";
    mods[n++] = "intel_rapl_msr";
    if (strstr(vendor, "AMD") != NULL || strstr(vendor, "amd") != NULL) {
        mods[n++] = "k10temp";
    } else if (strstr(vendor, "Intel") != NULL
               || strstr(vendor, "intel") != NULL) {
        mods[n++] = "coretemp";
    } else {
        mods[n++] = "k10temp";
        mods[n++] = "coretemp";
    }
    mods[n] = NULL;

    for (i = 0; mods[i] != NULL; i++) {
        argv[0] = (char *)"modprobe";
        argv[1] = (char *)mods[i];
        argv[2] = NULL;
        if (osr_run_root_quiet(argv) != 0)
            osr_infof("kernel module %s not available - not required", mods[i]);
    }
    return 1;
}

/* persist_sensor_modules -- osr_step's thunk: write the modules-load.d
 * drop-in (as root) so the drivers load at boot, where that directory exists
 * ($OSR_MODULES_LOAD_DIR for the unit test, §11). Without it the power reading
 * silently disappears after a reboot. Elsewhere the per-run modprobe is all
 * there is. 0 when the write failed. */
static int persist_sensor_modules(void *ctx) {
    const char *dir = env_str("OSR_MODULES_LOAD_DIR", "/etc/modules-load.d");
    Str path;
    int ok;

    (void)ctx;
    if (!dir_exists(dir)) return 1;
    str_init(&path);
    str_addzz(&path, dir, "/osr-benchmark.conf", (const char *)NULL);
    ok = osr_write_root(str_text(&path), MODULES_LOAD_CONF);
    str_free(&path);
    return ok;
}

/* have_hwmon -- is there anything at all under /sys/class/hwmon? */
static int have_hwmon(void) {
    glob_t g;
    int found = 0;
    if (glob("/sys/class/hwmon/hwmon*", 0, NULL, &g) == 0)
        found = g.gl_pathc > 0;
    globfree(&g);
    return found;
}

/* powercap_populated -- does /sys/class/powercap hold any entry? */
static int powercap_populated(void) {
    glob_t g;
    int found = 0;
    if (!dir_exists("/sys/class/powercap")) return 0;
    if (glob("/sys/class/powercap/*", 0, NULL, &g) == 0) found = g.gl_pathc > 0;
    globfree(&g);
    return found;
}

/* sensorless_guest -- is virt (OSR_VIRT) a guest that cannot reach the
 * host's sensors? */
static int sensorless_guest(const char *virt) {
    static const char *const guests[] = {
        "wsl", "docker", "podman", "lxc", "lxc-libvirt", "systemd-nspawn", NULL
    };
    size_t i;

    for (i = 0; guests[i] != NULL; i++)
        if (strcmp(virt, guests[i]) == 0) return 1;
    return 0;
}

/* report_rapl -- say whether `osr benchmark cpu` will read RAPL, the most
 * accurate power source, root-only on most kernels since the PLATYPUS side
 * channel (CVE-2020-8694). */
static void report_rapl(void) {
    if (!powercap_populated())
        osr_info(
            "no RAPL on this machine - the benchmark will fall back to hwmon or battery");
    else if (access("/sys/class/powercap/intel-rapl:0/energy_uj", R_OK) == 0)
        osr_info(
            "RAPL energy counter is readable - power measurement will work");
    else
        osr_info(
            "RAPL present but root-only - run osr benchmark cpu with sudo for power numbers");
}

/* install_cross_checks -- lm_sensors and the kernel power tools, as try
 * steps: both are conveniences, and a missing one is only noted. */
static void install_cross_checks(void) {
    static const char *const sensors[] = { "lm_sensors", NULL };
    static const char *const ktools[] = { "kernel-tools", NULL };

    if (!osr_pkg_install_step_try("Installing sensors cross-check", sensors))
        osr_warn(
            "lm_sensors not installed - the sensors(1) cross-check is unavailable");
    /* turbostat/perf: a package whose name varies, on several distros tied to
     * the running kernel. Nothing in osr calls them. */
    if (!osr_pkg_install_step_try("Installing kernel power tools", ktools))
        osr_info("kernel-tools not available here - not required");
}

/* sensors_detect -- osr_step's thunk: `sensors-detect --auto` as root. 1 when
 * it exited 0. */
static int sensors_detect(void *ctx) {
    char *argv[3];
    (void)ctx;
    argv[0] = (char *)"sensors-detect";
    argv[1] = (char *)"--auto";
    argv[2] = NULL;
    return osr_run_root(argv) == 0;
}

int osrm_benchmark(void) {
    static const char *const workload[] = { "stress-ng", NULL };
    const char *virt = env_str("OSR_VIRT", "none");
    int ok;

    ok = osr_pkg_install_step("Installing benchmark workload", workload);

    /* A guest with no passthrough has no sensor to find: said once, instead of
     * three steps failing in a row like breakage. */
    if (sensorless_guest(virt)) {
        osr_infof(
            "%s guest: power and temperature sensors are not reachable from in here",
            virt);
        osr_info(
            "throughput still measures normally - see: osr benchmark sensors");
    }

    install_cross_checks();

    ok =
        osr_step("Loading CPU sensor drivers", load_sensor_modules, NULL) && ok;
    if (!osr_step_try("Keeping them loaded across reboots",
                      persist_sensor_modules, NULL))
        osr_info(
            "could not write /etc/modules-load.d - the drivers load per run instead");

    /* sensors-detect turns a board's super-I/O chip into hwmon nodes, often
     * the only sensor on a desktop. --auto takes the safe defaults but still
     * probes unknown I/O ports, so it runs only when the tree is empty. */
    if (osr_have_cmd("sensors-detect") && !have_hwmon()) {
        if (!osr_step_try("Probing for board sensors (sensors-detect --auto)",
                          sensors_detect, NULL))
            osr_info(
                "sensors-detect found nothing - this board may have no readable sensors");
    }

    report_rapl();
    return ok;
}
