/* modules/english-layout.c -- make English the layout a session starts in,
 * where there is one among several. Never adds, removes or re-binds a layout:
 * with one layout, or none in English, nothing changes.
 *
 * Windows: the default input method override, at the next sign-in. The order
 * of the languages stays, as apps and web sites take their own language from
 * it. The sign-in screen has a list of its own, in the .DEFAULT profile, where
 * the first layout is the default; writing it needs Administrator, and without
 * that only the user's own setting is made.
 *
 * GNOME: the English source moves to the front of the list. The Shell starts
 * in the last one used (mru-sources), so that is set too; it moves again with
 * use, and only a rerun puts it back.
 *
 * Any other X session has English first from modules/xorg.c.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("english-layout", english_layout, OSR_BOTH, NOT_THEMABLE)
/* 9200 is Windows 8, the first with the language list cmdlets. */
OSR_NEED("windows", ">=", "9200", NEED_FAIL)
OSR_NEED("desktop", "==", "gnome", NEED_SKIP)

#ifdef _WIN32

#include "../lib/elevate.h"
#include "../lib/wintweak.h"

/* An input method tip is "<language>:<layout>", e.g. 0409:00000409. The list
 * goes through a variable because the cmdlet hands it over as one object. The
 * Set cmdlet can take a minute, even to write what is there already. */
#define SET_DEFAULT                                                \
    "$langs=Get-WinUserLanguageList;"                              \
    "$all=@($langs|ForEach-Object{$_.InputMethodTips});"           \
    "$en=@($langs|Where-Object{$_.LanguageTag -match '^en(-|$)'}|" \
    "ForEach-Object{$_.InputMethodTips});"                         \
    "if($all.Count -gt 1 -and $en.Count -gt 0 -and "               \
    "(Get-WinDefaultInputMethodOverride).InputMethodTip "          \
    "-ne $en[0]){"                                                 \
    "Set-WinDefaultInputMethodOverride -InputTip $en[0]}"

/* A layout id ends in its language, and 09 is English whatever the country. */
#define SET_SIGN_IN                                                  \
    "$k='Registry::HKEY_USERS\\.DEFAULT\\Keyboard Layout\\Preload';" \
    "$key=Get-Item $k;"                                              \
    "$ids=@($key.Property|Sort-Object{[int]$_}|"                     \
    "ForEach-Object{$key.GetValue($_)});"                            \
    "$en=@($ids -match '09$');"                                      \
    "if($en.Count -gt 0 -and $ids[0] -ne $en[0]){"                   \
    "$new=@($en[0])+@($ids|Where-Object{$_ -ne $en[0]});"            \
    "for($i=0;$i -lt $new.Count;$i++){"                              \
    "Set-ItemProperty $k ([string]($i+1)) $new[$i]}}"

int osrm_english_layout(void) {
    if (osr_theme_only()) return osr_theme_only_skip("english-layout");

    /* Before the prompt: the account that answers it may be another one. */
    if (!osr_wintweak_run_ps("making English the default layout", SET_DEFAULT))
        return 0;

    if (!osr_elevate_now("the sign-in screen's layout is machine-wide.")) {
        osr_warnf("english-layout: the sign-in screen keeps its layout, "
                  "changing it needs Administrator rights");
    } else if (!osr_wintweak_run_ps("making English first at sign-in",
                                    SET_SIGN_IN)) {
        return 0;
    }
    osr_infof("english-layout: applies from the next sign-in");
    return 1;
}

#else /* !_WIN32 */

#include "../lib/gnome.h"

#define SCHEMA "org.gnome.desktop.input-sources"

/* find_english -- the first English entry of a gsettings source list,
 * "[('xkb', 'ru'), ('xkb', 'us')]", or NULL. us+rus is a Russian layout that
 * lives in the us file. */
static const char *find_english(const char *list) {
    const char *p;

    for (p = list; (p = strstr(p, "('xkb', '")) != NULL; p++) {
        const char *id = p + strlen("('xkb', '");
        if (strncmp(id, "us", 2) != 0 && strncmp(id, "gb", 2) != 0) continue;
        if (id[2] == '\'') return p;
        if (id[2] == '+' && strncmp(id + 3, "rus", 3) != 0) return p;
    }
    return NULL;
}

/* english_first -- list with its entry at en moved to the front, into out. */
static void english_first(Str *out, const char *list, const char *en) {
    const char *first = strchr(list, '(');
    const char *end = strchr(en, ')') + 1;

    str_addz(out, "[");
    str_add(out, en, (size_t)(end - en));
    if (first < en) {
        str_addz(out, ", ");
        str_add(out, first, (size_t)(en - first) - strlen(", "));
    }
    str_addz(out, end);
}

/* put_sources -- write value to key unless it is what key holds. */
static int put_sources(const char *key, const char *value) {
    char *argv[6];
    Str now;
    int same;

    str_init(&now);
    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"get";
    argv[2] = (char *)SCHEMA;
    argv[3] = (char *)key;
    argv[4] = NULL;
    (void)osr_run_user_capture(argv, &now);
    str_trim_trailing(&now, '\n');
    same = strcmp(str_text(&now), value) == 0;
    str_free(&now);
    if (same) return 1;

    argv[1] = (char *)"set";
    argv[4] = (char *)value;
    argv[5] = NULL;
    return osr_run_step_user("Making English the default layout", argv);
}

int osrm_english_layout(void) {
    char *argv[] = { NULL, (char *)"get", (char *)SCHEMA, (char *)"sources",
                     NULL };
    Str list, value;
    const char *en;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("english-layout");

    str_initv(&list, &value, (Str *)NULL);
    argv[0] = (char *)osr_gsettings();
    (void)osr_run_user_capture(argv, &list);
    str_trim_trailing(&list, '\n');

    en = find_english(str_text(&list));
    if (en == NULL || strstr(str_text(&list), "), (") == NULL) {
        osr_infof("no English layout among several - nothing to change");
    } else {
        english_first(&value, str_text(&list), en);
        ok = put_sources("sources", str_text(&value))
             && put_sources("mru-sources", str_text(&value));
    }
    str_freev(&list, &value, (Str *)NULL);
    return ok;
}

#endif /* _WIN32 */
