/* test/unit_c/install_test.c -- the runner: `osr install`, and the manifest it
 * runs.
 *
 * This is the orchestration everything else hangs off. It parses the option
 * loop, reads a rice.list, resolves the user and the theme, checks the
 * preconditions, runs the modules in order, and writes the state at the end.
 *
 * THE MANIFEST IS HAND-WRITTEN, AND THAT IS THE POINT (Decisions: no TOML). A
 * newline list with `#` comments is more readable than a table and free to
 * parse -- but only if the parser survives what people actually type. So the
 * fixture rice below is deliberately hostile: comments in every position,
 * tabs, trailing whitespace, blank lines, `theme:`/`themes:`/`require:`
 * directives mixed in with module names, and a last line with no newline. A
 * directive that leaked into the module list would try to install a module
 * called `theme:`; a module lost to a stray tab would silently not run.
 *
 * ORDER IS THE DEPENDENCY GRAPH (Decisions: no auto-resolved DAG). The
 * manifest's order is the order modules run in, so the step counter and the
 * sequence below are asserting the one guarantee a rice author has.
 *
 * Hermetic: a fixture tree of rices, a sandbox $HOME resolved through a
 * fixture passwd file, and $PATH reduced to stubs -- so the modules (real
 * one-package ones) install nothing and the runner never touches the real
 * home of whoever runs the suite.
 */
#define _XOPEN_SOURCE 700 /* posix_openpt, for run_tty */
#include "../harness.c"

#include <fcntl.h>
#include <signal.h>

static OsrSandbox sb;

/* at -- the absolute path of a sandbox file. */
static const char *at(const char *rel) { return osr_sb_at(&sb, rel); }

/* run -- `install.sh <args>`, the shim people actually type, out of a fixture
 * tree rather than the real one. Up to five arguments, NULL for the unused,
 * which is every shape the option loop is exercised with below. */
static int run(const char *a, const char *b, const char *c, const char *d,
               const char *e) {
    char *argv[8];
    int n = 0;
    HStr script;
    int rc;

    hs_init(&script);
    hs_path(&script, hs_text(&sb.root), "tree/install.sh");
    argv[n++] = (char *)"/bin/sh";
    argv[n++] = (char *)hs_text(&script);
    if (a != NULL) argv[n++] = (char *)a;
    if (b != NULL) argv[n++] = (char *)b;
    if (c != NULL) argv[n++] = (char *)c;
    if (d != NULL) argv[n++] = (char *)d;
    if (e != NULL) argv[n++] = (char *)e;
    argv[n] = NULL;

    osr_sb_rm(&sb, "home");
    osr_sb_mkdir(&sb, "home");
    osr_sb_reset(&sb);
    rc = h_run(&sb, argv);
    hs_free(&script);
    return rc;
}

/* tty_answer -- what run_tty types when the run asks a [y/N] question. */
static const char *tty_answer = NULL;

/* run_tty -- run() with stdout on a pseudo-terminal, the one place the board
 * is up; what the terminal received is the capture. No controlling terminal
 * (setsid, O_NOCTTY), so nothing in the run can reach the suite's own. When
 * interrupt_at is not NULL, the run's whole process group gets SIGINT once
 * that text has been painted, as a Ctrl-C would. */
static int run_tty(const char *a, const char *b, const char *c,
                   const char *interrupt_at) {
    /* Over 40 lines: the pty, the child, and the read loop that drains it. */
    char *argv[6];
    char buf[4096];
    int n = 0, master, status, sent = 0;
    ssize_t got;
    HStr seen;
    pid_t pid;
    FILE *out;
    HStr script;

    hs_init(&script);
    hs_path(&script, hs_text(&sb.root), "tree/install.sh");
    argv[n++] = (char *)"/bin/sh";
    argv[n++] = (char *)hs_text(&script);
    if (a != NULL) argv[n++] = (char *)a;
    if (b != NULL) argv[n++] = (char *)b;
    if (c != NULL) argv[n++] = (char *)c;
    argv[n] = NULL;
    osr_sb_rm(&sb, "home");
    osr_sb_mkdir(&sb, "home");
    osr_sb_reset(&sb);

    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0)
        osr_fail("run_tty", "no pseudo-terminal");
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0) osr_fail("run_tty", "fork");
    if (pid == 0) {
        int slave;
        setsid();
        slave = open(ptsname(master), O_RDWR | O_NOCTTY);
        if (slave < 0) _exit(127);
        /* stdin too, as a terminal would: what a command under the board
         * reads instead of it is part of what is checked. */
        dup2(slave, 0);
        dup2(slave, 1);
        close(slave);
        close(master);
        if (freopen(hs_text(&sb.err), "wb", stderr) == NULL) _exit(127);
        execve(argv[0], argv, sb.env);
        _exit(127);
    }
    out = fopen(hs_text(&sb.out), "wb");
    if (out == NULL) osr_fail("run_tty", hs_text(&sb.out));
    hs_init(&seen);
    /* EIO, not 0, is how a pty says the last writer closed it. */
    while ((got = read(master, buf, sizeof(buf) - 1)) != 0) {
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) break;
        fwrite(buf, 1, (size_t)got, out);
        buf[got] = '\0';
        hs_add(&seen, buf);
        if (tty_answer != NULL && !sent
            && strstr(hs_text(&seen), "[y/N]") != NULL) {
            if (write(master, tty_answer, strlen(tty_answer)) < 0)
                osr_fail("run_tty", "write");
            sent = 1;
        }
        if (interrupt_at != NULL && !sent
            && strstr(hs_text(&seen), interrupt_at) != NULL) {
            kill(-pid, SIGINT); /* setsid made the child its group's leader */
            sent = 1;
        }
    }
    hs_free(&seen);
    fclose(out);
    close(master);
    hs_free(&script);
    if (waitpid(pid, &status, 0) < 0) osr_fail("run_tty", "waitpid");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* settled_warn -- did a module settle with row right under its line: the
 * settled line is the one with a time ("<digit>s") at its end, which a live
 * frame's module line never has. */
static int settled_warn(const char *row) {
    const char *p = osr_sb_capture(&sb);
    HStr tail;
    int found = 0;

    hs_init(&tail);
    hs_add(&tail, "s\033[K\r\n\r    => ");
    hs_add(&tail, row);
    while ((p = strstr(p, hs_text(&tail))) != NULL && !found) {
        if (p > osr_sb_capture(&sb) && p[-1] >= '0' && p[-1] <= '9') found = 1;
        p++;
    }
    hs_free(&tail);
    return found;
}

/* said -- assert the last run's output contains needle. */
static void said(const char *needle, const char *label) {
    osr_assert_true(strstr(osr_sb_capture_both(&sb), needle) != NULL, label);
}

/* quiet_about -- assert the last run's output does not contain needle. */
static void quiet_about(const char *needle, const char *label) {
    osr_assert_true(strstr(osr_sb_capture_both(&sb), needle) == NULL, label);
}

/* logged -- how many log lines start with command. */
static int logged(const char *command) {
    const char *p = osr_sb_log(&sb);
    int count = 0;

    while (p != NULL && *p != '\0') {
        if (strncmp(p, command, strlen(command)) == 0) count++;
        p = strchr(p, '\n');
        if (p != NULL) p++;
    }
    return count;
}

/* order -- did `first` appear before `second` in the run's output? */
static int order(const char *first, const char *second) {
    const char *out = osr_sb_capture_both(&sb);
    const char *a = strstr(out, first);
    const char *b = strstr(out, second);
    return a != NULL && b != NULL && a < b;
}

int main(void) {
    /* Over 40 lines: one scenario after another over a shared sandbox. */
    HStr p;

    osr_sb_init(&sb);
    hs_init(&p);

    /* --- the fixture tree ---------------------------------------------
     *
     * install.sh and osr are copied rather than symlinked because install.sh
     * delegates to ./osr, which is where the single build/osr resolution
     * lives -- the shim would otherwise exec into nothing. */
    osr_sb_mkdir(&sb, "tree/rices/demo");
    osr_sb_mkdir(&sb, "tree/rices/broken");
    {
        static const struct {
            const char *from;
            const char *to;
        } copies[] = { { "install.sh", "tree/install.sh" },
                       { "osr", "tree/osr" } };
        size_t i;
        for (i = 0; i < sizeof(copies) / sizeof(copies[0]); i++) {
            HStr src;
            char *text;
            hs_init(&src);
            hs_path(&src, hs_text(&sb.osr_root), copies[i].from);
            text = h_slurp(hs_text(&src));
            osr_sb_write(&sb, copies[i].to, text, 0755);
            free(text);
            hs_free(&src);
        }
    }
    {
        /* lib/, build/ and themes/ are the real ones: what is being exercised
         * is the runner, not a reimplementation of the tree. */
        static const struct {
            const char *target;
            const char *link;
        } links[] = { { "lib", "tree/lib" },
                      { "build", "tree/build" },
                      { "themes", "tree/themes" } };
        size_t i;
        for (i = 0; i < sizeof(links) / sizeof(links[0]); i++) {
            HStr t, l;
            hs_init(&t);
            hs_init(&l);
            hs_path(&t, hs_text(&sb.osr_root), links[i].target);
            hs_path(&l, hs_text(&sb.root), links[i].link);
            unlink(hs_text(&l));
            if (symlink(hs_text(&t), hs_text(&l)) != 0)
                osr_fail("fixture: symlink", hs_text(&l));
            hs_free(&t);
            hs_free(&l);
        }
    }

    /* The hostile manifest. Every line here is a shape somebody has typed.
     * The require: predicates are ones every host satisfies, so the run
     * reaches the modules rather than stopping in preflight -- which
     * predicate FAILS is preflight_test.c's question, not this one. */
    osr_sb_write(&sb, "tree/rices/demo/rice.list",
                 "# the demo rice\n"
                 "theme: nord\n"
                 "themes: nord xin\n"
                 "\n"
                 "htop   \n"
                 "\t ncdu\t\n"
                 "require: cmd:sh\n"
                 "inxi # trailing comment\n"
                 "#full comment\n"
                 "require: cmd:sed\n"
                 "zip",
                 0644);
    osr_sb_write(&sb, "tree/rices/partly/rice.list", "telegram\nhtop\n", 0644);
    /* A rice directory with no rice.list in it. */
    osr_sb_write(&sb, "tree/rices/broken/nothing-here", "htop\n", 0644);

    /* The account being riced is resolved through a fixture passwd file, so
     * the runner cannot reach the real home of whoever runs the suite. */
    {
        HStr line;
        hs_init(&line);
        hs_add(&line, "tester:x:1000:1000::");
        hs_add(&line, hs_text(&sb.home));
        hs_add(&line, ":/bin/sh\n");
        osr_sb_write(&sb, "etc/passwd", hs_text(&line), 0644);
        hs_free(&line);
    }
    /* The modules are real one-package ones: the package manager says
     * "not installed" and then installs nothing. */
    osr_sb_stub(&sb, "dpkg", 1);
    osr_sb_stub(&sb, "apt-get", 0);
    osr_sb_env(&sb, "OSR_PASSWD_FILE", at("etc/passwd"));
    osr_sb_env(&sb, "OSR_SHELLS_FILE", at("etc/shells"));
    osr_sb_env(&sb, "USER", "tester");
    osr_sb_env(&sb, "SUDO_USER", "");
    /* The runner resolves everything else itself, so nothing is pre-set. */
    osr_sb_env(&sb, "OSR_ROOT", "");
    osr_sb_env(&sb, "OSR_LIB", "");
    osr_sb_env(&sb, "OSR_HOME", "");

    /* ================================================================
     * 1. The listings and the help
     * ================================================================ */
    osr_assert_rc(run("--help", NULL, NULL, NULL, NULL), 0, "--help exits 0");
    said("Usage:", "--help prints its usage");
    osr_assert_rc(run("-h", NULL, NULL, NULL, NULL), 0, "-h is the same");
    said("Usage:", "-h prints the same usage");

    osr_assert_rc(run("--list", NULL, NULL, NULL, NULL), 0, "--list exits 0");
    said("demo", "--list names the rices in the tree");
    quiet_about(
        "broken",
        "--list names only directories that carry a rice.list -- a directory "
        "without one is not a rice yet, and offering it would mean offering "
        "something that cannot install");

    osr_assert_rc(run("--list-themes", NULL, NULL, NULL, NULL), 0,
                  "--list-themes exits 0");
    said("nord", "--list-themes names the themes");

    osr_assert_rc(run("--list-modules", NULL, NULL, NULL, NULL), 0,
                  "--list-modules exits 0");
    said("fastfetch", "--list-modules names the registry's modules");

    /* ================================================================
     * 2. Every error path
     *
     * All of these are user input, so all of them have to say what was wrong
     * rather than fall through into an install.
     * ================================================================ */
    osr_assert_true(run("--nope", NULL, NULL, NULL, NULL) != 0,
                    "an unknown option fails");
    said("--nope", "and names the option");
    osr_assert_true(run("-x", NULL, NULL, NULL, NULL) != 0,
                    "an unknown short option fails");
    osr_assert_true(run(NULL, NULL, NULL, NULL, NULL) != 0,
                    "no rice at all fails rather than picking one");
    osr_assert_true(run("demo", "other", NULL, NULL, NULL) != 0,
                    "two rices fails -- a run installs one rice, and guessing "
                    "which would be worse than asking");
    osr_assert_true(run("nosuchrice", NULL, NULL, NULL, NULL) != 0,
                    "a rice that does not exist fails");
    osr_assert_true(run("broken", NULL, NULL, NULL, NULL) != 0,
                    "a rice directory with no rice.list fails");
    osr_assert_true(run("--module", NULL, NULL, NULL, NULL) != 0,
                    "--module with no module names fails");
    osr_assert_true(run("--module", "nosuchmodule", NULL, NULL, NULL) != 0,
                    "--module with a module that does not exist fails");

    /* An option that takes an operand, given none. */
    osr_assert_rc(run("--user", NULL, NULL, NULL, NULL), 1,
                  "an option missing its operand exits 1");
    said("user needs a name", "and says which option was missing what");

    /* ================================================================
     * 3. A whole run, and the manifest it parsed
     * ================================================================ */
    osr_assert_rc(run("demo", NULL, NULL, NULL, NULL), 0,
                  "a plain rice install succeeds");

    said("Installing htop", "manifest: the first module ran");
    said("Installing ncdu",
         "manifest: and the one written with a leading tab and a trailing tab");
    said("Installing inxi",
         "manifest: and the one with a trailing comment after its name");
    said("Installing zip",
         "manifest: and the last line, which has no trailing newline at all");
    quiet_about("Installing Celluloid",
                "manifest: a rice runs ONLY its own modules");

    quiet_about("module: theme",
                "manifest: `theme:` is a directive, not a module named theme:");
    quiet_about("module: themes", "manifest: nor is `themes:`");
    said("require cmd:sh", "manifest: a require: line reaches preflight");
    said("require cmd:sed", "manifest: and so does the second one");

    osr_assert_true(
        order("module: htop", "module: ncdu")
            && order("module: ncdu", "module: inxi")
            && order("module: inxi", "module: zip"),
        "manifest: the modules run in the order the manifest lists them");

    said("[01/04] module: htop",
         "the step counter counts the modules the manifest yielded, so a "
         "directive that leaked in would show up as a wrong total");
    said("theme: nord",
         "the rice's own `theme:` line is the default when none is asked for");

    /* A module this machine cannot run changes nothing, so the rice goes on
     * without it; asked for by name, it is an error. */
    osr_sb_env(&sb, "OSR_GLIBC", "2.17");
    osr_assert_rc(run("partly", NULL, NULL, NULL, NULL), 0,
                  "needs: a rice survives a module this machine cannot run");
    said("telegram needs", "needs: the module says what is missing");
    said("Installing htop", "needs: and the next module still runs");
    said("skipped, see above: telegram",
         "needs: the last line names it, instead of claiming everything");
    osr_assert_rc(run("--module", "telegram", NULL, NULL, NULL), 1,
                  "needs: the same module asked for by name fails");
    {
        HStr osr;
        char *argv[] = { NULL, (char *)"module", (char *)"needs",
                         (char *)"telegram", NULL };

        hs_init(&osr);
        hs_path(&osr, hs_text(&sb.root), "tree/osr");
        argv[0] = (char *)hs_text(&osr);
        osr_sb_reset(&sb);
        osr_assert_rc(h_run(&sb, argv), 0,
                      "needs: `osr module needs` asks, and installs nothing");
        said("telegram  NOK  glibc >= 2.28 (2.17 here)",
             "needs: and answers for the module named");
        hs_free(&osr);
    }
    osr_sb_env(&sb, "OSR_GLIBC", "");
    osr_assert_rc(run("demo", NULL, NULL, NULL, NULL), 0,
                  "and the plain rice installs again");

    /* The state is written at the end, and it records both axes. */
    {
        HStr st;
        char *text;
        hs_init(&st);
        hs_path(&st, hs_text(&sb.root), "home/.config/osr/state.yaml");
        text = h_slurp(hs_text(&st));
        osr_assert_true(strstr(text, "rice: \"demo\"") != NULL,
                        "the run records which rice was installed");
        osr_assert_true(
            strstr(text, "theme: \"") != NULL,
            "and which theme, so a later `osr apply theme` has somewhere to "
            "start from");
        free(text);
        hs_free(&st);
    }

    /* `osr` on PATH. The callers that spell it as a bare command -- i3
     * bindings, proteus (`osr theme {}`), a .desktop entry -- have no login
     * shell to find the checkout with, and before this the picker died with
     * "osr: No such file or directory" and looked like a broken keybinding.
     *
     * /usr/local/bin, not ~/.local/bin: the latter is on PATH only where the
     * zsh and xprofile layers put it, which would make the harness's own front
     * end depend on two of its modules having been installed first. Root-owned
     * for the same reason every system path is -- a shim on every user's PATH
     * that any user can rewrite is an escalation.
     *
     * A shim, never a symlink: the launcher finds its tree from `dirname $0`,
     * so a symlinked $0 lands in a directory with no lib/ beside it, which is
     * exactly the signal it reads as "detached" -- it would clone a second
     * copy of the repo and drive that instead of this checkout. Hence the
     * refutation as well as the assertion. */
    {
        osr_assert_log(
            &sb, "sudo tee /usr/local/bin/osr",
            "the run puts `osr` itself on PATH, at a system path every shell "
            "and every session already has -- not only the ones os-rice's own "
            "shell layers have been installed into");
        osr_refute_log(
            &sb, "ln -s",
            "and writes a shim rather than symlinking the launcher, which "
            "would give it a $0 outside the tree and make it clone a second "
            "copy of the repo to drive");
    }

    /* ================================================================
     * 4. The option loop
     *
     * No probe into the runner's variables: what it parsed is visible in what
     * it then did, which is the thing that actually matters.
     * ================================================================ */
    osr_assert_rc(run("--user", "tester", "--theme", "xin", "demo"), 0,
                  "every option together parses");
    said("theme: xin", "--theme overrides the rice's own default");

    osr_assert_rc(run("demo", "--user", "tester", "--verbose", NULL), 0,
                  "options AFTER the rice name parse too -- people type them "
                  "in that order and a loop that stopped at the first operand "
                  "would silently ignore them");

    osr_assert_rc(run("--module", "htop", "ncdu", NULL, NULL), 0,
                  "--module runs a list of modules with no rice at all");
    said("Installing htop", "--module: the named modules run");
    said("Installing ncdu", "--module: both of them");
    quiet_about(
        "Installing inxi",
        "--module: and nothing else -- this is the verb for reinstalling one "
        "thing without touching the rest of a box");

    osr_assert_rc(run("--theme-only", "--theme", "nord", "--no-reload", NULL),
                  0, "--theme-only runs with no rice named");
    quiet_about(
        "Installing",
        "--theme-only installs nothing -- it is the same engine with every "
        "mutating verb neutralised");

    /* ================================================================
     * 5. switch is the same engine, with a different closing line
     * ================================================================ */
    osr_sb_env(&sb, "OSR_MODE", "switch");
    osr_assert_rc(run("demo", NULL, NULL, NULL, NULL), 0, "a switch succeeds");
    said("switched to rice",
         "switch: the closing line says a switch happened rather than an "
         "install -- packages are accreted and only the theme layers are "
         "replaced, and telling the user otherwise would be a lie");
    said("Installing htop",
         "switch: and it is the same engine underneath -- the modules run");
    osr_sb_env(&sb, "OSR_MODE", "");

    /* ================================================================
     * 6. A module that fails ends the run with where it stopped
     * ================================================================ */
    osr_sb_stub(&sb, "apt-get", 1);
    osr_assert_rc(run("--module", "htop", NULL, NULL, NULL), 1,
                  "a failing module fails the run");
    said("stopped at [01/01] module htop; full log: ",
         "the run names the step it stopped at and points at the full log");
    said("run the same command again",
         "and says that rerunning is the way on (§2)");
    osr_sb_stub(&sb, "apt-get", 0);
    osr_assert_rc(run("--module", "htop", NULL, NULL, NULL), 0,
                  "the same run succeeds again once the cause is gone");
    quiet_about("stopped at", "and a run that succeeds says nothing of it");

    /* ================================================================
     * 7. On a terminal, the board
     *
     * Everything above ran with stdout on a file, which is the plain form a
     * log and a grep rely on. On a terminal the same run is one repainted
     * block, and each finished module settles above it as one line.
     * ================================================================ */
    osr_sb_env(&sb, "OSR_LOG", at("run.log"));
    osr_sb_env(&sb, "COLUMNS", "80");
    osr_sb_env(&sb, "OSR_VERBOSE", "");
    osr_sb_env(&sb, "TERM", "dumb");
    osr_assert_rc(run_tty("--module", "htop", NULL, NULL), 0,
                  "board: TERM=dumb on a terminal still runs");
    quiet_about("\033[", "board: but plain, since a dumb terminal moves no "
                         "cursor to repaint a block with");
    osr_sb_env(&sb, "TERM", "xterm");
    osr_assert_rc(run_tty("--module", "htop", "ncdu", NULL), 0,
                  "board: a run on a terminal succeeds");
    said(" => [1/2] htop", "board: a finished module settles as its line");
    said(" => [2/2] ncdu", "board: and so does the next one");
    said("[+] module(s) installed",
         "board: the closing line is the board's own, with its time");
    quiet_about("[01/02] module: htop",
                "board: the plain step line is not printed beside it");
    said("\033[?25h", "board: the cursor is given back at the end");
    {
        char *log = h_slurp(at("run.log"));
        osr_assert_true(strstr(log, "[01/02] module: htop") != NULL,
                        "board: the run log still has every line the board "
                        "stopped showing, in the plain form");
        osr_assert_true(strstr(log, "[DONE]") != NULL,
                        "board: and the closing one");
        free(log);
    }

    osr_sb_stub(&sb, "apt-get", 1);
    osr_assert_rc(run_tty("--module", "htop", NULL, NULL), 1,
                  "board: a failing module fails the run on a terminal too");
    said("    => ERROR ",
         "board: the failed step stays on screen, under its module");
    said(" > ", "board: with the tail of its output framed below it");
    said("stopped at [01/01] module htop",
         "board: and the hint after it, once the board is down");
    said("\033[?25h", "board: the cursor is given back after a failure too");
    osr_sb_stub(&sb, "apt-get", 0);

    /* A warning stays: under its module once the module settles, and again
     * at the end. With no lscpu the vendor is unknown, which this module
     * warns about and carries on from. */
    osr_sb_stub(&sb, "lscpu", 0);
    osr_assert_rc(run_tty("--module", "cpu-microcodes", NULL, NULL), 0,
                  "board: a module that warns still succeeds");
    osr_assert_true(settled_warn("WARN unknown CPU vendor"),
                    "board: its warning stays under the module's settled line, "
                    "where the rows that only said what it was doing are gone");
    said("WARN cpu-microcodes: unknown CPU vendor",
         "board: and the closing lines repeat it, with the module's name");

    /* Ctrl-C while the cursor is hidden gives it back: the board's handler
     * shows it, then the signal ends the run as it would have. */
    osr_sb_real(&sb, "sleep");
    osr_sb_stub_body(&sb, "apt-get", "sleep 5\n");
    run_tty("--module", "htop", NULL, "[+] ");
    {
        const char *out = osr_sb_capture(&sb);
        const char *hid = strstr(out, "\033[?25l");
        const char *shown = hid != NULL ? strstr(hid, "\033[?25h") : NULL;
        osr_assert_true(hid != NULL && shown != NULL,
                        "board: an interrupt gives the hidden cursor back");
    }
    osr_sb_stub(&sb, "apt-get", 0);

    /* A command the module runs itself, outside a step, under the board: its
     * output goes to the run log, and it reads /dev/null, never the
     * terminal, since a prompt in the run log is one nobody sees ask. ufw's
     * first policy is three such commands. */
    osr_sb_stub_body(&sb, "ufw",
                     "echo ufw-ran\n"
                     "if [ -t 0 ]; then echo STDIN-IS-A-TTY; fi\n");
    osr_sb_write(&sb, "run.log", "", 0644);
    osr_assert_rc(run_tty("--module", "ufw", NULL, NULL), 0,
                  "board: a module running its own commands succeeds");
    quiet_about("ufw-ran", "board: their output is not written over it");
    {
        char *log = h_slurp(at("run.log"));
        osr_assert_true(strstr(log, "ufw-ran") != NULL,
                        "board: it is in the run log instead");
        osr_assert_true(strstr(log, "STDIN-IS-A-TTY") == NULL,
                        "board: and none of them had the terminal on stdin");
        free(log);
    }
    /* Each module runs in a process of its own under the board, and one
     * refresh of the index still does for all of them. */
    osr_sb_stub(&sb, "apt-get", 0);
    osr_assert_rc(run_tty("--module", "htop", "ncdu", NULL), 0,
                  "refresh: two modules install");
    osr_assert_true(
        logged("apt-get update") == 1,
        "refresh: the index is refreshed once, not once per module");

    /* Arch: the full upgrade is the user's to agree to, before anything. */
    osr_sb_rm(&sb, "bin/apt-get");
    osr_sb_write(&sb, "pacman-sync/core.db", "", 0644);
    osr_sb_stub_body(&sb, "pacman",
                     "case \"$1\" in -Q|-Si) exit 1 ;; esac\n"
                     "printf 'pacman %s\\n' \"$*\" >>\"$LOG\"\n");
    tty_answer = "\n";
    run_tty("--module", "htop", NULL, NULL);
    said("archlinux.org/news", "upgrade: the question says what to read first");
    osr_refute_log(&sb, "-Sy", "upgrade: Enter means no");
    osr_assert_log(&sb, "pacman -S --needed", "upgrade: and it still installs");
    tty_answer = "y\n";
    run_tty("--module", "htop", "ncdu", NULL);
    osr_assert_log(&sb, "pacman -Syu --noconfirm", "upgrade: y upgrades");
    osr_assert_true(logged("pacman -Syu") == 1,
                    "upgrade: once for the whole run");
    tty_answer = NULL;
    osr_sb_env(&sb, "OSR_LOG", "");
    osr_sb_env(&sb, "COLUMNS", "");
    osr_sb_env(&sb, "OSR_VERBOSE", "1");
    osr_sb_env(&sb, "TERM", "dumb");

    hs_free(&p);
    osr_sb_free(&sb);
    return osr_finish();
}
