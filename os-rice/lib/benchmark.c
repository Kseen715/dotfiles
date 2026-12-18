/* lib/benchmark.c -- `osr benchmark cpu`: throughput, power and thermals, in
 * as few lines of output as the numbers allow.
 *
 * A command of its own rather than a flag on `osr undervolt`: measuring a
 * machine is useful without tuning it, and the undervolt perf gate consumes
 * the same numbers. The default output is short because the common case is a
 * glance; --verbose and --json are the long forms.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "common.h"
#include "cmds.h"
#include "bench/bench.h"

/* BENCH_EXIT_DEPS -- "the tools are not here". The `osr` launcher acts on it:
 * it installs the module and runs us again, so this command knows what is
 * required and the launcher how to get it. */
#define BENCH_EXIT_DEPS 3

/* usage -- the `osr benchmark` help, on stderr; returns 2. */
static int usage(void) {
    fputs("usage: osr benchmark cpu [options]\n", stderr);
    fputs("       osr benchmark sensors\n\n", stderr);
    fputs("  --seconds N     per-phase duration (default 20)\n", stderr);
    fputs("  --json          machine-readable output\n", stderr);
    fputs("  --verbose       let the workload's own output through\n", stderr);
    fputs("  --save NAME     store the result as a named baseline\n", stderr);
    fputs("  --compare NAME  print the delta against a stored baseline\n",
          stderr);
    fputs("  --install-deps  install the optional tools too, before running\n",
          stderr);
    fputs(
        "\nMeasures single-core and all-core throughput, package power under\n",
        stderr);
    fputs("load and at idle, peak temperature and peak clock. Power needs a\n",
          stderr);
    fputs("RAPL, hwmon or battery sensor; without one the rest still works.\n",
          stderr);
    fputs(
        "\nThe workload (stress-ng) is installed automatically when missing.\n",
        stderr);
    fputs(
        "--install-deps additionally pulls in the optional cross-check tools\n",
        stderr);
    fputs("(lm_sensors, turbostat/perf), which nothing here calls.\n", stderr);
    fputs(
        "\n`osr benchmark sensors` reports which power and temperature sources\n",
        stderr);
    fputs("this machine has, and what to do about the ones it does not.\n",
          stderr);
    return 2;
}

/* --- the baseline store --------------------------------------------------- */

/* store_dir -- append the baseline directory, beside the undervolt journal;
 * $OSR_BENCH_DIR overrides it so a test never touches the real one. */
static void store_dir(Str *out) {
    str_addz(out, env_str("OSR_BENCH_DIR", "/var/lib/osr/bench"));
}

/* safe_name -- append name with every byte that could climb out of the
 * directory replaced by '-': a label is not worth failing a run over. */
static void safe_name(Str *out, const char *name) {
    for (; *name; name++) {
        char c = *name;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                 || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        str_addc(out, ok ? c : '-');
    }
}

/* store_path -- append the file a baseline of that name is kept in. */
static void store_path(Str *out, const char *name) {
    store_dir(out);
    str_addc(out, '/');
    safe_name(out, name);
    str_addz(out, ".json");
}

/* save_baseline -- write r as the named baseline and say where; 1 on success,
 * else a warning and 0. */
static int save_baseline(const BenchResult *r, const char *name) {
    Str dir, path, json;
    FILE *f;
    int ok = 0;

    str_initv(&dir, &path, &json, (Str *)NULL);
    store_dir(&dir);
    store_path(&path, name);

    if (osr_mkdir_parents(str_text(&dir))) {
        f = fopen(str_text(&path), "w");
        if (f != NULL) {
            bench_json(r, &json);
            ok = fwrite(json.p, 1, json.len, f) == json.len;
            if (fclose(f) != 0) ok = 0;
        }
    }
    if (ok)
        osr_infof("saved baseline to %s", str_text(&path));
    else
        osr_warnf("could not write %s", str_text(&path));
    str_freev(&dir, &path, &json, (Str *)NULL);
    return ok;
}

/* json_get_num -- the number under key in a saved baseline into *out; 0 when
 * the key is absent. A scan, not a parser: the files are this program's own,
 * flat, and hold six numbers. */
static int json_get_num(const char *buf, size_t len, const char *key,
                        double *out) {
    Str pat;
    const char *p, *end;
    size_t klen;
    int found = 0;

    str_init(&pat);
    str_addzz(&pat, "\"", key, "\":", (const char *)NULL);
    klen = pat.len;

    end = buf + len;
    for (p = buf; p + klen <= end; p++) {
        if (memcmp(p, str_text(&pat), klen) != 0) continue;
        p += klen;
        while (p < end && is_space(*p)) p++;
        {
            char num[64];
            size_t n = 0;
            char *endp;
            while (p < end && n + 1 < sizeof(num)
                   && (*p == '-' || *p == '+' || *p == '.'
                       || (*p >= '0' && *p <= '9'))) {
                num[n++] = *p++;
            }
            num[n] = '\0';
            if (n > 0) {
                *out = strtod(num, &endp);
                if (*endp == '\0') found = 1;
            }
        }
        break;
    }
    str_free(&pat);
    return found;
}

/* delta_row -- append "  all-core   31240 ops/s   (+3.2% vs baseline)" when
 * have_now, the percentage only when the baseline holds key. Signed and
 * relative, the way the undervolt perf gate asks. */
static void delta_row(Str *out, const char *label, int have_now, double now,
                      const char *base_buf, size_t base_len, const char *key,
                      const char *unit) {
    char buf[BENCH_NUM_MAX];
    double was;
    size_t n;

    if (!have_now) return;
    n = strlen(label);
    str_addzz(out, "  ", label, (const char *)NULL);
    while (n < 16) {
        str_addc(out, ' ');
        n++;
    }

    sprintf(buf, "%.0f", now);
    str_addzz(out, buf, " ", unit, (const char *)NULL);

    if (json_get_num(base_buf, base_len, key, &was) && was != 0.0) {
        sprintf(buf, "   (%+.1f%% vs baseline)", (now - was) / was * 100.0);
        str_addz(out, buf);
    }
    str_addc(out, '\n');
}

/* compare_baseline -- print r against the named baseline; 0, with a warning,
 * when there is no such baseline. */
static int compare_baseline(const BenchResult *r, const char *name) {
    Str path, out;
    char *buf;
    size_t len;

    str_init(&path);
    store_path(&path, name);
    buf = slurp(str_text(&path), &len);
    if (buf == NULL) {
        osr_warnf("no baseline at %s", str_text(&path));
        str_free(&path);
        return 0;
    }

    str_init(&out);
    str_addc(&out, '\n');
    delta_row(&out, "single-core", r->have_single, r->single_ops, buf, len,
              "single_ops", "ops/s");
    delta_row(&out, "all-core", r->have_all, r->all_ops, buf, len, "all_ops",
              "ops/s");
    if (r->have_power && r->load_w > 0.0) {
        delta_row(&out, "package power", 1, r->load_w, buf, len, "load_watts",
                  "W");
        if (r->have_all) {
            delta_row(&out, "efficiency", 1, r->all_ops / r->load_w, buf, len,
                      "ops_per_watt", "ops/s per watt");
        }
    }
    out_flush(&out);
    str_freev(&out, &path, (Str *)NULL);
    free(buf);
    return 1;
}

/* --- the command ---------------------------------------------------------- */

/* deps_missing -- 1, after naming them, when a required tool is missing. An
 * info line, not an error: through the `osr` front end it is fixed two
 * seconds later. */
static int deps_missing(void) {
    Str missing;
    int any;

    str_init(&missing);
    any = bench_deps_missing(&missing) > 0;
    if (any) osr_infof("not installed: %s", str_text(&missing));
    str_free(&missing);
    return any;
}

/* cmd_cpu -- `osr benchmark cpu [options]`: run, print, then compare to and
 * save baselines as asked. Returns the exit status. */
static int cmd_cpu(int argc, char **argv) {
    /* Over 40 lines: one branch per option, then run and report. */
    BenchOpts opts;
    BenchResult r;
    Str out;
    const char *save = NULL, *compare = NULL;
    int json = 0, i;

    bench_opts_init(&opts);

    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json = 1;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            opts.verbose = 1;
        } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            opts.seconds = (int)strtol(argv[++i], NULL, 10);
            if (opts.seconds < 1) {
                osr_error_line("--seconds must be at least 1");
                return 2;
            }
        } else if (strcmp(argv[i], "--save") == 0 && i + 1 < argc) {
            save = argv[++i];
        } else if (strcmp(argv[i], "--compare") == 0 && i + 1 < argc) {
            compare = argv[++i];
        } else if (strcmp(argv[i], "--install-deps") == 0) {
            /* The `osr` launcher handles it; accepted so that calling
             * build/osr directly is not an error. */
            continue;
        } else {
            fprintf(stderr, "osr benchmark cpu: unknown option '%s'\n",
                    argv[i]);
            return usage();
        }
    }

    if (deps_missing()) return BENCH_EXIT_DEPS;

    /* The phase commentary would be noise in --json, which is parsed; without
     * it a run is a minute of a loaded and silent machine. */
    if (!json) {
        osr_infof(
            "benchmarking (%ds per load phase, this will load every core)",
            opts.seconds);
        opts.announce = 1;
    }

    if (!bench_cpu(&opts, &r)) {
        osr_error_line("benchmark produced no result - stress-ng did not run");
        return 1;
    }

    str_init(&out);
    if (json) {
        bench_json(&r, &out);
    } else {
        str_addc(&out, '\n');
        bench_report(&r, &out);
    }
    out_flush(&out);
    str_free(&out);

    if (compare != NULL) compare_baseline(&r, compare);
    if (save != NULL) save_baseline(&r, save);
    return 0;
}

/* cmd_sensors -- `osr benchmark sensors`: which power and temperature
 * sources this machine has. Not a flag on `cpu`: it is asked instead of a
 * benchmark, not after a minute of load. */
static int cmd_sensors(void) {
    Str out;
    str_init(&out);
    bench_sensors_report(&out);
    out_flush(&out);
    str_free(&out);
    return 0;
}

int osr_benchmark_main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (strcmp(argv[1], "cpu") == 0) return cmd_cpu(argc - 2, argv + 2);
    if (strcmp(argv[1], "sensors") == 0) return cmd_sensors();
    fprintf(stderr, "osr benchmark: unknown object '%s' (try: cpu, sensors)\n",
            argv[1]);
    return usage();
}
