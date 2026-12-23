/* modules/discord.c -- Discord.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("discord", discord, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("arch", "==", "x86_64", NEED_FAIL)
OSR_PACKAGES(discord, "Installing Discord", "discord")
