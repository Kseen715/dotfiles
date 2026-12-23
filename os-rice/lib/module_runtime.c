/* lib/module_runtime.c -- on-demand compiler and loader for POSIX C modules.
 *
 * Runtime modules use the same internal API as statically linked modules. The
 * runtime osr executable exports that API with -rdynamic; this unit compiles
 * one module as a shared object, caches it outside the checkout, and loads its
 * osrm_<name> entry point. This is an internal ABI, invalidated by the public
 * module headers and OSR_MODULE_RUNTIME_ABI below.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#define _DEFAULT_SOURCE 1

#include "common.h"
#include "module.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define OSR_MODULE_RUNTIME_ABI "1"
#define COMPILE_ARGS           32
#define LOCK_TRIES             600
#define LOCK_STALE_SECONDS     300

static const char *const module_cflags[] = { "-std=c89", "-Wall",
                                             "-Wextra",  "-pedantic",
                                             "-O2",      "-Wno-unused-function",
                                             "-fPIC",    "-shared" };
#define MODULE_CFLAGS_COUNT (sizeof(module_cflags) / sizeof(module_cflags[0]))

/* valid_name -- 1 when name is non-empty [a-z0-9_-]: it becomes a path under
 * modules/ and a symbol name, so nothing else may pass. */
static int valid_name(const char *name) {
    const unsigned char *p = (const unsigned char *)name;
    if (*p == '\0') return 0;
    for (; *p != '\0'; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-'
            || *p == '_')
            continue;
        return 0;
    }
    return 1;
}

/* hash_bytes -- h with n bytes of p folded in (FNV-1a). */
static unsigned long hash_bytes(unsigned long h, const char *p, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= (unsigned char)p[i];
        h *= 16777619UL;
    }
    return h;
}

/* ModuleEntry -- a module's osrm_<name>. */
typedef int (*ModuleEntry)(void);

/* hash_file -- fold the contents of path into *h; 0 when it cannot be read. */
static int hash_file(unsigned long *h, const char *path) {
    char *buf;
    size_t len;
    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    *h = hash_bytes(*h, buf, len);
    free(buf);
    return 1;
}

/* mkdir_private -- `mkdir -p` with mode 0700, 1 on success. Private because
 * the cache holds objects this process loads and runs. */
static int mkdir_private(const char *path) {
    char *copy;
    char *p;
    int ok = 1;

    copy = (char *)malloc(strlen(path) + 1);
    if (copy == NULL) osr_die_oom();
    strcpy(copy, path);
    for (p = copy + 1; *p != '\0'; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(copy, 0700) != 0 && errno != EEXIST) {
            ok = 0;
            break;
        }
        *p = '/';
    }
    if (ok && mkdir(copy, 0700) != 0 && errno != EEXIST) ok = 0;
    free(copy);
    return ok;
}

/* add_path -- out = a/b, without doubling a slash that ends a. */
static void add_path(Str *out, const char *a, const char *b) {
    str_reset(out);
    str_addz(out, a);
    if (out->len > 0 && out->p[out->len - 1] != '/') str_addc(out, '/');
    str_addz(out, b);
}

/* compile_module -- compile source into the shared object output with the
 * command line in compiler (split at blanks). On failure it warns with the
 * compiler's diagnostics and returns 0. */
static int compile_module(const char *compiler, const char *root,
                          const char *source, const char *output) {
    /* Over 40 lines: one argv from the compiler words, the flags and the
     * paths, then the compiler's diagnostics on failure. */
    char *compiler_copy;
    char **argv;
    size_t i, argc;
    Str include;
    Str diagnostics;
    int ok;

    compiler_copy = (char *)malloc(strlen(compiler) + 1);
    if (compiler_copy == NULL) osr_die_oom();
    strcpy(compiler_copy, compiler);
    argv = (char **)malloc((strlen(compiler) / 2 + 1 + COMPILE_ARGS)
                           * sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argc = osr_split_words(compiler_copy, argv, 0);
    if (argc == 0) {
        free(argv);
        free(compiler_copy);
        osr_warn("empty module compiler command");
        return 0;
    }

    str_init(&include);
    str_addzz(&include, "-I", root, "/lib", (const char *)NULL);
    for (i = 0; i < MODULE_CFLAGS_COUNT; i++)
        argv[argc++] = (char *)module_cflags[i];
    argv[argc++] = include.p;
    argv[argc++] = (char *)"-o";
    argv[argc++] = (char *)output;
    argv[argc++] = (char *)source;
    argv[argc] = NULL;

    str_init(&diagnostics);
    ok = osr_run_capture_err(argv, &diagnostics);
    if (!ok) {
        str_trim_trailing(&diagnostics, '\n');
        if (diagnostics.len > 0)
            osr_warnf("module compilation failed: %s", str_text(&diagnostics));
        else
            osr_warnf("module compilation failed with %s", compiler);
    }
    str_freev(&diagnostics, &include, (Str *)NULL);
    free(argv);
    free(compiler_copy);
    return ok;
}

/* lock_is_stale -- 1 when the lock directory is older than LOCK_STALE_SECONDS,
 * far longer than any one compile. A run killed mid-compile leaves its lock
 * standing and nothing else removes it, so every later run would time out. */
static int lock_is_stale(const char *lock) {
    struct stat st;
    time_t now = time(NULL);
    if (stat(lock, &st) != 0) return 0;
    return now > st.st_mtime && now - st.st_mtime > LOCK_STALE_SECONDS;
}

/* wait_for_lock -- take the lock directory, trying every 10 ms up to
 * LOCK_TRIES times and removing a stale one; 1 when taken. mkdir is the one
 * atomic create POSIX offers that leaves no file behind. */
static int wait_for_lock(const char *lock) {
    int tries;
    for (tries = 0; tries < LOCK_TRIES; tries++) {
        if (mkdir(lock, 0700) == 0) return 1;
        if (errno != EEXIST) return 0;
        if (lock_is_stale(lock)) {
            /* Losing this race is harmless: the loser keeps waiting. */
            osr_warnf("removing stale module lock: %s", lock);
            rmdir(lock);
            continue;
        }
        usleep(10000);
    }
    return 0;
}

/* module_compiler -- $OSR_MODULE_CC, else $CC, else the first of cc, gcc,
 * clang and tcc on PATH, else "cc" so the exec failure names a compiler. */
static const char *module_compiler(void) {
    const char *configured = env_str("OSR_MODULE_CC", env_str("CC", ""));
    if (*configured != '\0') return configured;
    if (osr_have_cmd("cc")) return "cc";
    if (osr_have_cmd("gcc")) return "gcc";
    if (osr_have_cmd("clang")) return "clang";
    if (osr_have_cmd("tcc")) return "tcc";
    return "cc";
}

/* hash_headers -- fold every lib/ header into *h: a module may include any of
 * them, and an object built against an old declaration still loads. */
static int hash_headers(unsigned long *h, const char *root) {
    Str dir, names, path, name;
    const char *p;
    int ok = 1;

    str_initv(&dir, &names, &path, &name, (Str *)NULL);
    add_path(&dir, root, "lib");
    osr_list_dir(&names, str_text(&dir), NULL, ".h");
    for (p = str_text(&names); ok && next_word(&p, &name);) {
        str_addz(&name, ".h");
        add_path(&path, str_text(&dir), str_text(&name));
        ok = hash_file(h, str_text(&path));
    }
    str_freev(&dir, &names, &path, &name, (Str *)NULL);
    return ok;
}

/* module_hash -- the cache key of a module: a hash of its source, the headers
 * of lib/, the compiler, the flags, the ABI and the host. 0 when one of the
 * files cannot be read. */
static int module_hash(unsigned long *out, const char *root, const char *source,
                       const char *compiler) {
    struct utsname uts;
    unsigned long hash = 2166136261UL;
    size_t i;

    if (!hash_file(&hash, source) || !hash_headers(&hash, root)) return 0;

    hash = hash_bytes(hash, compiler, strlen(compiler));
    for (i = 0; i < MODULE_CFLAGS_COUNT; i++)
        hash = hash_bytes(hash, module_cflags[i], strlen(module_cflags[i]));
    hash = hash_bytes(hash, OSR_MODULE_RUNTIME_ABI,
                      strlen(OSR_MODULE_RUNTIME_ABI));
    if (uname(&uts) == 0) {
        hash = hash_bytes(hash, uts.sysname, strlen(uts.sysname));
        hash = hash_bytes(hash, uts.machine, strlen(uts.machine));
    }
    *out = hash;
    return 1;
}

/* build_object -- compile source to object unless it exists, under the
 * entry's lock so concurrent runs compile it once; 1 when object exists.
 * The compile goes to a temporary renamed into place, so object is whole. */
static int build_object(const char *compiler, const char *root,
                        const char *source, const char *object) {
    Str lock, temporary;
    int fd;
    int ok = 1;

    if (file_exists(object)) return 1;
    str_initv(&lock, &temporary, (Str *)NULL);
    str_addzz(&lock, object, ".lock", (const char *)NULL);
    if (!wait_for_lock(str_text(&lock))) {
        osr_warnf("cannot lock module cache entry: %s", str_text(&lock));
        str_freev(&lock, &temporary, (Str *)NULL);
        return 0;
    }

    if (!file_exists(object)) {
        str_addzz(&temporary, object, ".tmp.XXXXXX", (const char *)NULL);
        fd = mkstemp(temporary.p);
        if (fd < 0) {
            osr_warn("cannot create temporary module output");
            ok = 0;
        } else {
            close(fd);
            ok = compile_module(compiler, root, source, str_text(&temporary));
            if (ok && rename(str_text(&temporary), object) != 0) {
                osr_warn("cannot publish compiled module");
                ok = 0;
            }
            if (!ok) unlink(str_text(&temporary));
        }
    }
    rmdir(str_text(&lock));
    str_freev(&lock, &temporary, (Str *)NULL);
    return ok;
}

/* entry_of -- load object and return its osrm_<name> ('-' in name read as
 * '_'), NULL when it cannot be loaded. An object that does not load is
 * deleted, so the next run compiles it again. */
static ModuleEntry entry_of(const char *name, const char *object) {
    Str symbol;
    const char *p;
    const char *error;
    void *handle;
    void *address;
    ModuleEntry run = NULL;

    handle = dlopen(object, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        osr_warnf("cannot load module %s: %s", name, dlerror());
        unlink(object);
        return NULL;
    }

    str_init(&symbol);
    str_addz(&symbol, "osrm_");
    for (p = name; *p != '\0'; p++) str_addc(&symbol, *p == '-' ? '_' : *p);
    dlerror();
    address = dlsym(handle, str_text(&symbol));
    if (address == NULL) {
        error = dlerror();
        osr_warnf("module %s has no %s entry point%s%s", name,
                  str_text(&symbol), error != NULL ? ": " : "",
                  error != NULL ? error : "");
        dlclose(handle);
        str_free(&symbol);
        return NULL;
    }
    str_free(&symbol);
    /* ISO C has no cast from an object pointer to a function pointer. */
    memcpy(&run, &address, sizeof(run));
    return run;
}

/* cache_dir -- append the module cache directory for this ABI to out, under
 * $XDG_CACHE_HOME or else ~/.cache. */
static void cache_dir(Str *out) {
    const char *cache_root = env_str("XDG_CACHE_HOME", "");

    if (*cache_root != '\0')
        str_addz(out, cache_root);
    else
        str_addzz(out, osr_mod_home(), "/.cache", (const char *)NULL);
    str_addzz(out, "/os-rice/modules/abi-", OSR_MODULE_RUNTIME_ABI,
              (const char *)NULL);
}

/* find_entry -- compile modules/<name>.c into the cache when it is not there
 * and load it; NULL, warned, when any of that fails. */
static ModuleEntry find_entry(const char *name) {
    const char *root = osr_mod_root();
    const char *compiler = module_compiler();
    unsigned long hash;
    char key[64];
    Str source, cache, object;
    ModuleEntry entry = NULL;

    if (!valid_name(name)) {
        osr_warn("invalid C module name");
        return NULL;
    }

    str_initv(&source, &cache, &object, (Str *)NULL);
    add_path(&source, root, "modules/");
    str_addzz(&source, name, ".c", (const char *)NULL);
    if (!module_hash(&hash, root, str_text(&source), compiler)) {
        osr_warnf("cannot read runtime module source: %s", str_text(&source));
        goto done;
    }
    sprintf(key, "%08lx", hash);

    cache_dir(&cache);
    if (!mkdir_private(str_text(&cache))) {
        osr_warnf("cannot create module cache: %s", str_text(&cache));
        goto done;
    }
    str_addzz(&object, str_text(&cache), "/", name, "-", key, ".so",
              (const char *)NULL);

    if (build_object(compiler, root, str_text(&source), str_text(&object)))
        entry = entry_of(name, str_text(&object));
done:
    str_freev(&source, &cache, &object, (Str *)NULL);
    return entry;
}

int osr_module_runtime_load(const char *name) {
    return find_entry(name) != NULL;
}

int osr_module_runtime_run(const char *name) {
    ModuleEntry entry = find_entry(name);
    return entry != NULL ? entry() : 0;
}
