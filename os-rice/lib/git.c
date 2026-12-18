/* lib/git.c -- git clone/update and the oh-my-zsh install; `osr git`. See
 * lib/git.h.
 *
 * Every git invocation runs as the riced account (osr_run_user*): the repos
 * live in its home, and a root-owned object inside one is the failure
 * osr_git_repo repairs first.
 *
 * C89, and portable: the one descriptor this file needs is osr_scratch_fd's,
 * so there is no <unistd.h> here (git.c is in core_srcs, and MSVC ships no
 * such header).
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <stdio.h>
#include <string.h>

#include "git.h"
#include "cmds.h"
#include "fetch.h"
#include "module.h"

#define OMZ_URL "https://github.com/ohmyzsh/ohmyzsh.git"
#define OMZ_INSTALL \
    "https://raw.githubusercontent.com/ohmyzsh/ohmyzsh/master/tools/install.sh"

/* argv_git -- `git -C <dir> <rest...>` into v, a caller-owned array of cap
 * slots; rest is NULL-terminated and cut to fit. A NULL dir omits the -C. */
static void argv_git(char *v[], size_t cap, const char *dir,
                     const char *const rest[]) {
    size_t n = 0;
    size_t i;
    v[n++] = (char *)"git";
    if (dir != NULL) {
        v[n++] = (char *)"-C";
        v[n++] = (char *)dir;
    }
    for (i = 0; rest[i] != NULL && n + 1 < cap; i++) v[n++] = (char *)rest[i];
    v[n] = NULL;
}

/* git_quiet -- `git -C <dir> <rest...>` as the riced account, output
 * discarded; returns its exit status. */
static int git_quiet(const char *dir, const char *const rest[]) {
    char *v[8];
    argv_git(v, sizeof v / sizeof v[0], dir, rest);
    return osr_run_user_quiet(v);
}

/* remote_matches -- 1 when the repo's origin names the same place as url,
 * allowing a ".git" on either side that the other lacks. */
static int remote_matches(const char *remote, const char *url) {
    size_t url_len = strlen(url);
    size_t rem_len = strlen(remote);

    if (strcmp(remote, url) == 0) return 1;
    if (rem_len == url_len + 4 && strncmp(remote, url, url_len) == 0
        && strcmp(remote + url_len, ".git") == 0)
        return 1;
    if (url_len > 4 && strcmp(url + url_len - 4, ".git") == 0
        && rem_len == url_len - 4 && strncmp(remote, url, rem_len) == 0)
        return 1;
    return 0;
}

/* repo_dirty -- 1 when the worktree or the index has changes. Any non-zero
 * exit, the 127 of a missing git included, counts as dirty. */
static int repo_dirty(const char *dir) {
    static const char *const worktree[] = { "diff", "--quiet", NULL };
    static const char *const cached[] = { "diff", "--cached", "--quiet", NULL };

    return git_quiet(dir, worktree) != 0 || git_quiet(dir, cached) != 0;
}

int osr_dotfiles_dest(char *out, unsigned long out_sz) {
    char share[OSR_PATH_MAX];
    const char *home;

    if (out_sz > 0) out[0] = '\0';
    if (env_is_set("OSR_DEST")) {
        osr_copy_bounded(out, (size_t)out_sz, env_str("OSR_DEST", ""));
        return out[0] != '\0';
    }
    home = osr_mod_home();
    if (*home == '\0'
        || !osr_path_join(share, sizeof(share), home, ".local/share"))
        osr_copy_bounded(share, sizeof(share), osr_tmpdir());
    return osr_path_join(out, (size_t)out_sz, share, "os-rice-dotfiles");
}

/* clone_into -- `git clone [clone_args...] <url> <dir>` as the riced account,
 * fatal on failure. */
static void clone_into(const char *name, const char *url, const char *dir,
                       char *const clone_args[]) {
    char *v[32];
    size_t n = 0;
    size_t i;
    int rc;

    v[n++] = (char *)"git";
    v[n++] = (char *)"clone";
    if (clone_args != NULL)
        for (i = 0; clone_args[i] != NULL && n + 3 < sizeof v / sizeof v[0];
             i++)
            v[n++] = clone_args[i];
    v[n++] = (char *)url;
    v[n++] = (char *)dir;
    v[n] = NULL;

    rc = osr_run_user(v);
    if (rc != 0) osr_die("failed to clone %s (exit %d)", name, rc);
}

/* pull_clone -- a dirty checkout reset and cleaned, then pulled fast-forward
 * only. Fatal when the pull fails. */
static void pull_clone(const char *name, const char *dir) {
    static const char *const reset[] = { "reset", "--hard", "HEAD", NULL };
    static const char *const clean[] = { "clean", "-fd", NULL };
    static const char *const pull[] = { "pull", "--ff-only", NULL };
    char *v[8];
    int rc;

    if (repo_dirty(dir)) {
        osr_infof("%s has local changes - resetting to clean state", name);
        (void)git_quiet(dir, reset);
        (void)git_quiet(dir, clean);
    }
    argv_git(v, sizeof v / sizeof v[0], dir, pull);
    rc = osr_run_user(v);
    if (rc != 0) osr_die("failed to update %s (exit %d)", name, rc);
}

int osr_git_repo(const char *name, const char *url, const char *dir,
                 char *const clone_args[]) {
    static const char *const get_url[] = { "remote", "get-url", "origin",
                                           NULL };
    Str git_dir, remote;
    char *v[8];
    int have_git_dir;

    if (osr_theme_only()) return osr_theme_only_skip("git_repo");

    if (dir_exists(dir)) (void)osr_chown_r(NULL, dir);
    str_init(&git_dir);
    str_addzz(&git_dir, dir, "/.git", (const char *)NULL);
    have_git_dir = dir_exists(str_text(&git_dir));
    str_free(&git_dir);
    if (!have_git_dir) {
        clone_into(name, url, dir, clone_args);
        return 1;
    }

    /* A failure is simply an empty remote. */
    str_init(&remote);
    argv_git(v, sizeof v / sizeof v[0], dir, get_url);
    if (!osr_run_user_capture(v, &remote)) str_reset(&remote);
    str_trim_trailing(&remote, '\n');

    if (remote_matches(str_text(&remote), url)) {
        pull_clone(name, dir);
    } else {
        osr_infof("%s points at a different remote - recloning", name);
        v[0] = (char *)"rm";
        v[1] = (char *)"-rf";
        v[2] = (char *)dir;
        v[3] = NULL;
        (void)osr_run(v);
        clone_into(name, url, dir, clone_args);
    }
    str_free(&remote);
    return 1;
}

int osr_zsh_plugin(const char *name, const char *url) {
    Str dir;
    char *args[3];
    int ok;

    if (osr_theme_only()) return osr_theme_only_skip("zsh_plugin");

    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/.oh-my-zsh/custom/plugins/", name,
              (const char *)NULL);

    args[0] = (char *)"--depth";
    args[1] = (char *)"1";
    args[2] = NULL;

    ok = osr_git_repo(name, url, str_text(&dir), args);
    str_free(&dir);
    return ok;
}

/* omz_path -- out set to "$OSR_HOME/.oh-my-zsh<suffix>". */
static void omz_path(Str *out, const char *suffix) {
    str_setz(out, osr_mod_home(), "/.oh-my-zsh", suffix, (const char *)NULL);
}

/* user_mv -- `mv <src> <dst>` as the riced account; 1 when it exited 0. */
static int user_mv(const char *src, const char *dst) {
    char *v[4];
    v[0] = (char *)"mv";
    v[1] = (char *)src;
    v[2] = (char *)dst;
    v[3] = NULL;
    return osr_run_user(v) == 0;
}

/* patch_installer -- upstream's install.sh with its interactive bits removed,
 * appended to out line by line: every "env zsh -l" disappears, then the first
 * "chsh -s " on a line becomes "true", taking the rest of the line with it. */
static void patch_installer(Str *out, const char *script, size_t len) {
    size_t pos = 0;
    Line line;

    while (next_line(script, len, &pos, &line)) {
        Str work;
        const char *chsh;
        size_t i;

        str_init(&work);
        for (i = 0; i < line.len; i++) {
            if (line.len - i >= 10
                && memcmp(line.start + i, "env zsh -l", 10) == 0) {
                i += 9;
                continue;
            }
            str_addc(&work, line.start[i]);
        }

        chsh = strstr(str_text(&work), "chsh -s ");
        if (chsh != NULL) {
            str_add(out, str_text(&work), (size_t)(chsh - str_text(&work)));
            str_addz(out, "true");
        } else {
            str_addz(out, str_text(&work));
        }
        str_addc(out, '\n');
        str_free(&work);
    }
}

/* omz_repair_stub -- core is ~/.oh-my-zsh holding no oh-my-zsh.sh. Upstream's
 * installer refuses an existing $ZSH, so clone beside it, carry custom/ (the
 * plugins osr_zsh_plugin put there) across, then swap. Fatal on a failed
 * clone, which leaves the old directory intact. */
static void omz_repair_stub(const char *core) {
    Str fresh, custom, fresh_custom;
    char *v[7];
    int rc;

    str_initv(&fresh, &custom, &fresh_custom, (Str *)NULL);
    omz_path(&fresh, ".osr-new");
    (void)osr_rm_rf_user(str_text(&fresh));

    v[0] = (char *)"git";
    v[1] = (char *)"clone";
    v[2] = (char *)"--depth";
    v[3] = (char *)"1";
    v[4] = (char *)OMZ_URL;
    v[5] = (char *)str_text(&fresh);
    v[6] = NULL;
    rc = osr_run_user(v);
    if (rc != 0) osr_die("failed to clone oh-my-zsh (exit %d)", rc);

    omz_path(&custom, "/custom");
    if (dir_exists(str_text(&custom))) {
        str_addzz(&fresh_custom, str_text(&fresh), "/custom",
                  (const char *)NULL);
        (void)osr_rm_rf_user(str_text(&fresh_custom));
        (void)user_mv(str_text(&custom), str_text(&fresh_custom));
    }
    (void)osr_rm_rf_user(core);
    (void)user_mv(str_text(&fresh), core);
    str_freev(&fresh, &custom, &fresh_custom, (Str *)NULL);
}

/* omz_run_installer -- upstream's installer, patched, run unattended as the
 * riced account. Fatal when it fails. */
static void omz_run_installer(void) {
    Str script, patched;
    char *v[7];
    int fd, rc;

    str_initv(&script, &patched, (Str *)NULL);
    if (!osr_fetch_buffer(&script, OMZ_INSTALL))
        osr_die("failed to download the oh-my-zsh installer");
    patch_installer(&patched, str_text(&script), script.len);
    str_trim_trailing(&patched, '\n');

    /* A scratch file, not a pipe: the reader is a child this process waits
     * for, so a script larger than a pipe buffer would deadlock. */
    fd = osr_scratch_fd("omz", str_text(&patched), patched.len);
    if (fd < 0) osr_die("failed to install oh-my-zsh (exit 1)");

    /* The empty first argument is the installer's "no custom remote". */
    v[0] = (char *)"sh";
    v[1] = (char *)"-s";
    v[2] = (char *)"--";
    v[3] = (char *)"";
    v[4] = (char *)"--unattended";
    v[5] = (char *)"--skip-chsh";
    v[6] = NULL;
    rc = osr_run_user_in(v, fd);
    osr_scratch_close(fd);

    str_freev(&patched, &script, (Str *)NULL);
    if (rc != 0) osr_die("failed to install oh-my-zsh (exit %d)", rc);
}

int osr_install_omz(void) {
    Str core;

    if (osr_theme_only()) return osr_theme_only_skip("install_omz");

    str_init(&core);
    omz_path(&core, "/oh-my-zsh.sh");
    if (file_exists(str_text(&core))) {
        osr_infof("oh-my-zsh already installed - skipping");
    } else {
        omz_path(&core, "");
        if (dir_exists(str_text(&core)))
            omz_repair_stub(str_text(&core));
        else
            omz_run_installer();
    }
    str_free(&core);
    return 1;
}

/* git_usage -- `osr git`'s usage on stderr; returns exit status 2. */
static int git_usage(void) {
    fputs("usage: osr git <subcommand> [args]\n\n", stderr);
    fputs("  repo <name> <url> <dir> [clone-args...]   clone or update\n",
          stderr);
    fputs(
        "  plugin <name> <url>                       an oh-my-zsh custom plugin\n",
        stderr);
    fputs("  omz                                       install oh-my-zsh\n",
          stderr);
    return 2;
}

int osr_git_main(int argc, char **argv) {
    if (argc < 2) return git_usage();

    if (strcmp(argv[1], "repo") == 0 && argc >= 5) {
        char **extra = (argc > 5) ? &argv[5] : NULL;
        return osr_git_repo(argv[2], argv[3], argv[4], extra) ? 0 : 1;
    }
    if (strcmp(argv[1], "plugin") == 0 && argc == 4)
        return osr_zsh_plugin(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "omz") == 0 && argc == 2)
        return osr_install_omz() ? 0 : 1;

    return git_usage();
}
