/* modules/win-remove-yandex-music.c -- remove the Store edition of Yandex
 * Music.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-remove-yandex-music", win_remove_yandex_music, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

static const osr_wintweak_app apps[] = { { "A025C540.Yandex.Music", NULL },
                                         { NULL, NULL } };

int osrm_win_remove_yandex_music(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-yandex-music");
    return osr_wintweak_remove_apps("removing Yandex Music", apps);
}
