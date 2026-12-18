/* modules/mirrors.c -- rank the distro's package mirrors by speed. Run it as
 * `osr module mirrors`, or as a first line in a rice.list.
 *
 * Deliberately NOT in arch-hyprland-glass/rice.list: ranking probes every
 * mirror in the list and takes minutes, which is the wrong thing to do
 * implicitly at the top of every install. Opt in when a box actually has slow
 * mirrors.
 *
 * Rerun-safe (§2) by stamp file, not by re-ranking: the ranking is a snapshot
 * that ages, so redoing it is `OSR_MIRRORS_FORCE=1 osr module mirrors` (or
 * deleting the stamp), never a silent multi-minute step on a second run.
 *
 * Only pacman has a first-class ranker in-tree (rankmirrors, from
 * pacman-contrib) and only dnf has a built-in fastest-mirror selector.
 * apt/apk/xbps/portage rank via out-of-tree tooling or a CDN that already does
 * it, so they log and no-op rather than pretending (§9).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/fetch.h"

#include <stddef.h>
#include <stdio.h>
#include <unistd.h>

#define ALL_URL "https://archlinux.org/mirrorlist/all/"

/* pacman_dir -- /etc/pacman.d, or $OSR_PACMAN_DIR: the override a test aims
 * at a fixture (§5a). */
static const char *pacman_dir(void) {
    return env_str("OSR_PACMAN_DIR", "/etc/pacman.d");
}
/* dnf_conf -- /etc/dnf/dnf.conf, or $OSR_DNF_CONF for a test (§5a). */
static const char *dnf_conf(void) {
    return env_str("OSR_DNF_CONF", "/etc/dnf/dnf.conf");
}

/* pac_path -- <pacman dir>/<name>, into a caller-owned Str. */
static void pac_path(Str *out, const char *name) {
    str_setz(out, pacman_dir(), "/", name, (const char *)NULL);
}

/* tmp_path -- append <tmpdir>/<name>.<pid> to out. */
static void tmp_path(Str *out, const char *name) {
    str_addzz(out, osr_tmpdir(), "/", name, ".", (const char *)NULL);
    str_addl(out, osr_pid());
}

/* has_server_line -- 1 when a line of path starts with `Server`, leading
 * blanks allowed. */
static int has_server_line(const char *path) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        size_t i = 0;
        while (i < line.len && is_space(line.start[i])) i++;
        if (line.len - i >= 6 && strncmp(line.start + i, "Server", 6) == 0)
            found = 1;
    }
    free(buf);
    return found;
}

/* file_nonempty -- 1 when path exists and is not empty. */
static int file_nonempty(const char *path) {
    size_t len;
    char *buf = slurp(path, &len);
    if (buf == NULL) return 0;
    free(buf);
    return len > 0;
}

/* uncomment_servers -- path with its commented-out Server lines turned back
 * on: the published all-mirrors list ships every one of them commented. */
static void uncomment_servers(Str *out, const char *path) {
    char *buf;
    size_t len, pos = 0;
    Line line;

    buf = slurp(path, &len);
    if (buf == NULL) return;
    while (next_line(buf, len, &pos, &line)) {
        size_t i = 0;
        while (i < line.len && is_space(line.start[i])) i++;
        if (i < line.len && line.start[i] == '#') {
            size_t j = i + 1;
            while (j < line.len && is_space(line.start[j])) j++;
            if (line.len - j >= 6
                && strncmp(line.start + j, "Server", 6) == 0) {
                str_add(out, line.start + j, line.len - j);
                str_addc(out, '\n');
                continue;
            }
        }
        str_add(out, line.start, line.len);
        str_addc(out, '\n');
    }
    free(buf);
}

/* has_fastestmirror -- 1 when path sets fastestmirror (a `fastestmirror =`
 * line, leading blanks allowed). */
static int has_fastestmirror(const char *path) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        size_t i = 0;
        while (i < line.len && is_space(line.start[i])) i++;
        if (line.len - i < 14) continue;
        if (strncmp(line.start + i, "fastestmirror", 13) != 0) continue;
        i += 13;
        while (i < line.len && is_space(line.start[i])) i++;
        if (i < line.len && line.start[i] == '=') found = 1;
    }
    free(buf);
    return found;
}

/* rank_pacman -- rank from the pristine backup, never from an already truncated
 * mirrorlist (re-ranking a 16-entry list would just re-confirm whichever mirror
 * won the first time). Writes to a temp file and validates it before
 * installing, so a failed or empty rankmirrors can never leave the box with no
 * mirrors at all -- the worst case is the current list, untouched.
 *
 * Never fatal: a slow/unreachable mirror probe must not kill an install that
 * the existing mirrorlist can serve perfectly well. Success is signalled by the
 * stamp file, which the caller reads (this runs in a forked step, so a variable
 * could not carry the answer back - the filesystem can). */
static int rank_pacman(void *ctx) {
    Str out, ranked, backup, live, stamp;
    char *argv[5];
    FILE *f;

    (void)ctx;
    str_initv(&out, &ranked, &backup, &live, &stamp, (Str *)NULL);
    pac_path(&backup, "mirrorlist.backup");
    pac_path(&live, "mirrorlist");
    pac_path(&stamp, ".osr-mirrors-ranked");
    tmp_path(&out, "osr-mirrorlist");

    /* Captured and then written, because the FILE is what the validation
     * reads and what `cp` installs, and a failed run has to leave an empty one
     * rather than none. */
    argv[0] = (char *)"rankmirrors";
    argv[1] = (char *)"-n";
    argv[2] = (char *)env_str("OSR_MIRRORS_N", "16");
    argv[3] = backup.p;
    argv[4] = NULL;
    (void)osr_run_capture(argv, &ranked);
    f = fopen(str_text(&out), "wb");
    if (f != NULL) {
        if (ranked.len > 0) (void)fwrite(str_text(&ranked), 1, ranked.len, f);
        fclose(f);
    }
    str_free(&ranked);

    if (has_server_line(str_text(&out))) {
        char *touch[3];
        (void)osr_cp(str_text(&out), str_text(&live), 1);
        touch[0] = (char *)"touch";
        touch[1] = stamp.p;
        touch[2] = NULL;
        (void)osr_run_root(touch);
    }
    (void)unlink(str_text(&out));
    str_freev(&out, &backup, &live, &stamp, (Str *)NULL);
    return 1;
}

/* fetch_mirrorlist -- write live from the published all-mirrors list with its
 * Server lines uncommented. Dies when the list cannot be fetched: there is
 * no mirrorlist to fall back on. */
static void fetch_mirrorlist(const char *live) {
    Str tmp, body;

    osr_warn(
        "no /etc/pacman.d/mirrorlist - fetching the full Arch mirror list");
    str_initv(&tmp, &body, (Str *)NULL);
    tmp_path(&tmp, "osr-mirrorlist-all");
    if (!osr_fetch_download(ALL_URL, str_text(&tmp), 0)) {
        (void)unlink(str_text(&tmp));
        osr_die("could not fetch a mirrorlist and none exists - fix "
                "/etc/pacman.d/mirrorlist first");
    }
    (void)osr_mkdir_p_root(pacman_dir());
    uncomment_servers(&body, str_text(&tmp));
    (void)osr_write_root(live, str_text(&body));
    (void)unlink(str_text(&tmp));
    str_freev(&tmp, &body, (Str *)NULL);
}

/* mirrors_pacman -- rank the pacman mirrorlist once (the stamp file marks it
 * done; $OSR_MIRRORS_FORCE redoes it), from a pristine backup. 0 when a step
 * failed. */
static int mirrors_pacman(void) {
    static const char *const contrib[] = { "pacman-contrib", NULL };
    Str desc, live, backup, stamp;
    int ok;

    str_initv(&desc, &live, &backup, &stamp, (Str *)NULL);
    pac_path(&live, "mirrorlist");
    pac_path(&backup, "mirrorlist.backup");
    pac_path(&stamp, ".osr-mirrors-ranked");

    if (file_exists(str_text(&stamp)) && !env_is_set("OSR_MIRRORS_FORCE")) {
        str_freev(&desc, &live, &backup, &stamp, (Str *)NULL);
        osr_info(
            "mirrors already ranked - skipping (OSR_MIRRORS_FORCE=1 to redo)");
        return 1;
    }

    /* Before the package install: without mirrors pacman cannot install the
     * ranker either. */
    if (!file_nonempty(str_text(&live))) fetch_mirrorlist(str_text(&live));

    /* One pristine backup, kept forever: it is both the safety net and the
     * input every future ranking reads. */
    if (!file_exists(str_text(&backup))) {
        (void)osr_cp(str_text(&live), str_text(&backup), 1);
        osr_info("backed up mirrorlist to /etc/pacman.d/mirrorlist.backup");
    }

    ok = osr_pkg_install_step("Installing mirror-ranking tools", contrib);
    str_addzz(&desc, "Ranking the ", env_str("OSR_MIRRORS_N", "16"),
              " fastest mirrors", (const char *)NULL);
    ok = osr_step(str_text(&desc), rank_pacman, NULL) && ok;

    if (file_exists(str_text(&stamp)))
        osr_pkg_refresh(); /* the index now points at other mirrors */
    else
        osr_warn(
            "rankmirrors produced no usable list - keeping the existing mirrorlist");
    str_freev(&desc, &live, &backup, &stamp, (Str *)NULL);
    return ok;
}

int osrm_mirrors(void) {
    const char *mgr = osr_mod_pkg();

    if (strcmp(mgr, "pacman") == 0) return mirrors_pacman();

    if (strcmp(mgr, "dnf") != 0) {
        osr_infof("no in-tree mirror ranker for '%s' - skipping", mgr);
        return 1;
    }
    /* dnf ranks on its own; the config just has to ask it to, once (a value
     * the user set is left alone). */
    if (has_fastestmirror(dnf_conf())) {
        osr_info("dnf fastestmirror already configured - skipping");
    } else {
        osr_info("enabling dnf fastestmirror + parallel downloads");
        (void)osr_append_root(
            dnf_conf(), "fastestmirror=True\nmax_parallel_downloads=10\n");
    }
    return 1;
}
