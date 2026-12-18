/* osr.c -- the harness core. Built as build/osr on POSIX and build/osr.exe
 * on Windows, from the same sources: nob.c compiles each lib unit and links
 * it here, and this file only dispatches on the command word. The command
 * table below lists the commands.
 *
 * ONE BINARY, TWO SYSTEMS. What differs between POSIX and Windows is inside
 * the lib units (lib/pkg.c dispatches to scoop/choco/winget instead of
 * apt/dnf, lib/ui.c paints with the console API instead of ANSI), never in
 * the shape of the tool, and the command table is guarded only where a
 * command has nothing to do on a system: see lib/cmds.h.
 *
 * The shell entry points, `osr`, `install.sh` and `wallpaper.sh` (osr.ps1 and
 * osr.bat on Windows), are what people, scripts, pickers and hotkeys type,
 * and they only call into this binary. `osr` is also the one file that runs
 * before a compiler is a given, so it carries the self-bootstrap.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "lib/common.h"
#include "lib/cmds.h"
#include "lib/elevate.h"
#include "lib/git.h"
#include "lib/module.h"

typedef struct {
    const char *name;
    int (*fn)(int argc, char **argv);
    /* Does this command read the checkout: themes/, rices/, lib/pkgmap,
     * lib/servicemap or the dotfiles configs? A binary standing alone (the
     * release artifact) has none of them. Marked, not probed, because
     * provision_tree() may clone: `osr log` must never reach the network. */
    int needs_tree;
    const char *blurb;
} Command;

static const Command commands[] = {
    { "ui", osr_ui_main, 0, "live step window, palette, step counter" },
    { "log", osr_log_main, 0, "info / debug / warn / success / error lines" },
    { "state", osr_state_main, 0, "~/.config/osr/state: what is applied" },
    { "user", osr_user_main, 0,
      "target user, login shell, config-file writes" },
    { "detect", osr_detect_main, 0,
      "distro + hardware facts, as shell assignments" },
    { "theme", osr_theme_main, 1, "theme discovery, manifest, palette" },
    { "install", osr_install_main, 1,
      "install.sh's text, option loop and manifest" },
    { "module", osr_module_main, 1, "the modules written in C" },
    { "pkg", osr_pkg_main, 1, "resolve, install and probe packages" },
    { "net", osr_net_main, 0, "fetch a URL, resolve a GitHub tag" },
    { "build", osr_build_main, 1, "the source: builders" },
    { "config", osr_config_main, 0,
      "layered config: seeds, blocks, composed files" },
    { "git", osr_git_main, 0,
      "clone/update a repo, oh-my-zsh and its plugins" },
    { "service", osr_service_main, 1, "enable/disable a service on any init" },
    { "preflight", osr_preflight_main, 0,
      "rice preconditions, before any mutation" },
    { "fonts", osr_fonts_main, 0, "install a Nerd Font" },
    { "migrate", osr_migrate_main, 0,
      "patch a seeded, user-owned layer in place" },
    { "apply", osr_apply_main, 1,
      "the lists a theme-only apply is built out of" },
    { "reload", osr_reload_main, 0,
      "tell the running apps to re-read their config" },
    { "wallpaper", osr_wallpaper_main, 1,
      "set or query the current theme's wallpaper" },
/* needs_tree = 0: updating from a release is the case with no tree yet. */
#ifndef _WIN32
    { "update", osr_update_main, 0,
      "replace this binary: latest release, or --src" },
#endif
#ifndef _WIN32
    /* No Windows answer for these four: lib/cmds.h says why each. */
    { "gnome", osr_gnome_main, 0,
      "GNOME session probe and custom keybindings" },
    { "benchmark", osr_benchmark_main, 0,
      "measure CPU throughput, power and thermals" },
    { "undervolt", osr_undervolt_main, 0,
      "CPU voltage offsets: probe, set, auto-tune" },
    { "test-run", osr_testrun_main, 0, "run the test suite" }
#endif
};
#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))

/* usage -- print the command table to stderr; returns 2. */
static int usage(void) {
    size_t i;
    fputs("usage: osr <command> [args]\n\n", stderr);
    for (i = 0; i < COMMAND_COUNT; i++) {
        fprintf(stderr, "  %-9s %s\n", commands[i].name, commands[i].blurb);
    }
    fputs(
        "\nThis is the harness core, not the CLI: the user-facing front end\n",
        stderr);
    fputs("is ./osr (osr.ps1 on Windows), which calls into these.\n", stderr);
    return 2;
}

/* resolve_roots -- set OSR_ROOT, OSR_LIB and OSR_DOTFILES from where this
 * binary sits, each only when unset. The `osr` launcher sets all three; this
 * covers the binary run directly (a test, every Windows run). nob.c puts the
 * binary in <os-rice>/build/, and the configs are config/ beside os-rice/. */
static void resolve_roots(const char *argv0) {
    char exe_dir[OSR_PATH_MAX];
    char root[OSR_PATH_MAX];
    char buf[OSR_PATH_MAX];

    if (env_is_set("OSR_ROOT") && env_is_set("OSR_LIB")
        && env_is_set("OSR_DOTFILES"))
        return;

    osr_dirname(argv0, exe_dir, sizeof(exe_dir));
    /* Absolute first: the climb is a dirname, and the dirname of "./build"
     * is ".", whose parent is "." again. */
    if (osr_absolute_dir(exe_dir, buf, sizeof(buf)))
        osr_copy_bounded(exe_dir, sizeof(exe_dir), buf);
    osr_dirname(exe_dir, root, sizeof(root));
    /* Run from the tree itself rather than from build/: no climb. */
    if (!osr_path_join(buf, sizeof(buf), root, "lib") || !dir_exists(buf)) {
        osr_copy_bounded(root, sizeof(root), exe_dir);
    }

    if (!env_is_set("OSR_ROOT")) osr_setenv("OSR_ROOT", root);
    if (!env_is_set("OSR_LIB")) {
        if (osr_path_join(buf, sizeof(buf), env_str("OSR_ROOT", root), "lib")) {
            osr_setenv("OSR_LIB", buf);
        }
    }
    if (!env_is_set("OSR_DOTFILES")) {
        char repo[OSR_PATH_MAX];
        osr_dirname(env_str("OSR_ROOT", root), repo, sizeof(repo));
        if (osr_path_join(buf, sizeof(buf), repo, "config")) {
            osr_setenv("OSR_DOTFILES", buf);
        }
    }
}

/* tree_at -- 1 when root holds lib/ or themes/. Either one: a test sandbox
 * assembles only the part its scenario needs, while the directory of a
 * downloaded binary has neither. */
static int tree_at(const char *root) {
    char buf[OSR_PATH_MAX];
    if (*root == '\0') return 0;
    if (osr_path_join(buf, sizeof(buf), root, "lib") && dir_exists(buf))
        return 1;
    return osr_path_join(buf, sizeof(buf), root, "themes") && dir_exists(buf);
}

/* clone_tree -- shallow-clone the dotfiles repo at url into dest, installing
 * git first when it is missing. Fatal when no tree appears at root. */
static void clone_tree(const char *url, const char *dest, const char *root) {
    char *clone_args[3];
    const char *git_pkg[2];

    osr_infof("no os-rice tree beside this binary - fetching %s into %s", url,
              dest);
    git_pkg[0] = "git";
    git_pkg[1] = NULL;
    /* osr_pkg_install detects the box itself: nothing is exported yet. */
    if (!osr_have_cmd("git")) (void)osr_pkg_install(git_pkg);
    /* osr_git_repo writes the tree as OSR_USER (§8). A later --user still
     * wins: the runner resolves the user again with the name it was given. */
    osr_resolve_user(NULL);
    clone_args[0] = (char *)"--depth";
    clone_args[1] = (char *)"1";
    clone_args[2] = NULL;
    (void)osr_git_repo("os-rice dotfiles", url, dest, clone_args);
    if (!tree_at(root)) osr_die("cloned %s but found no tree at %s", url, root);
}

/* provision_tree -- point OSR_ROOT/OSR_LIB/OSR_DOTFILES at a real checkout,
 * cloning one into osr_dotfiles_dest() when this binary has none around it.
 * The released binary is a single file, and without the tree's data files a
 * module would install its packages and warn past every layer. A tree already
 * at the destination is used as is: no fetch, so a rerun works offline. */
static void provision_tree(void) {
    const char *url = env_str("OSR_REPO_URL", OSR_DOTFILES_REPO_URL);
    char dest[OSR_PATH_MAX];
    char root[OSR_PATH_MAX];
    char buf[OSR_PATH_MAX];

    if (tree_at(env_str("OSR_ROOT", ""))) return;

    /* lib/git.h: the launcher's self-bootstrap and `osr update --src` look in
     * the same place, so whichever fetched the tree, the others find it. */
    if (!osr_dotfiles_dest(dest, sizeof(dest))) return;
    if (!osr_path_join(root, sizeof(root), dest, "os-rice")) return;
    if (!tree_at(root)) clone_tree(url, dest, root);

    if (osr_path_join(buf, sizeof(buf), dest, "config"))
        osr_setenv("OSR_DOTFILES", buf);
    osr_setenv("OSR_ROOT", root);
    if (osr_path_join(buf, sizeof(buf), root, "lib"))
        osr_setenv("OSR_LIB", buf);
}

/* unsnap -- undo a snap launcher's environment rewrite, so gsettings resolves
 * the system schemas. A terminal inside a snapped editor (VS Code) points
 * GSETTINGS_SCHEMA_DIR and XDG_DATA_* at the snap's bundled GNOME runtime,
 * whose old org.gnome.desktop.interface lacks color-scheme and accent-color:
 * every theming write to those keys fails with "No such key", silently. The
 * snap wrappers keep the pre-rewrite value in *_SNAP_ORIG, when there is one.
 */
static void unsnap(void) {
    static const char *const orig[] = { "XDG_DATA_DIRS_VSCODE_SNAP_ORIG",
                                        "XDG_DATA_DIRS_SNAP_ORIG", NULL };
    const char *home;
    int i;

    if (!env_is_set("SNAP") || !env_is_set("SNAP_NAME")) return;

    osr_unsetenv("GSETTINGS_SCHEMA_DIR");

    for (i = 0; orig[i] != NULL; i++) {
        if (env_str(orig[i], "")[0] != '\0') {
            osr_setenv("XDG_DATA_DIRS", env_str(orig[i], ""));
            break;
        }
    }
    if (orig[i] == NULL)
        osr_setenv("XDG_DATA_DIRS", "/usr/local/share:/usr/share");

    home = env_str("SNAP_REAL_HOME", "");
    if (home[0] == '\0') home = env_str("HOME", "");
    if (home[0] != '\0') {
        Str data;
        str_init(&data);
        str_addzz(&data, home, "/.local/share", (const char *)NULL);
        osr_setenv("XDG_DATA_HOME", str_text(&data));
        str_free(&data);
    }
}

/* startup_env -- export the process-wide state once, each value only when the
 * environment does not carry one, so a caller (a test, `NO_COLOR=1`) wins.
 * Exported, not recomputed: a module runs in a forked child whose stdout is
 * the step log, so the palette must be decided once against the terminal. */
static void startup_env(void) {
    const char *const *pal;
    int i;

    unsnap();

    pal = osr_palette_values(query_fd());
    for (i = 0; i < OSR_PALETTE_COUNT; i++) {
        if (!env_is_set(osr_palette_names[i])) {
            osr_setenv(osr_palette_names[i], pal[i]);
        }
    }

    /* The per-run log a step's silent output is captured into. */
    if (!env_is_set("OSR_LOG")) {
        Str log;
        str_init(&log);
        str_addz(&log, osr_tmpdir());
        str_addz(&log, "/os-rice-");
        str_addl(&log, osr_pid());
        str_addz(&log, ".log");
        osr_setenv("OSR_LOG", str_text(&log));
        str_free(&log);
    }
    /* Decided once, so an elevated child appends to this run's file rather
     * than picking one of its own. */
    osr_setenv("OSR_ACTION_LOG", osr_action_log());

    /* Floors for the step counter, so `osr log info` prints no "[0/0] "
     * prefix when no installer set it, and the live window's height. */
    if (!env_is_set("OSR_STEP_N")) osr_setenv("OSR_STEP_N", "0");
    if (!env_is_set("OSR_STEP_TOTAL")) osr_setenv("OSR_STEP_TOTAL", "0");
    if (!env_is_set("OSR_TAIL_LINES")) osr_setenv("OSR_TAIL_LINES", "5");
}

int main(int argc, char **argv) {
    size_t i;

    resolve_roots(argv[0]);
    startup_env();
    /* Before any work, so a step can relaunch this exact run elevated
     * (lib/elevate.h): one UAC prompt covers a whole Windows install. */
    osr_elevate_init(argc, argv);

    if (argc < 2) return usage();
    for (i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(argv[1], commands[i].name) == 0) {
            if (commands[i].needs_tree) provision_tree();
            return commands[i].fn(argc - 1, argv + 1);
        }
    }
    return usage();
}
