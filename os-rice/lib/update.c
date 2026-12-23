/* lib/update.c -- `osr update`: replace this binary with a newer one.
 *
 * Two routes, because an `osr` comes to exist in two ways:
 *
 *   osr update        the release route: the latest release's artifact for
 *                     this OS/arch/libc, put where the running binary is.
 *   osr update --src  the source route: fetch the sources and rebuild with
 *                     nob (nob.c), for a checkout or for anyone who would
 *                     rather compile than trust an artifact.
 *
 * A checkout refuses the release route: the `osr` launcher rebuilds from the
 * checkout on every invocation, so a downloaded binary would be replaced by
 * the next command and the update would look like it worked.
 *
 * The artifact name is derived, not looked up: .github/workflows/release.yml
 * names every asset osr-<tag>-<os>-<arch>[-<libc>], so a 404 says plainly
 * that there is no build for this box.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "common.h"
#include "cmds.h"
#include "fetch.h"
#include "git.h"
#include "module.h"

#include <unistd.h>

/* self_path -- append the file this process was loaded from; 0 when unknown.
 * /proc/self/exe survives a PATH lookup and the launcher's exec; $OSR_BIN,
 * which the launcher hands down, is the fallback, never a guess from argv[0].
 */
static int self_path(Str *out) {
    char buf[OSR_PATH_MAX];
    long n = (long)readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        str_addz(out, buf);
        return 1;
    }

    if (env_is_set("OSR_BIN")) {
        str_addz(out, env_str("OSR_BIN", ""));
        return 1;
    }
    return 0;
}

/* tree_root -- append the checkout this binary was built from, nothing when
 * it stands alone. Probed by nob.c, not lib/: a released binary clones a tree
 * with lib/ for its data files, which is not a tree to rebuild from. */
static void tree_root(Str *out) {
    Str probe;
    str_init(&probe);
    str_addzz(&probe, env_str("OSR_ROOT", ""), "/nob.c", (const char *)NULL);
    if (env_is_set("OSR_ROOT") && file_exists(str_text(&probe)))
        str_addz(out, env_str("OSR_ROOT", ""));
    str_free(&probe);
}

/* asset_arch -- $OSR_ARCH in the release's spelling; "" for an architecture
 * nothing is built for, a clearer error than a 404. */
static const char *asset_arch(void) {
    const char *a = env_str("OSR_ARCH", "");
    if (strcmp(a, "x86_64") == 0 || strcmp(a, "amd64") == 0) return "x86_64";
    if (strcmp(a, "aarch64") == 0 || strcmp(a, "arm64") == 0) return "aarch64";
    if (a[0] == 'i' && a[1] != '\0' && strcmp(a + 2, "86") == 0) return "x86";
    if (strcmp(a, "x86") == 0) return "x86";
    return "";
}

/* asset_libc -- "-musl" when musl's loader is here, else "-glibc". The loader,
 * not `ldd --version`, whose musl form exits nonzero. Wrong either way is
 * fatal: the glibc build will not start on musl, and the static musl build
 * on glibc sees only /etc/passwd, losing the LDAP/SSSD accounts §8 needs. */
static const char *asset_libc(void) {
    static const struct {
        const char *arch;
        const char *loader;
    } musl[] = { { "x86_64", "/lib/ld-musl-x86_64.so.1" },
                 { "aarch64", "/lib/ld-musl-aarch64.so.1" },
                 { "x86", "/lib/ld-musl-i386.so.1" } };
    const char *a = asset_arch();
    size_t i;
    for (i = 0; i < sizeof musl / sizeof musl[0]; i++) {
        if (strcmp(a, musl[i].arch) == 0 && file_exists(musl[i].loader))
            return "-musl";
    }
    return "-glibc";
}

/* asset_name -- append osr-<tag>-linux-<arch>-<libc>, the file release.yml
 * uploads; 0, with a warning, for an architecture nothing is built for. */
static int asset_name(Str *out, const char *tag) {
    const char *a = asset_arch();
    if (*a == '\0') {
        osr_warnf("update: no release is built for %s",
                  env_str("OSR_ARCH", "?"));
        return 0;
    }
    str_addzz(out, "osr-", tag, "-linux-", a, asset_libc(), (const char *)NULL);
    return 1;
}

/* put_binary -- install `from` as `to`, mode 0755, as root only when to's
 * directory is not writable, so a binary under $HOME never ends up root's.
 * `install`, not cp: it unlinks first, and a cp into a running binary fails
 * with ETXTBSY. 1 on success. */
static int put_binary(const char *from, const char *to) {
    char dir[OSR_PATH_MAX];
    char *argv[6];
    int root_needed;

    osr_dirname(to, dir, sizeof(dir));
    root_needed = access(dir, W_OK) != 0;

    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = (char *)from;
    argv[4] = (char *)to;
    argv[5] = NULL;
    return root_needed ? osr_run_step_root("Installing the new osr", argv)
                       : osr_run_step_user("Installing the new osr", argv);
}

/* update_from_release -- the release route onto self; 1 on success. Refuses,
 * with a warning naming --src, inside a checkout. */
static int update_from_release(const char *self) {
    Str tree, tag, asset, url, tmp;
    int ok = 0;

    str_initv(&tree, &tag, &asset, &url, &tmp, (Str *)NULL);
    tree_root(&tree);
    if (tree.len > 0) {
        osr_warnf("update: %s is built from the checkout at %s, and the "
                  "launcher rebuilds it on every run - a downloaded binary "
                  "would be replaced by the next command. Use `osr update "
                  "--src`.",
                  self, str_text(&tree));
        goto out;
    }

    if (!osr_github_latest(&tag, "Kseen715/dotfiles")) goto out;
    if (!asset_name(&asset, str_text(&tag))) goto out;
    str_addzz(&url, "https://github.com/Kseen715/dotfiles/releases/download/",
              str_text(&tag), "/", str_text(&asset), (const char *)NULL);

    /* To a temp file, then installed in one move: a half-fetched osr written
     * over the live binary would still be executable. */
    osr_infof("update: %s", str_text(&url));
    if (!osr_tmp_file(&tmp, "update", "")) goto out;
    if (!osr_fetch_download(str_text(&url), str_text(&tmp), 0)) {
        (void)unlink(str_text(&tmp));
        osr_warnf("update: could not download %s", str_text(&url));
        goto out;
    }
    ok = put_binary(str_text(&tmp), self);
    (void)unlink(str_text(&tmp));
    if (ok) osr_successf("osr updated to %s", str_text(&tag));

out:
    str_freev(&tree, &tag, &asset, &url, &tmp, (Str *)NULL);
    return ok;
}

/* fetch_sources -- append the up-to-date tree to build from; 0 on failure.
 * A checkout gets `git pull --ff-only`, which refuses rather than destroys
 * local work; only the clone os-rice owns gets osr_git_repo, which resets. */
static int fetch_sources(Str *root) {
    char dest[OSR_PATH_MAX];
    char *argv[6];
    int ok = 1;

    tree_root(root);
    if (root->len > 0) {
        char repo[OSR_PATH_MAX];
        osr_dirname(str_text(root), repo, sizeof(repo));
        argv[0] = (char *)"git";
        argv[1] = (char *)"-C";
        argv[2] = repo;
        argv[3] = (char *)"pull";
        argv[4] = (char *)"--ff-only";
        argv[5] = NULL;
        ok = osr_run_step_user("Updating the checkout", argv);
        if (!ok)
            osr_warnf("update: `git pull --ff-only` in %s did not run clean - "
                      "commit or stash what is there, this will not reset it",
                      repo);
        return ok;
    }

    if (!osr_dotfiles_dest(dest, sizeof(dest))) return 0;
    argv[0] = (char *)"--depth";
    argv[1] = (char *)"1";
    argv[2] = NULL;
    if (!osr_have_cmd("git")) {
        static const char *const git_pkg[] = { "git", NULL };
        (void)osr_pkg_install_step("Installing git", git_pkg);
    }
    osr_resolve_user(NULL);
    if (!osr_git_repo("os-rice dotfiles",
                      env_str("OSR_REPO_URL", OSR_DOTFILES_REPO_URL), dest,
                      argv))
        return 0;
    str_addzz(root, dest, "/os-rice", (const char *)NULL);
    return 1;
}

/* bootstrap_nob -- `cc -o build/nob nob.c` in root, the launcher's one-time
 * bootstrap, unless build/nob is there. 1 on success. */
static int bootstrap_nob(const char *root, char *nob, char *src) {
    char *argv[5];
    Str build;

    if (file_exists(nob)) return 1;
    str_init(&build);
    str_addzz(&build, root, "/build", (const char *)NULL);
    (void)osr_mkdir_p(str_text(&build));
    str_free(&build);
    argv[0] = (char *)env_str("CC", "cc");
    argv[1] = (char *)"-o";
    argv[2] = nob;
    argv[3] = src;
    argv[4] = NULL;
    return osr_run_step_user("Bootstrapping nob", argv);
}

/* build_tree -- build root with nob, setting out_bin to the binary it makes;
 * 1 on success. chdir, not `sh -c 'cd ...'`: nob reads its inputs from the
 * working directory, and a path through a shell is a quoting bug. */
static int build_tree(const char *root, Str *out_bin) {
    char cwd[OSR_PATH_MAX];
    char *argv[3];
    Str nob, src;
    int ok = 0;

    str_initv(&nob, &src, (Str *)NULL);
    str_addzz(&src, root, "/nob.c", (const char *)NULL);
    str_addzz(&nob, root, "/build/nob", (const char *)NULL);
    str_addzz(out_bin, root, "/build/osr", (const char *)NULL);

    if (getcwd(cwd, sizeof(cwd)) == NULL) goto out;
    if (chdir(root) != 0) {
        osr_warnf("update: cannot enter %s", root);
        goto out;
    }

    if (bootstrap_nob(root, nob.p, src.p)) {
        argv[0] = nob.p;
        argv[1] = (char *)"static";
        argv[2] = NULL;
        ok = osr_run_step_user("Building osr", argv);
    }

    if (chdir(cwd) != 0) osr_warnf("could not return to %s", cwd);
out:
    str_freev(&nob, &src, (Str *)NULL);
    return ok;
}

/* update_from_source -- the source route onto self; 1 on success. */
static int update_from_source(const char *self) {
    Str root, built;
    int ok = 0;

    str_initv(&root, &built, (Str *)NULL);
    if (!fetch_sources(&root)) goto out;
    if (!build_tree(str_text(&root), &built)) goto out;

    /* In a checkout the build already wrote self, and copying it onto itself
     * would be ETXTBSY at worst. */
    ok = 1;
    if (strcmp(str_text(&built), self) != 0)
        ok = put_binary(str_text(&built), self);
    if (ok) osr_successf("osr rebuilt from %s", str_text(&root));

out:
    str_freev(&root, &built, (Str *)NULL);
    return ok;
}

int osr_update_main(int argc, char **argv) {
    Str self;
    int src = 0, i, ok;

    /* argv[0] is the verb itself (osr.c dispatches argc-1/argv+1). */
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--src") == 0)
            src = 1;
        else {
            fprintf(stderr, "usage: osr update [--src]\n");
            return 2;
        }
    }

    str_init(&self);
    if (!self_path(&self)) {
        str_free(&self);
        osr_warn("update: cannot tell which file this process runs from");
        return 1;
    }

    /* OSR_ARCH, which the asset name is built from. */
    osr_detect_export("all");
    ok = src ? update_from_source(str_text(&self))
             : update_from_release(str_text(&self));
    str_free(&self);
    return ok ? 0 : 1;
}
