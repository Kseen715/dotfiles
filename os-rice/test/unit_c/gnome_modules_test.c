/* test/unit_c/gnome_modules_test.c -- the modules whose behaviour CHANGES on a
 * GNOME session: wofi, cliphist, gnome-overview and the layout ones.
 *
 * lib/gnome.c's verbs are asserted in gnome_test.c. What is asserted here is
 * the thing those verbs are wired into: which module registers which chord,
 * which built-in it has to take that chord away from first, and -- the half
 * that matters most -- that NONE of it happens off GNOME.
 *
 * That last rule is why these three share a file. A gsettings write on a box
 * running i3 does not fail; it succeeds, into a database nothing on that box
 * reads, and the shortcut the user was promised silently does not exist. The
 * only way to catch it is to assert that the writes did not happen, which is
 * an assertion about absence and therefore easy to forget. Here it is first
 * for every module.
 *
 * Hermetic: $PATH is a directory of stubs. gsettings keeps its settings in a
 * FILE this test reads back, so a scenario can say what the database now holds
 * rather than only what commands ran -- which is what makes the "a rerun adds
 * nothing" assertions meaningful.
 */
#include "../harness.c"

static OsrSandbox sb;

#define MK "org.gnome.settings-daemon.plugins.media-keys"
#define MK_PATH \
    "/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/"
#define MK_CHILD MK ".custom-keybinding:"

/* gs -- the settings database as it stands, one `schema key value` per line. */
static const char *gs(void) {
    static HStr held;
    static int ready = 0;
    HStr path;
    char *raw;
    if (!ready) {
        hs_init(&held);
        ready = 1;
    }
    hs_init(&path);
    hs_path(&path, hs_text(&sb.root), "gsettings.db");
    raw = h_slurp(hs_text(&path));
    hs_reset(&held);
    hs_add(&held, osr_sb_scrub(&sb, raw));
    free(raw);
    hs_free(&path);
    return hs_text(&held);
}

static void db_holds(const char *needle, const char *label) {
    osr_assert_true(strstr(gs(), needle) != NULL, label);
}
static void db_empty(const char *label) {
    osr_assert_true(gs()[0] == '\0', label);
}

/* db_lines -- how many settings the database holds. The idempotency assertion:
 * a rerun that registers the same shortcut twice shows up as a line count. */
static int db_lines(void) {
    const char *p = gs();
    int n = 0;
    while (*p != '\0') {
        if (*p == '\n') n++;
        p++;
    }
    return n;
}

/* fresh -- an empty home and an empty settings database. */
static void fresh(void) {
    osr_sb_rm(&sb, "home");
    osr_sb_mkdir(&sb, "home");
    osr_sb_write(&sb, "gsettings.db", "", 0644);
    osr_sb_reset(&sb);
}

/* on_desktop -- which session the next run believes it is in. */
static void on_desktop(const char *current, const char *session) {
    osr_sb_env(&sb, "XDG_CURRENT_DESKTOP", current);
    osr_sb_env(&sb, "XDG_SESSION_DESKTOP", session);
}

/* preset -- a setting already in the database before the run. */
static void preset(const char *line) {
    HStr all;
    HStr path;
    char *raw;
    hs_init(&path);
    hs_path(&path, hs_text(&sb.root), "gsettings.db");
    raw = h_slurp(hs_text(&path));
    hs_init(&all);
    hs_add(&all, raw);
    hs_add(&all, line);
    hs_addc(&all, '\n');
    osr_sb_write(&sb, "gsettings.db", hs_text(&all), 0644);
    free(raw);
    hs_free(&all);
    hs_free(&path);
}

static int run_module(const char *name) {
    osr_sb_reset(&sb);
    return osr_sb_run_core(&sb, "module", "run", name, (const char *)NULL);
}

int main(void) {
    HStr p;

    osr_sb_init(&sb);
    hs_init(&p);

    osr_sb_env(&sb, "OSR_PKG", "apt");
    osr_sb_env(&sb, "OSR_INIT", "systemd");
    hs_path(&p, hs_text(&sb.osr_root), "../config");
    osr_sb_env(&sb, "OSR_DOTFILES", hs_text(&p));
    hs_path(&p, hs_text(&sb.root), "gsettings.db");
    osr_sb_env(&sb, "GSDB", hs_text(&p));

    /* gsettings against a FILE rather than dconf. `set` replaces the line for
     * that schema+key, so the database behaves like a real one: writing the
     * same key twice leaves one value, and the line count is a real answer to
     * "did the rerun add anything". */
    osr_sb_stub_body(
        &sb, "gsettings",
        "case \"$1\" in\n"
        "  get) sed -n \"s|^$2 $3 ||p\" \"$GSDB\" ;;\n"
        "  set) grep -v \"^$2 $3 \" \"$GSDB\" >\"$GSDB.tmp\" 2>/dev/null || true\n"
        "       mv \"$GSDB.tmp\" \"$GSDB\"\n"
        "       printf '%s %s %s\\n' \"$2\" \"$3\" \"$4\" >>\"$GSDB\" ;;\n"
        "  reset-recursively) grep -v \"^$2 \" \"$GSDB\" >\"$GSDB.tmp\" 2>/dev/null || true\n"
        "       mv \"$GSDB.tmp\" \"$GSDB\" ;;\n"
        "  list-recursively) grep \"^$2 \" \"$GSDB\" 2>/dev/null || true ;;\n"
        "  *) exit 1 ;;\n"
        "esac\n"
        "exit 0\n");
    /* Package tooling: apt-get logs, dpkg says nothing is installed so the
     * install path is exercised rather than skipped. */
    osr_sb_stub_body(&sb, "apt-get",
                     "printf 'apt-get %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
    osr_sb_stub_body(&sb, "dpkg", "exit 1\n");
    osr_sb_stub_body(&sb, "apt-mark", "exit 0\n");
    osr_sb_stub_body(&sb, "dnf",
                     "printf 'dnf %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
    /* go is present, so the cliphist module neither installs a toolchain nor
     * takes its self-heal path: what is under test here is the GNOME wiring,
     * not the Go build. There is deliberately no curl or wget in the sandbox
     * PATH either, so the /usr/local/bin shim fetch degrades to a warning
     * rather than reaching the network. */
    osr_sb_stub_body(&sb, "go",
                     "printf 'go %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");

    /* ================================================================
     * 1. gnome-overview -- the Super key itself
     *
     * GNOME watches a bare Super TAP and opens the Activities overview. Every
     * Super chord a rice binds therefore fights the overview for the key, and
     * the fix is to stop the overview watching for it at all.
     * ================================================================ */
    fresh();
    on_desktop("i3", "i3");
    run_module("gnome-overview");
    db_empty(
        "gnome-overview: nothing is written on a session that is not GNOME");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset("org.gnome.mutter overlay-key Super_L"); /* the stock value */
    run_module("gnome-overview");
    db_holds(
        "org.gnome.mutter overlay-key \n",
        "gnome-overview: overlay-key is set to the EMPTY string, so a bare "
        "Super tap watches nothing and the chords below are reachable");

    {
        int before = db_lines();
        run_module("gnome-overview");
        osr_assert_true(db_lines() == before,
                        "gnome-overview: a rerun writes no second value (§2)");
    }

    /* ================================================================
     * 1b. gnome-layout -- Alt+Shift, the switch without the popup's grab
     * ================================================================ */
#define XKB "org.gnome.desktop.input-sources xkb-options "
    fresh();
    on_desktop("i3", "i3");
    run_module("gnome-layout");
    db_empty("gnome-layout: nothing is written on a session that is not GNOME");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset(XKB "@as []"); /* the stock value */
    run_module("gnome-layout");
    db_holds(
        XKB "['grp:alt_shift_toggle']\n",
        "gnome-layout: an empty option list gets the Alt+Shift toggle alone, "
        "not appended after the '@as []' spelling");
    {
        int before = db_lines();
        run_module("gnome-layout");
        db_holds(XKB "['grp:alt_shift_toggle']\n",
                 "gnome-layout: a rerun leaves the value as it is");
        osr_assert_true(db_lines() == before,
                        "gnome-layout: a rerun writes no second value (§2)");
    }

    fresh();
    preset(XKB "['compose:ralt']");
    run_module("gnome-layout");
    db_holds(
        XKB "['compose:ralt', 'grp:alt_shift_toggle']\n",
        "gnome-layout: an option the user set is kept, the toggle appended");

    fresh();
    preset(XKB "['grp:caps_toggle']");
    run_module("gnome-layout");
    db_holds(
        XKB "['grp:caps_toggle']\n",
        "gnome-layout: a layout toggle the user already chose is left alone");
#undef XKB

    /* ================================================================
     * 1c. english-layout -- the layout a session starts in
     * ================================================================ */
#define SRC "org.gnome.desktop.input-sources sources "
#define MRU "org.gnome.desktop.input-sources mru-sources "
    fresh();
    on_desktop("i3", "i3");
    run_module("english-layout");
    db_empty("english-layout: nothing is written off GNOME");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset(SRC "[('xkb', 'ru'), ('xkb', 'us'), ('xkb', 'de')]");
    run_module("english-layout");
    db_holds(SRC "[('xkb', 'us'), ('xkb', 'ru'), ('xkb', 'de')]\n",
             "english-layout: English moves to the front, the rest keep order");
    db_holds(MRU "[('xkb', 'us'), ('xkb', 'ru'), ('xkb', 'de')]\n",
             "english-layout: the last used list, which the Shell starts from, "
             "is set too");
    {
        int before = db_lines();
        run_module("english-layout");
        osr_assert_true(db_lines() == before,
                        "english-layout: a rerun writes no second value (§2)");
    }

    fresh();
    preset(SRC "[('xkb', 'us+rus'), ('xkb', 'gb+intl')]");
    run_module("english-layout");
    db_holds(SRC "[('xkb', 'gb+intl'), ('xkb', 'us+rus')]\n",
             "english-layout: phonetic Russian in the us file is not English");

    fresh();
    preset(SRC "[('xkb', 'ru'), ('xkb', 'de')]");
    run_module("english-layout");
    db_holds(SRC "[('xkb', 'ru'), ('xkb', 'de')]\n",
             "english-layout: with no English layout the list is left alone");
    osr_assert_true(strstr(gs(), "mru-sources") == NULL,
                    "english-layout: ...and so is the last used one");
#undef SRC
#undef MRU

    /* ================================================================
     * 2. wofi -- Super+R, the launcher
     * ================================================================ */
    fresh();
    on_desktop("i3", "i3");
    osr_sb_env(&sb, "OSR_THEME", "");
    osr_sb_env(&sb, "OSR_THEME_DIR", "");
    run_module("wofi");
    osr_assert_log(
        &sb, "apt-get install",
        "wofi: the package is installed regardless of session -- it is a "
        "launcher, not a GNOME extension");
    db_empty("wofi: no shortcut is registered off GNOME");
    osr_assert_absent(
        &sb, "home/.config/wofi/style.css",
        "wofi: no theme layer is applied when no theme is resolved");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    osr_sb_env(&sb, "OSR_THEME", "xin");
    hs_path(&p, hs_text(&sb.osr_root), "themes/xin");
    osr_sb_env(&sb, "OSR_THEME_DIR", hs_text(&p));
    run_module("wofi");
    db_holds(MK " custom-keybindings ['" MK_PATH "wofi/']",
             "wofi: the shortcut path is registered in the shared list");
    db_holds(
        MK_CHILD MK_PATH "wofi/ name Application Launcher",
        "wofi: the shortcut is named, so it is identifiable in GNOME Settings");
    db_holds(MK_CHILD MK_PATH "wofi/ binding <Super>r",
             "wofi: the chord is Super+R -- the Windows Run key");
    db_holds(MK_CHILD MK_PATH "wofi/ command",
             "wofi: a command is registered for it");
    osr_assert_true(strstr(gs(), "home/.config/wofi/style.css") == NULL,
                    "wofi: the stylesheet is a file, not a setting");
    {
        char *css;
        HStr cssp;
        hs_init(&cssp);
        hs_path(&cssp, hs_text(&sb.root), "home/.config/wofi/style.css");
        css = h_slurp(hs_text(&cssp));
        osr_assert_true(
            css[0] != '\0',
            "wofi: the theme-owned stylesheet is applied when a theme resolves");
        free(css);
        hs_free(&cssp);
    }

    {
        int before = db_lines();
        run_module("wofi");
        osr_assert_true(db_lines() == before,
                        "wofi: a rerun registers nothing a second time (§2)");
    }

    /* Somebody else's shortcut is already in the list. This is the assertion
     * that says the list is shared state (§5): appending must keep what is
     * there, and the other shortcut's own keys must be untouched. */
    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset(MK " custom-keybindings ['" MK_PATH "cliphist/']");
    preset(MK_CHILD MK_PATH "cliphist/ binding <Super>v");
    run_module("wofi");
    db_holds(MK " custom-keybindings ['" MK_PATH "cliphist/', '" MK_PATH
                "wofi/']",
             "wofi: its path is APPENDED and the cliphist entry survives (§5)");
    db_holds(MK_CHILD MK_PATH "cliphist/ binding <Super>v",
             "wofi: the other shortcut's own binding is not disturbed");

    /* The collision. GNOME Shell binds Super+R to the screen recorder, and a
     * custom shortcut on a taken chord simply never fires -- so the built-in
     * is unbound first. The near-miss chord in the same run is what says the
     * unbind is exact rather than eager. */
    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset("org.gnome.shell.keybindings show-screen-recording-ui ['<Super>r']");
    preset("org.gnome.desktop.wm.keybindings begin-resize ['<Shift><Super>r']");
    run_module("wofi");
    db_holds(
        "org.gnome.shell.keybindings show-screen-recording-ui []",
        "wofi: Super+R is taken away from the Shell built-in that held it");
    db_holds(
        "org.gnome.desktop.wm.keybindings begin-resize ['<Shift><Super>r']",
        "wofi: Shift+Super+R is a different chord and stays bound");
    db_holds(
        MK_CHILD MK_PATH "wofi/ binding <Super>r",
        "wofi: and the shortcut is registered after the unbind, not before");

    /* ================================================================
     * 2b. fuzzel -- the fast launcher, and the one chord it must NOT take
     *
     * fuzzel is a wlr-layer-shell client with no fallback: on mutter it
     * prints "compositor is missing support for the Wayland layer surface
     * protocol" and exits without mapping a window. So on GNOME it installs
     * and configures, but leaves Super+R with wofi -- a shortcut pointing at
     * a binary that exits on sight is worse than no shortcut at all.
     * ================================================================ */
    fresh();
    on_desktop("i3", "i3");
    osr_sb_env(&sb, "OSR_THEME", "");
    osr_sb_env(&sb, "OSR_THEME_DIR", "");
    run_module("fuzzel");
    osr_assert_log(&sb, "apt-get install",
                   "fuzzel: the package is installed regardless of session");
    db_empty("fuzzel: no shortcut is registered off GNOME");
    osr_assert_absent(
        &sb, "home/.config/fuzzel/fuzzel.ini",
        "fuzzel: no theme layer is applied when no theme is resolved");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    osr_sb_env(&sb, "OSR_THEME", "xin");
    hs_path(&p, hs_text(&sb.osr_root), "themes/xin");
    osr_sb_env(&sb, "OSR_THEME_DIR", hs_text(&p));
    preset("org.gnome.shell.keybindings show-screen-recording-ui ['<Super>r']");
    run_module("fuzzel");
    osr_assert_true(
        strstr(gs(), "custom-keybindings") == NULL,
        "fuzzel: it registers NO custom shortcut under GNOME - Super+R "
        "stays wofi's, because fuzzel cannot open on mutter");
    db_holds(
        "org.gnome.shell.keybindings show-screen-recording-ui ['<Super>r']",
        "fuzzel: and it does not free the chord either, having no use for it");
    {
        char *ini;
        HStr inip;
        hs_init(&inip);
        hs_path(&inip, hs_text(&sb.root), "home/.config/fuzzel/fuzzel.ini");
        ini = h_slurp(hs_text(&inip));
        osr_assert_true(
            strstr(ini, "background=181818ff") != NULL,
            "fuzzel: the config carries the theme palette as fuzzel's RGBA, "
            "hash stripped by the _rgb placeholder");
        osr_assert_true(
            strstr(ini, "{{") == NULL,
            "fuzzel: and every placeholder in it is one this theme defines");
        free(ini);
        hs_free(&inip);
    }

    /* ================================================================
     * 2c. rofi -- the launcher that wins Super+R on GNOME
     *
     * rofi opens in ~100ms under mutter where wofi needs ~360ms with icons
     * off, so on GNOME it takes the chord. Taking it means REMOVING wofi's
     * custom shortcut, not merely unbinding a key: two custom shortcuts on
     * one chord is a state gsettings accepts and GNOME resolves arbitrarily.
     * The handoff goes both ways -- last launcher installed owns Super+R.
     * ================================================================ */
    fresh();
    on_desktop("i3", "i3");
    osr_sb_env(&sb, "OSR_THEME", "");
    osr_sb_env(&sb, "OSR_THEME_DIR", "");
    run_module("rofi");
    osr_assert_log(&sb, "apt-get install",
                   "rofi: the package is installed regardless of session");
    db_empty("rofi: no shortcut is registered off GNOME");

    /* The handoff. wofi holds Super+R and an unrelated shortcut holds its own
     * chord; after rofi only wofi's entry is gone, and its child keys with
     * it -- an orphaned name/binding/command would be inherited whole by the
     * next module to register that id. */
    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset(MK " custom-keybindings ['" MK_PATH "cliphist/', '" MK_PATH
              "wofi/']");
    preset(MK_CHILD MK_PATH "wofi/ binding <Super>r");
    preset(MK_CHILD MK_PATH
           "wofi/ command sh -c 'pkill wofi || wofi --show drun'");
    preset(MK_CHILD MK_PATH "cliphist/ binding <Super>v");
    run_module("rofi");
    db_holds(MK " custom-keybindings ['" MK_PATH "cliphist/', '" MK_PATH
                "rofi/']",
             "rofi: wofi's path is dropped from the list and rofi's appended");
    osr_assert_true(
        strstr(gs(), MK_PATH "wofi/ ") == NULL,
        "rofi: and wofi's child keys are reset, leaving no orphan behind");
    db_holds(MK_CHILD MK_PATH "cliphist/ binding <Super>v",
             "rofi: the unrelated shortcut is untouched");
    db_holds(MK_CHILD MK_PATH "rofi/ binding <Super>r",
             "rofi: rofi now holds Super+R");
    db_holds(
        "env -u WAYLAND_DISPLAY rofi -normal-window -show drun",
        "rofi: the command unsets WAYLAND_DISPLAY - rofi's Wayland backend "
        "needs wlr-layer-shell, which mutter does not implement, so the "
        "chord has to take the XWayland path - and -normal-window, because "
        "rofi's default override-redirect window is typed on only through an "
        "XGrabKeyboard that a focused native Wayland client never feeds");

    /* And back. Installing wofi afterwards reclaims the chord the same way,
     * so the rule is symmetric rather than rofi winning permanently. */
    run_module("wofi");
    db_holds(MK " custom-keybindings ['" MK_PATH "cliphist/', '" MK_PATH
                "wofi/']",
             "wofi: reinstalling it takes Super+R back off rofi");
    osr_assert_true(strstr(gs(), MK_PATH "rofi/ ") == NULL,
                    "wofi: and rofi's entry is removed, never left to collide");

    /* A rerun of the winner is a no-op: nothing to remove, nothing to add. */
    {
        int before = db_lines();
        run_module("wofi");
        osr_assert_true(
            db_lines() == before,
            "wofi: a second run adds no line - already-owned is not re-added");
    }

    /* ================================================================
     * 3. cliphist -- Super+V, the clipboard history
     * ================================================================ */
    osr_sb_env(&sb, "OSR_PKG", "dnf");
    osr_sb_env(&sb, "OSR_DISTRO", "fedora");
    osr_sb_env(&sb, "OSR_ID_LIKE", "");
    osr_sb_stub_body(&sb, "rpm",
                     "printf 'rpm %s\n' \"$*\" >>\"$LOG\"\nexit 1\n");
    fresh();
    on_desktop("i3", "i3");
    run_module("cliphist");
    osr_assert_log(
        &sb, "dnf install",
        "cliphist: the packages are installed regardless of session");
    db_empty("cliphist: no shortcut is registered off GNOME");
    osr_assert_true(
        strstr(osr_sb_capture_both(&sb), "GNOME autostart") == NULL,
        "cliphist: the GNOME autostart step is not even announced off GNOME");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    run_module("cliphist");
    {
        char *desk;
        HStr dp;
        hs_init(&dp);
        hs_path(&dp, hs_text(&sb.root),
                "home/.config/autostart/cliphist-store.desktop");
        desk = h_slurp(hs_text(&dp));
        /* GNOME has no `exec-once`, so the watcher that feeds the history has
         * to be an autostart entry -- without it every shortcut below opens an
         * empty list. */
        osr_assert_true(
            strstr(desk, "Cliphist Store") != NULL,
            "cliphist: a GNOME autostart entry is written for the store watcher");
        osr_assert_true(
            strstr(desk, "cliphist store") != NULL,
            "cliphist: and it runs the watcher that actually fills the history");
        osr_assert_true(
            strstr(desk, "NoDisplay=true") != NULL,
            "cliphist: the entry is hidden -- it is a daemon, not something the "
            "user should find in their applications list");
        free(desk);
        hs_free(&dp);
    }
    db_holds(MK_PATH "cliphist/", "cliphist: the shortcut path is registered");
    db_holds(MK_CHILD MK_PATH "cliphist/ name Clipboard History",
             "cliphist: the shortcut is named");
    db_holds(
        MK_CHILD MK_PATH "cliphist/ binding <Super>v",
        "cliphist: the chord is Super+V -- the Windows clipboard-history key");
    db_holds(MK_CHILD MK_PATH
             "cliphist/ command sh -c 'cliphist-wofi-img | wl-copy'",
             "cliphist: the pipe runs under sh -c, since GNOME runs no shell "
             "and would pass '|' to the picker as an argument");

    {
        int before = db_lines();
        run_module("cliphist");
        osr_assert_true(
            db_lines() == before,
            "cliphist: a rerun registers nothing a second time (§2)");
    }

    /* A machine riced before the sh -c fix: the broken command is replaced,
     * and a command the user wrote is left alone. */
    fresh();
    preset(MK " custom-keybindings ['" MK_PATH "cliphist/']");
    preset(MK_CHILD MK_PATH "cliphist/ command cliphist-wofi-img | wl-copy");
    run_module("cliphist");
    db_holds(MK_CHILD MK_PATH
             "cliphist/ command sh -c 'cliphist-wofi-img | wl-copy'",
             "cliphist: the old pipe without sh -c is upgraded on a rerun");
    osr_assert_true(strstr(gs(), "command cliphist-wofi-img") == NULL,
                    "cliphist: and the broken command is gone");
    fresh();
    preset(MK " custom-keybindings ['" MK_PATH "cliphist/']");
    preset(MK_CHILD MK_PATH "cliphist/ command my-picker");
    run_module("cliphist");
    db_holds(MK_CHILD MK_PATH "cliphist/ command my-picker",
             "cliphist: a command the user set is kept");

    /* Super+V is GNOME's message tray by default. */
    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset("org.gnome.shell.keybindings toggle-message-tray ['<Super>v']");
    run_module("cliphist");
    db_holds("org.gnome.shell.keybindings toggle-message-tray []",
             "cliphist: Super+V is taken away from the message tray first");
    db_holds(MK_CHILD MK_PATH "cliphist/ binding <Super>v",
             "cliphist: and the clipboard shortcut takes the freed chord");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    preset(MK " custom-keybindings ['" MK_PATH "custom0/']");
    run_module("cliphist");
    db_holds(MK " custom-keybindings ['" MK_PATH "custom0/', '" MK_PATH
                "cliphist/']",
             "cliphist: a shortcut somebody else registered is preserved (§5)");

    /* ================================================================
     * 4. gnome-panel -- the GNOME top bar as a status bar
     *
     * Two halves with different failure modes. The clock detail is gsettings
     * and lands here; the extensions need a Shell and the network, and this
     * sandbox has neither -- which is the case worth pinning, because a module
     * that gave up on the whole panel when extensions.gnome.org is unreachable
     * would silently leave the clock alone too.
     * ================================================================ */
    osr_sb_env(&sb, "OSR_PKG", "apt");
    osr_sb_env(&sb, "OSR_DISTRO", "ubuntu");
    fresh();
    on_desktop("i3", "i3");
    run_module("gnome-panel");
    db_empty("gnome-panel: no interface key is written off GNOME");
    osr_assert_true(
        strstr(osr_sb_capture_both(&sb), "Astra Monitor") == NULL,
        "gnome-panel: no extension is even attempted off GNOME -- there is no "
        "Shell there to load one");

    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    run_module("gnome-panel");
    db_holds(
        "org.gnome.desktop.interface clock-show-seconds true",
        "gnome-panel: the clock shows seconds -- the reason to watch a bar "
        "clock rather than ask the system");
    db_holds("org.gnome.desktop.interface clock-show-weekday true",
             "gnome-panel: and the weekday");
    db_holds("org.gnome.desktop.interface clock-show-date true",
             "gnome-panel: and the date");
    osr_assert_log(
        &sb, "apt-get install",
        "gnome-panel: lm_sensors/libgtop are installed -- without them the "
        "temperature and per-process modules have nothing to read");
    osr_assert_true(
        strstr(osr_sb_capture_both(&sb), "gnome-shell not found") != NULL,
        "gnome-panel: a box with no Shell binary reports the skipped extension "
        "instead of downloading a zip nothing will load");

    {
        int before = db_lines();
        run_module("gnome-panel");
        osr_assert_true(db_lines() == before,
                        "gnome-panel: a rerun writes no second value (§2)");
    }

    /* ================================================================
     * 5. theming -- a GNOME key that did not take is reported
     *
     * gsettings exits 0 on a write dconf then drops, so theming reads each
     * key back. This gsettings accepts every write and keeps none of them.
     * ================================================================ */
    osr_sb_stub_body(&sb, "gsettings",
                     "[ \"$1\" = get ] && echo \"'Adwaita'\"\nexit 0\n");
    osr_sb_env(&sb, "OSR_THEME", "gruvbox");
    hs_path(&p, hs_text(&sb.osr_root), "themes/gruvbox");
    osr_sb_env(&sb, "OSR_THEME_DIR", hs_text(&p));
    fresh();
    on_desktop("ubuntu:GNOME", "gnome");
    osr_sb_run_core(&sb, "module", "run", "--theme-only", "theming",
                    (const char *)NULL);
    osr_assert_true(
        strstr(osr_sb_capture_both(&sb), "gtk-theme did not take") != NULL,
        "theming: a gsettings key that reads back as something else is "
        "warned about, not taken on gsettings' exit status");

    hs_free(&p);
    osr_sb_free(&sb);
    return osr_finish();
}
