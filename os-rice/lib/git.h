/* lib/git.h -- git clone/update plus the oh-my-zsh install.
 *
 * One copy, so the modules that clone cannot drift apart. Every git
 * operation runs as OSR_USER (§8), because the tree it touches is that
 * account's, and a byte written under root leaves a repo the session can no
 * longer pull.
 *
 * C89 + POSIX.
 */
#ifndef OSR_GIT_H
#define OSR_GIT_H

#include "common.h"

/* The dotfiles repo itself. The `osr` launcher's self-bootstrap,
 * provision_tree() in osr.c and `osr update --src` must find each other's
 * clone rather than make a second copy, so the URL and the destination are
 * stated once, here. $OSR_REPO_URL and $OSR_DEST override, as in the
 * launcher. */
#define OSR_DOTFILES_REPO_URL "https://github.com/Kseen715/dotfiles.git"

/* osr_dotfiles_dest -- the checkout directory into out: $OSR_DEST, else
 * $HOME/.local/share/os-rice-dotfiles (a tmpdir is swept between boots), else
 * the tmpdir when no home resolves. Returns 0, out empty, when it would not
 * fit. */
int osr_dotfiles_dest(char *out, unsigned long out_sz);

/* osr_git_repo -- clone <url> into <dir> if it is absent; if it is there and
 * the remote matches, reset a dirty tree then pull; if the remote differs,
 * throw the tree away and clone again. clone_args is a NULL-terminated vector
 * of extra `git clone` flags (--depth 1, ...), or NULL for none. Idempotent
 * (§2). Fatal on a failed clone or pull; returns 1. */
int osr_git_repo(const char *name, const char *url, const char *dir,
                 char *const clone_args[]);

/* osr_zsh_plugin -- clone or update an oh-my-zsh custom plugin, shallow, into
 * ~/.oh-my-zsh/custom/plugins/<name>. As osr_git_repo: fatal on failure. */
int osr_zsh_plugin(const char *name, const char *url);

/* osr_install_omz -- install oh-my-zsh unattended when ~/.oh-my-zsh/
 * oh-my-zsh.sh is absent (§7). The probe is the file, not the directory:
 * osr_zsh_plugin creates custom/ even where the distro ships omz elsewhere
 * (Armbian's /etc/oh-my-zsh), and that stub is repaired in place. Fatal on
 * failure; returns 1. */
int osr_install_omz(void);

#endif /* OSR_GIT_H */
