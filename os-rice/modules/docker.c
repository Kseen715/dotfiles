/* modules/docker.c -- Docker engine. Native-first: install the distro's
 * engine package (`docker.io` on Debian/Ubuntu, `moby-engine` on Fedora,
 * `docker` elsewhere - resolved by pkgmap), so it updates through the package
 * manager.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("docker", docker, OSR_POSIX, NOT_THEMABLE)

/* group_exists -- does group exist? shadow's getent where it exists,
 * /etc/group otherwise (busybox images ship neither getent nor groupadd). */
static int group_exists(const char *group) {
    char *argv[4];
    char *buf;
    size_t len, pos = 0, glen = strlen(group);
    Line line;
    int found = 0;

    if (osr_have_cmd("getent")) {
        argv[0] = (char *)"getent";
        argv[1] = (char *)"group";
        argv[2] = (char *)group;
        argv[3] = NULL;
        return osr_run_quiet(argv) == 0;
    }
    buf = slurp("/etc/group", &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line))
        found = line.len > glen && strncmp(line.start, group, glen) == 0
                && line.start[glen] == ':';
    free(buf);
    return found;
}

/* in_group -- is user a member of group, by `id -nG <user>`? */
static int in_group(const char *user, const char *group) {
    Str out;
    char *argv[4];
    const char *p;
    size_t glen = strlen(group);
    int found = 0;

    str_init(&out);
    argv[0] = (char *)"id";
    argv[1] = (char *)"-nG";
    argv[2] = (char *)user;
    argv[3] = NULL;
    p = osr_run_capture(argv, &out) ? str_text(&out) : "";
    while (*p != '\0' && !found) {
        const char *start = p;
        while (*p != '\0' && !is_space(*p)) p++;
        found = (size_t)(p - start) == glen && strncmp(start, group, glen) == 0;
        while (*p != '\0' && is_space(*p)) p++;
    }
    str_free(&out);
    return found;
}

/* create_docker_group -- add the docker group when it is missing, with
 * shadow's groupadd or busybox's addgroup, whichever exists. */
static void create_docker_group(void) {
    char *argv[3];

    if (group_exists("docker")) return;
    if (osr_have_cmd("groupadd"))
        argv[0] = (char *)"groupadd";
    else if (osr_have_cmd("addgroup"))
        argv[0] = (char *)"addgroup";
    else
        return;
    argv[1] = (char *)"docker";
    argv[2] = NULL;
    osr_run_step_root("Creating docker group", argv);
}

/* join_docker_group -- add user to the docker group, so it reaches the
 * socket without sudo, with usermod or busybox's addgroup; a member already
 * is a skip. */
static void join_docker_group(const char *user) {
    Str desc;
    char *argv[5];

    if (in_group(user, "docker")) {
        osr_infof("%s already in docker group - skipping", user);
        return;
    }
    if (osr_have_cmd("usermod")) {
        argv[0] = (char *)"usermod";
        argv[1] = (char *)"-aG";
        argv[2] = (char *)"docker";
        argv[3] = (char *)user;
        argv[4] = NULL;
    } else if (osr_have_cmd("addgroup")) {
        argv[0] = (char *)"addgroup";
        argv[1] = (char *)user;
        argv[2] = (char *)"docker";
        argv[3] = NULL;
    } else {
        return;
    }
    str_init(&desc);
    str_addzz(&desc, "Adding ", user, " to docker group", (const char *)NULL);
    osr_run_step_root(str_text(&desc), argv);
    osr_warn(
        "docker group change takes effect on next login (or run: newgrp docker)");
    str_free(&desc);
}

int osrm_docker(void) {
    static const char *const pkgs[] = { "docker", NULL };
    const char *user = osr_mod_user();
    int ok;

    ok = osr_pkg_install_step("Installing Docker", pkgs);

    create_docker_group();
    /* root-for-root needs no membership. */
    if (*user != '\0' && strcmp(user, "root") != 0) join_docker_group(user);

    /* In a container (no real init, no cgroups) dockerd cannot start: the
     * daemon is a real-init concern (§9), not an install error. */
    if (!osr_service_enable("docker"))
        osr_warn("could not enable docker service (needs a real init)");
    return ok;
}
