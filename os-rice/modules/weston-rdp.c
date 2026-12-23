/* modules/weston-rdp.c -- a Wayland desktop reachable over RDP on a box with no
 * screen: weston driving its rdp-backend, with the Plasma session (when
 * modules/plasma.c put one there) as its one fullscreen client.
 *
 * Weston, not the session's own compositor: RDP has to come from whatever
 * holds the pixels, and kwin has no RDP backend before Plasma 6's krdp. With
 * rdp-backend.so weston IS the remote desktop server, and the session is an
 * ordinary nested Wayland client under the kiosk shell.
 *
 * The session starts when the first client connects. The rdp backend builds
 * its wl_seat from the connecting client's keyboard and mouse, and kwin
 * segfaults on the seat it did not get (KWayland::Client::Seat::hasKeyboard),
 * so an autolaunched session is a crash loop. session.sh waits for a seat,
 * then execs the session; a disconnect ends it, and Restart=always puts the
 * box back to waiting.
 *
 * It listens on 127.0.0.1: the rdp backend authenticates nobody, so the way in
 * is an SSH tunnel (`ssh -L 3389:127.0.0.1:3389 <host>`), which is also the
 * encryption that matters, the TLS being a self-signed certificate made here.
 * RDP_ADDRESS in the seeded /etc/weston-rdp/weston-rdp.conf widens it, and
 * should come with something that checks a password.
 *
 * The units are systemd-only and need no logind session: RuntimeDirectory=
 * makes /run/weston-rdp, which is all XDG_RUNTIME_DIR has to be for a
 * compositor that owns no seat.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("weston-rdp", weston_rdp, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

#define RDP_DIR     "/etc/weston-rdp"
#define RDP_CRT     RDP_DIR "/tls.crt"
#define RDP_KEY     RDP_DIR "/tls.key"
#define RDP_INI     RDP_DIR "/weston.ini"
#define RDP_ENV     RDP_DIR "/weston-rdp.conf"
#define RDP_SESSION RDP_DIR "/session.sh"
#define RDP_SUNIT   "/etc/systemd/system/weston-rdp-session.service"
#define RDP_UNIT    "/etc/systemd/system/weston-rdp.service"

/* The knobs, seeded once and then the machine's (§5). */
static const char *const ENV_FILE =
    "# Read by weston-rdp.service. Seeded once by os-rice; yours after that.\n"
    "#\n"
    "# RDP_ADDRESS=0.0.0.0 exposes the desktop to the network, and the rdp\n"
    "# backend asks connecting clients for no password -- keep 127.0.0.1 and\n"
    "# reach it through `ssh -L 3389:127.0.0.1:3389 <host>` instead.\n"
    "RDP_ADDRESS=127.0.0.1\n"
    "RDP_PORT=3389\n"
    "RDP_WIDTH=1600\n"
    "RDP_HEIGHT=900\n";

/* The session starter: block until weston has a seat, then become the session.
 * `wayland-info` is the ask: it lists the compositor's globals, and wl_seat
 * appearing in them IS "a client has connected". Split into chunks because
 * C90 only promises 509 bytes per string literal and this script is three
 * times that; seed_session joins them. */
static const char *const SESSION_SH[] = {
    "#!/bin/sh\n"
    "# Written by os-rice (modules/weston-rdp.c) if it was not here.\n"
    "#\n"
    "# Run by weston-rdp-session.service, which starts with the compositor and\n"
    "# is expected to sit here waiting: weston's rdp backend builds its wl_seat\n"
    "# out of the connecting client's keyboard and mouse, so before anyone\n"
    "# connects there is no seat, and a Plasma session started then dies in\n"
    "# kwin dereferencing the seat it did not get.\n",

    ": \"${XDG_RUNTIME_DIR:=/run/weston-rdp}\"\n"
    "export XDG_RUNTIME_DIR\n"
    "while :; do\n"
    "    for sock in \"$XDG_RUNTIME_DIR\"/wayland-[0-9]*; do\n"
    "        [ -S \"$sock\" ] || continue\n"
    "        WAYLAND_DISPLAY=${sock##*/}\n"
    "        export WAYLAND_DISPLAY\n"
    "        break\n"
    "    done\n"
    "    [ -n \"${WAYLAND_DISPLAY:-}\" ] &&\n"
    "        wayland-info 2>/dev/null | grep -q \"interface: 'wl_seat'\" && break\n"
    "    sleep 2\n"
    "done\n",

    "# Let the connection settle before Plasma starts drawing into it.\n"
    "sleep 5\n"
    "\n"
    "# plasma_session, not startplasma-wayland: startplasma-wayland exists to\n"
    "# BE the top-level compositor and starts kwin with --xwayland, whose\n"
    "# Xwayland dies in mesa on this kind of box and hangs the startup behind\n"
    "# its splash. plasma_session assumes a compositor is already there, which\n"
    "# is exactly the situation, and brings up its own kwin under weston.\n",

    "# The environment startplasma-wayland would have exported is ours to set:\n"
    "# without QT_QPA_PLATFORM every Qt part of the session exits with 'no Qt\n"
    "# platform plugin could be initialized'.\n",

    "export QT_QPA_PLATFORM=wayland\n"
    "export XDG_CURRENT_DESKTOP=KDE\n"
    "export KDE_FULL_SESSION=true\n"
    "export XDG_SESSION_TYPE=wayland\n"
    "exec plasma_session\n"
};

/* seed_ini -- seed weston.ini for the RDP compositor, warning when there is
 * no Plasma session to show. Deliberately NO [autolaunch]: weston spawning
 * and watching the session takes the whole compositor down with a SIGSEGV
 * once Plasma is up under it, so the session is a unit of its own
 * (RDP_SUNIT) that connects to weston like any other client. */
static int seed_ini(void) {
    if (!file_exists("/usr/bin/plasma_session"))
        osr_warn("no plasma_session here - weston will come up empty; "
                 "run `osr module run plasma`, then rerun this module");
    return osr_seed_file_root(
        RDP_INI,
        "# Written by os-rice (modules/weston-rdp.c) if it was not here.\n"
        "# Ports and geometry live in " RDP_ENV ", not here: weston takes\n"
        "# those on the command line only.\n"
        "[core]\n"
        "backend=rdp-backend.so\n"
        "shell=kiosk-shell.so\n"
        "idle-time=0\n"
        "require-input=false\n"
        "\n"
        "[rdp]\n"
        "tls-cert=" RDP_CRT "\n"
        "tls-key=" RDP_KEY "\n"
        "\n");
}

/* make_cert -- a self-signed certificate for the rdp backend, which refuses to
 * start without one, readable by the session user. Generated once and never
 * regenerated: the client pins what it was shown the first time. */
static int make_cert(void) {
    char *argv[15];
    int ok;

    if (file_exists(RDP_KEY) && file_exists(RDP_CRT)) return 1;

    argv[0] = (char *)"openssl";
    argv[1] = (char *)"req";
    argv[2] = (char *)"-x509";
    argv[3] = (char *)"-newkey";
    argv[4] = (char *)"rsa:2048";
    argv[5] = (char *)"-nodes";
    argv[6] = (char *)"-keyout";
    argv[7] = (char *)RDP_KEY;
    argv[8] = (char *)"-out";
    argv[9] = (char *)RDP_CRT;
    argv[10] = (char *)"-days";
    argv[11] = (char *)"3650";
    argv[12] = (char *)"-subj";
    argv[13] = (char *)"/CN=weston-rdp";
    argv[14] = NULL;
    ok = osr_run_step_root("Generating the RDP TLS certificate", argv);

    /* weston reads the key as the session user, not as root. */
    argv[0] = (char *)"chown";
    argv[1] = (char *)osr_mod_user();
    argv[2] = (char *)RDP_KEY;
    argv[3] = (char *)RDP_CRT;
    argv[4] = NULL;
    (void)osr_run_root_quiet(argv);
    argv[0] = (char *)"chmod";
    argv[1] = (char *)"600";
    argv[2] = (char *)RDP_KEY;
    argv[3] = NULL;
    (void)osr_run_root_quiet(argv);
    return ok;
}

/* daemon_reload -- `systemctl daemon-reload` as root, quietly, so a unit
 * just written is the one systemd starts. */
static void daemon_reload(void) {
    char *argv[] = { (char *)"systemctl", (char *)"daemon-reload", NULL };
    (void)osr_run_root_quiet(argv);
}

/* write_unit -- write the compositor's unit, which this module owns and
 * rewrites every run (the tunables live in the seeded EnvironmentFile), and
 * reload systemd. Returns 1 when the unit was written. */
static int write_unit(void) {
    /* Over 40 lines: one unit file, with the reason for each odd line. */
    Str unit;
    int ok;

    str_init(&unit);
    str_addz(&unit,
             "# Written by os-rice (modules/weston-rdp.c). Edit " RDP_ENV "\n"
             "# for the address, port and geometry.\n"
             "[Unit]\n"
             "Description=Weston compositor serving RDP (os-rice)\n"
             "After=network.target\n"
             "\n"
             "[Service]\n"
             "Type=simple\n"
             "User=");
    str_addz(&unit, osr_mod_user());
    str_addz(&unit,
             "\n"
             "RuntimeDirectory=weston-rdp\n"
             "RuntimeDirectoryMode=0700\n"
             "Environment=XDG_RUNTIME_DIR=/run/weston-rdp\n"
             "Environment=XDG_SESSION_TYPE=wayland\n"
             /* llvmpipe through surfaceless EGL: without EGL weston picks its
              * pixman renderer, which segfaults compositing Plasma
              * (pixman_image_composite32 in the rdp repaint), and kwin's
              * Xwayland aborts in gallium without the same vars. */
             "Environment=LIBGL_ALWAYS_SOFTWARE=1\n"
             "Environment=GALLIUM_DRIVER=llvmpipe\n"
             "Environment=EGL_PLATFORM=surfaceless\n"
             "EnvironmentFile=" RDP_ENV "\n"
             /* Xwayland needs /tmp/.X11-unix, absent on a box that never ran
              * X; without it the session hangs on its splash. systemd's
              * x11.conf rule for it is a `D!` line, applied only under
              * --boot, so the unit makes it, with that rule's mode. */
             "ExecStartPre=+/usr/bin/mkdir -p -m 1777 /tmp/.X11-unix\n"
             "ExecStart=");
    str_addz(&unit,
             "weston --config=" RDP_INI
             " --backend=rdp-backend.so --renderer=gl"
             " --address=${RDP_ADDRESS} --port=${RDP_PORT}"
             " --width=${RDP_WIDTH} --height=${RDP_HEIGHT}\n"
             /* always, not on-failure: on a box whose only way in is this
              * service, a clean exit is still the machine disappearing. */
             "Restart=always\n"
             "RestartSec=3\n"
             "\n"
             "[Install]\n"
             "WantedBy=multi-user.target\n");
    ok = osr_write_root(RDP_UNIT, str_text(&unit));
    str_free(&unit);
    daemon_reload();
    return ok;
}

/* write_session_unit -- write the Plasma session's own unit (see seed_ini)
 * and reload systemd. Returns 1 when the unit was written. BindsTo ties it to
 * the compositor, so a restarted weston restarts it too. dbus-run-session is
 * needed: with no session bus Plasma cannot reach kded and ksmserver and
 * shows a grey screen. Restart=always returns it to waiting after a client
 * disconnects, without touching the listener. */
static int write_session_unit(void) {
    Str unit;
    int ok;

    str_init(&unit);
    str_addz(
        &unit,
        "# Written by os-rice (modules/weston-rdp.c).\n"
        "[Unit]\n"
        "Description=Plasma session on the Weston RDP compositor (os-rice)\n"
        "BindsTo=weston-rdp.service\n"
        "After=weston-rdp.service\n"
        "\n"
        "[Service]\n"
        "Type=simple\n"
        "User=");
    str_addz(&unit, osr_mod_user());
    str_addz(&unit, "\n"
                    "Environment=XDG_RUNTIME_DIR=/run/weston-rdp\n"
                    "Environment=XDG_SESSION_TYPE=wayland\n"
                    "ExecStart=");
    if (osr_have_cmd("dbus-run-session"))
        str_addz(&unit, "dbus-run-session -- ");
    str_addz(&unit, RDP_SESSION "\n"
                                "Restart=always\n"
                                "RestartSec=3\n"
                                "\n"
                                "[Install]\n"
                                "WantedBy=weston-rdp.service\n");
    ok = osr_write_root(RDP_SUNIT, str_text(&unit));
    str_free(&unit);
    daemon_reload();
    return ok;
}

/* seed_session -- seed session.sh from its chunks and make it executable. */
static void seed_session(void) {
    char *argv[] = { (char *)"chmod", (char *)"0755", (char *)RDP_SESSION,
                     NULL };
    Str session;
    size_t i;

    str_init(&session);
    for (i = 0; i < sizeof SESSION_SH / sizeof SESSION_SH[0]; i++)
        str_addz(&session, SESSION_SH[i]);
    if (osr_seed_file_root(RDP_SESSION, str_text(&session)))
        (void)osr_run_root_quiet(argv);
    str_free(&session);
}

int osrm_weston_rdp(void) {
    /* wayland-utils is not a nicety: session.sh asks `wayland-info` whether the
     * compositor has a seat yet, which is the whole start condition. */
    static const char *const pkgs[] = { "weston", "openssl", "dbus",
                                        "wayland-utils", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing the Weston RDP compositor", pkgs);

    (void)osr_mkdir_p_root(RDP_DIR);
    ok = make_cert() && ok;
    (void)osr_seed_file_root(RDP_ENV, ENV_FILE);
    seed_session();
    (void)seed_ini();

    /* The files above hold under any init; only starting weston at boot is
     * systemd's. */
    if (strcmp(osr_mod_init(), "systemd") != 0) {
        osr_warnf("init is %s, not systemd - " RDP_DIR
                  " is set up, but starting "
                  "weston at boot is yours to wire",
                  osr_mod_init());
        return ok;
    }
    ok = write_unit() && ok;
    ok = write_session_unit() && ok;
    if (!osr_service_enable("weston-rdp"))
        osr_warn("could not enable weston-rdp");
    if (!osr_service_enable("weston-rdp-session"))
        osr_warn("could not enable weston-rdp-session");
    osr_info("RDP is on 127.0.0.1:3389 - tunnel in with "
             "`ssh -L 3389:127.0.0.1:3389 <host>`");
    return ok;
}
