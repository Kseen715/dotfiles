/* modules/zsh.c -- zsh + prompt + layered rc.d config. POSIX,
 * distro-agnostic: the package line goes through pkgmap, everything else is
 * shared.
 *
 * starship (prompt) + its Nerd Font + starship.toml theme live in
 * modules/starship.c, so manifest order lists starship before zsh. zsh only
 * wires the prompt in via its rice-owned 90-theme.zsh.
 *
 * fzf backs the up-arrow history picker in zsh/rc.d/10-omz.zsh (ten rows on
 * screen, the whole history behind them: complist cannot window a list, fzf
 * can). The rc side is guarded on the binary being present, so a machine
 * without it falls back to the plain completion menu rather than breaking the
 * key; it is listed here so that machine does not exist.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/build.h"
#include "../lib/cmds.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/git.h"
#include "../lib/migrate.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("zsh", zsh, OSR_POSIX, THEMABLE)

/* --- the regions the migrations replace, byte for byte -----------------------
 * seed_once/seed_empty skip a file that is already there, so these fixes
 * reach an existing machine only as migrations. Each is purely additive or an
 * exact match against text os-rice itself shipped; anything the user edited
 * is reported by osr_migrate_stale instead of rewritten. The long ones are
 * line arrays because C89 only promises 509 bytes per string literal. */

static const char *const MIG_LOCAL_OLD[] = {
    "# --- ssh-agent: reuse an existing agent, or start one -------------------------\n",
    "# NOTE: start_agent never writes $SSH_ENV, so the -f test below is never true and\n",
    "# a fresh agent gets spawned for every shell. Moved verbatim; not fixed here.\n",
    "SSH_ENV=\"$HOME/.ssh/agent-environment\"\n",
    "\n",
    "start_agent() {\n",
    "    eval \"$(ssh-agent -s)\" >/dev/null\n",
    "    # Only add private keys (ignore .pub, config, known_hosts, etc.)\n",
    "    ssh-add ~/.ssh/* 2>/dev/null\n",
    "}\n",
    "\n",
    "if [ -f \"$SSH_ENV\" ]; then\n",
    "    . \"$SSH_ENV\" >/dev/null\n",
    "    kill -0 \"$SSH_AGENT_PID\" 2>/dev/null || start_agent\n",
    "else\n",
    "    start_agent\n",
    "fi\n",
    "\n",
    "# --- nvm ---------------------------------------------------------------------\n",
    "# Sourced last on purpose: nvm prepends its active node dir to PATH and should\n",
    "# win over the PATH edits in 00-env.zsh.\n",
    "export NVM_DIR=\"$HOME/.nvm\"\n",
    "[ -s \"$NVM_DIR/nvm.sh\" ] && \\. \"$NVM_DIR/nvm.sh\"\n",
    "[ -s \"$NVM_DIR/bash_completion\" ] && \\. \"$NVM_DIR/bash_completion\"\n",
    NULL
};

/* The stock ~/.zshrc that oh-my-zsh's installer writes sources the framework
 * itself, and 10-omz.zsh sources it again with the rice's plugins, its own
 * $ZSH_COMPDUMP and the settings that must precede the framework: a box with
 * omz installed by hand initialises everything twice (195 ms per shell
 * against 127 ms on a 2010 laptop).
 *
 * The line is commented out rather than deleted: ~/.zshrc is the user's file,
 * and uncommenting it is how they take omz back. Both needles START WITH A
 * NEWLINE, which is load-bearing: the replacement keeps the original line as
 * a comment, and an unanchored needle would match inside that comment on the
 * next run and migrate the file again, forever. */
static const char *const MIG_OMZ_DUP_V1 = "\nsource $ZSH/oh-my-zsh.sh\n";

static const char *const MIG_OMZ_DUP_V2 = "\nsource \"$ZSH/oh-my-zsh.sh\"\n";

static const char *const MIG_OMZ_DUP_NEW =
    "\n# Disabled by os-rice: ~/.config/osr/zsh/rc.d/10-omz.zsh sources oh-my-zsh\n"
    "# with the rice's plugin list. Sourcing it here as well loaded the whole\n"
    "# framework twice - two compinits and 26 plugin/lib sources per shell,\n"
    "# measured at 195 ms against 127 ms. Uncomment to take omz back from the\n"
    "# rice layer; nothing else in os-rice reads this line.\n"
    "# source $ZSH/oh-my-zsh.sh\n";

static const char *const MIG_BREW_V1 =
    "# Homebrew shell environment (machine-specific), only if installed.\n"
    "if command -v brew >/dev/null 2>&1; then\n"
    "    eval \"$(brew shellenv)\"\n"
    "fi\n";

static const char *const MIG_BREW_V2 =
    "if [ -z \"${HOMEBREW_PREFIX:-}\" ]; then\n"
    "    if [ -x /home/linuxbrew/.linuxbrew/bin/brew ]; then\n"
    "        eval \"$(/home/linuxbrew/.linuxbrew/bin/brew shellenv)\"\n"
    "    elif command -v brew >/dev/null 2>&1; then\n"
    "        eval \"$(brew shellenv)\"\n"
    "    fi\n"
    "fi\n";
static const char *const MIG_BREW_NEW[] = {
    "# Homebrew shell environment (machine-specific), only if installed. Probed by\n",
    "# absolute path, never `command -v brew`: a PATH lookup that MISSES has to stat\n",
    "# every entry, and under WSL interop that is ~25 /mnt/c dirs (44.5 ms measured).\n",
    "# An install outside these three prefixes needs HOMEBREW_PREFIX exported.\n",
    "if [ -z \"${HOMEBREW_PREFIX:-}\" ]; then\n",
    "    for _osr_brew in /home/linuxbrew/.linuxbrew/bin/brew /opt/homebrew/bin/brew /usr/local/bin/brew; do\n",
    "        [ -x \"$_osr_brew\" ] || continue\n",
    "        eval \"$(\"$_osr_brew\" shellenv)\"\n",
    "        break\n",
    "    done\n",
    "    unset _osr_brew\n",
    "fi\n",
    NULL
};

static const char *const MIG_LOCALBIN =
    "# ~/.local/bin holds the small binaries os-rice compiles (osrvv for the starship\n"
    "# prompt, lcc). Debian/Ubuntu add it from ~/.profile, which is bash-login only\n"
    "# and zsh never reads, so it has to be here. Self-contained: the helpers above\n"
    "# are unset by the time this block runs on an already-seeded file.\n"
    "case \":$PATH:\" in\n"
    "    *\":$HOME/.local/bin:\"*) ;;\n"
    "    *) [ -d \"$HOME/.local/bin\" ] && export PATH=\"$HOME/.local/bin:$PATH\" ;;\n"
    "esac\n";

static const char *const MIG_TYPESET =
    "# Keep $path unique for good. The guards above only cover this file; anything\n"
    "# that prepends unconditionally later (brew shellenv, /etc/profile) would still\n"
    "# duplicate. Guarded so a POSIX sh sourcing this file still works.\n"
    "[ -n \"${ZSH_VERSION:-}\" ] && typeset -U path PATH\n";

/* rcdir -- set out to ~/.config/osr/zsh/rc.d, the layered rc directory
 * (§5). */
static void rcdir(Str *out) {
    str_setz(out, osr_mod_home(), "/.config/osr/zsh/rc.d", (const char *)NULL);
}

/* omz -- the osr_step body: install oh-my-zsh. */
static int omz(void *ctx) {
    (void)ctx;
    return osr_install_omz();
}

typedef struct {
    const char *name;
    const char *url;
} Plugin;

/* plugin -- the osr_step body: install the Plugin ctx points at. */
static int plugin(void *ctx) {
    const Plugin *p = (const Plugin *)ctx;
    return osr_zsh_plugin(p->name, p->url);
}

/* build -- the osr_step body: run the lib/build.c builder named by ctx. */
static int build(void *ctx) { return osr_build_run((const char *)ctx); }

/* migrate_local -- drop the legacy nvm/ssh-agent block from 99-local.zsh,
 * now owned by 30-tools.zsh. Sourcing nvm.sh eagerly cost ~360 ms per shell,
 * start_agent never wrote $SSH_ENV so every shell leaked an agent, and
 * 99-local loads last, so the old block would override the new layer. */
static void migrate_local(const char *dir) {
    Str local, old;

    str_initv(&local, &old, (Str *)NULL);
    str_addlines(&old, MIG_LOCAL_OLD);
    str_addzz(&local, dir, "/99-local.zsh", (const char *)NULL);
    if (!osr_migrate_replace(str_text(&local),
                             "legacy nvm/ssh-agent -> 30-tools.zsh",
                             str_text(&old), ""))
        (void)osr_migrate_stale(str_text(&local), "NVM_DIR/nvm\\.sh",
                                "an eager nvm.sh source (~360 ms/shell, and it "
                                "overrides 30-tools.zsh)");
    str_freev(&local, &old, (Str *)NULL);
}

/* migrate_brew -- move env, the 00-env.zsh layer, to the absolute-path brew
 * probe from either earlier one: a PATH lookup that misses stats every entry,
 * and under WSL interop $PATH carries ~25 /mnt/c dirs (44.5 ms per shell). */
static void migrate_brew(const char *env) {
    Str brew;

    str_init(&brew);
    str_addlines(&brew, MIG_BREW_NEW);
    if (!osr_migrate_replace(env, "brew probe -> absolute path", MIG_BREW_V1,
                             str_text(&brew))
        && !osr_migrate_replace(env, "brew probe -> absolute path", MIG_BREW_V2,
                                str_text(&brew)))
        (void)osr_migrate_stale(
            env, "command -v brew",
            "a `command -v brew` PATH probe (44.5 ms/shell under WSL)");
    str_free(&brew);
}

/* migrate_zshrc -- comment out the duplicate oh-my-zsh init in a
 * hand-installed ~/.zshrc, in either spelling the installer has used, and
 * warn when the line is still there in some third form. */
static void migrate_zshrc(void) {
    Str rc;

    str_init(&rc);
    str_addzz(&rc, osr_mod_home(), "/.zshrc", (const char *)NULL);
    if (!osr_migrate_replace(str_text(&rc),
                             "duplicate oh-my-zsh init -> 10-omz.zsh",
                             MIG_OMZ_DUP_V1, MIG_OMZ_DUP_NEW)
        && !osr_migrate_replace(str_text(&rc),
                                "duplicate oh-my-zsh init -> 10-omz.zsh",
                                MIG_OMZ_DUP_V2, MIG_OMZ_DUP_NEW))
        (void)osr_migrate_stale(str_text(&rc),
                                "^[^#]*(source|\\.) .*oh-my-zsh\\.sh",
                                "a second oh-my-zsh init (68 ms/shell: the "
                                "framework, its libs and compinit, all twice)");
    str_free(&rc);
}

/* migrate_layers -- the osr_step body: the fixes that have to reach a box
 * installed before the layer that now owns the text. Always 1. */
static int migrate_layers(void *ctx) {
    Str dir, env;

    (void)ctx;
    str_initv(&dir, &env, (Str *)NULL);
    rcdir(&dir);
    str_addzz(&env, str_text(&dir), "/00-env.zsh", (const char *)NULL);
    migrate_local(str_text(&dir));
    migrate_brew(str_text(&env));
    migrate_zshrc();

    /* Additive, so no exact match needed. Without them PATH collects
     * duplicates from anything that prepends later, and the prompt cannot
     * find osrvv (modules/osrvv.c) nor the shell lcc. */
    (void)osr_migrate_append(str_text(&env), "typeset -U path",
                             "typeset -U path PATH", MIG_TYPESET);
    (void)osr_migrate_append(str_text(&env), "\\.local/bin",
                             "~/.local/bin on PATH", MIG_LOCALBIN);
    str_freev(&dir, &env, (Str *)NULL);
    return 1;
}

/* zcompile_layers -- the osr_step body: byte-compile everything a shell
 * parses at startup (the rc.d layers, oh-my-zsh's lib files, the plugins)
 * into a .zwc beside each file, which zsh prefers while it is not older than
 * the source: a pure cache (126 ms -> 108 ms on a 2010 laptop). Run at install
 * time, not from the rc: recompiling on every start would cost what it saves,
 * and two shells starting at once would race over the same .zwc. Best effort,
 * always 1: a missing zsh or a read-only oh-my-zsh only leaves shells as fast
 * as they were. */
static int zcompile_layers(void *ctx) {
    char *argv[4];
    (void)ctx;

    argv[0] = (char *)"zsh";
    argv[1] = (char *)"-fc";
    argv[2] = (char *)"for f in ~/.zshrc ~/.zshenv "
                      "~/.config/osr/zsh/rc.d/*.zsh(N) "
                      "$ZSH/oh-my-zsh.sh(N) $ZSH/lib/*.zsh(N) "
                      "$ZSH/plugins/*/*.plugin.zsh(N) "
                      "$ZSH/custom/plugins/*/*.zsh(N); do "
                      "  [[ -f $f && -w ${f:h} ]] || continue; "
                      "  [[ -f $f.zwc && $f.zwc -nt $f ]] && continue; "
                      "  zcompile -R -- $f.zwc $f 2>/dev/null; "
                      "done";
    argv[3] = NULL;
    (void)osr_run_user_quiet(argv);
    return 1;
}

/* set_login_shell -- the osr_step body: make ctx, a shell path, the riced
 * account's login shell. Always 1: a box where no mechanism works warns
 * instead of killing an otherwise good run. */
static int set_login_shell(void *ctx) {
    const char *shell = (const char *)ctx;
    if (osr_set_login_shell(osr_mod_user(), shell)) return 1;
    osr_warnf("could not set the login shell - run: chsh -s %s %s", shell,
              osr_mod_user());
    return 1;
}

/* install_tools -- zsh and the tools its layers call, oh-my-zsh and the
 * plugins. Returns 1 on success. */
static int install_tools(void) {
    /* Over 40 lines: the package list, then one step per tool. */
    static const char *const pkgs[] = {
        "zsh", "git", "curl", "lsd", "fzf", NULL
    };
    static const Plugin plugins[] = {
        { "zsh-autosuggestions",
          "https://github.com/zsh-users/zsh-autosuggestions" },
        { "zsh-syntax-highlighting",
          "https://github.com/zsh-users/zsh-syntax-highlighting" },
        /* Live prediction dropdown (PSReadLine ListView equivalent). Pure zsh,
         * so it needs no pkgmap row. Load order is load-bearing: see the
         * plugins array in zsh/rc.d/10-omz.zsh. */
        { "zsh-autocomplete",
          "https://github.com/marlonrichert/zsh-autocomplete" }
    };
    Str step;
    size_t i;
    int ok;

    ok = osr_pkg_install_step("Installing zsh and tools", pkgs);

    /* Presence is not sufficiency: the up-arrow widget draws with --gutter,
     * fzf 0.66+ only, and an older fzf fails the moment the key is pressed.
     * The pkgmap rows route releases known to be behind to provide_fzf; this
     * catches the rest: a box that already had an old distro fzf (which
     * passes the presence probe), an EOL release, a pinned package. */
    if (!osr_fzf_ok())
        ok = osr_step("Installing fzf >= " OSR_FZF_MIN
                      " (zsh up-arrow history picker)",
                      build, (void *)"provide_fzf")
             && ok;

    /* The same for lsd, where sufficiency is that the binary STARTS
     * (osr_lsd_ok): a distro lsd links the distro libgit2 -> libssh2, and with
     * ls aliased to it a gap in that chain breaks every `ls`. The release
     * tarball is static. Not on apk: it is a glibc build (see thunderbird in
     * apk.map), and a present-but-dead lsd is worse than none, since the
     * alias guard is `command -v lsd`. */
    if (!osr_lsd_ok() && strcmp(osr_mod_pkg(), "apk") != 0)
        ok = osr_step(
                 "Installing lsd from the release tarball (the packaged one "
                 "does not run)",
                 build, (void *)"provide_lsd_tarball")
             && ok;

    ok = osr_step("Installing oh-my-zsh", omz, NULL) && ok;
    str_init(&step);
    for (i = 0; i < sizeof(plugins) / sizeof(plugins[0]); i++) {
        str_setz(&step, "Installing ", plugins[i].name, (const char *)NULL);
        ok = osr_step(str_text(&step), plugin, (void *)&plugins[i]) && ok;
    }
    str_free(&step);
    return ok;
}

/* install_rc_layers -- the layered rc.d config in dir (§5): 00-env seeded,
 * the dotfiles-owned layers, the theme's 90-theme, 99-local seeded empty.
 * Returns 1 on success. */
static int install_rc_layers(const char *dir) {
    /* In load order. 30-tools is dotfiles-owned rather than 99-local so a
     * fresh install gets it; every block inside is guarded, so it is a no-op
     * on a machine with neither nvm nor an agent. */
    static const char *const layers[] = { "10-omz.zsh", "20-aliases.zsh",
                                          "30-tools.zsh", NULL };
    Str src, dst;
    size_t i;
    int ok;

    str_initv(&src, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_dotfiles(), "/zsh/rc.d/00-env.zsh",
              (const char *)NULL);
    str_addzz(&dst, dir, "/00-env.zsh", (const char *)NULL);
    ok = osr_seed_once(str_text(&src), str_text(&dst));
    for (i = 0; layers[i] != NULL; i++) {
        str_setz(&src, osr_mod_dotfiles(), "/zsh/rc.d/", layers[i],
                 (const char *)NULL);
        str_setz(&dst, dir, "/", layers[i], (const char *)NULL);
        ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
    }

    /* The prompt theme is the theme's, swapped on a switch (§6); starship.toml
     * is modules/starship.c's. */
    str_setz(&dst, dir, "/90-theme.zsh", (const char *)NULL);
    (void)osr_install_theme_layer("zsh", "90-theme.zsh", str_text(&dst));

    str_setz(&dst, dir, "/99-local.zsh", (const char *)NULL);
    ok = osr_seed_empty(str_text(&dst)) && ok;
    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}

/* set_default_shell -- make zsh the login shell unless it already is (§2).
 * osr_set_login_shell walks chsh -> usermod -> /etc/passwd, since chsh is not
 * everywhere. Not on a theme pass: the login shell is system state, and the
 * write needs root and a sudo ticket that pass does not have. Returns 1 on
 * success or when nothing was to be done. */
static int set_default_shell(void) {
    Str zsh_bin;
    int ok = 1;

    if (osr_theme_only()) return 1;
    str_init(&zsh_bin);
    if (!osr_path_lookup("zsh", &zsh_bin) || zsh_bin.len == 0)
        osr_warn(
            "zsh not on PATH after install - leaving login shell unchanged");
    else if (!osr_user_shell_is(osr_mod_user(), str_text(&zsh_bin)))
        ok = osr_step("Setting default shell to zsh", set_login_shell,
                      (void *)str_text(&zsh_bin));
    str_free(&zsh_bin);
    return ok;
}

int osrm_zsh(void) {
    Str dir, dst;
    int ok;

    ok = install_tools();

    str_initv(&dir, &dst, (Str *)NULL);
    rcdir(&dir);
    ok = install_rc_layers(str_text(&dir)) && ok;
    ok = osr_step("Migrating pre-existing zsh layers", migrate_layers, NULL)
         && ok;

    /* Thin loader: own only a marked block in ~/.zshrc (§5), and one in
     * ~/.zshenv, the only file early enough to suppress Ubuntu's duplicate
     * global compinit (82 ms). */
    str_setz(&dst, osr_mod_home(), "/.zshrc", (const char *)NULL);
    ok = osr_install_zsh_loader(str_text(&dir), str_text(&dst)) && ok;
    str_setz(&dst, osr_mod_home(), "/.zshenv", (const char *)NULL);
    ok = osr_install_zsh_zshenv(str_text(&dst)) && ok;

    /* Last, so one pass covers every layer and the loader. */
    ok = osr_step("Byte-compiling the zsh startup files", zcompile_layers, NULL)
         && ok;

    ok = set_default_shell() && ok;
    str_freev(&dir, &dst, (Str *)NULL);
    return ok;
}
