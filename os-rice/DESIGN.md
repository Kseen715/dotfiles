---
title: os-rice - Design
type: design
status: past-MVP
updated: 2026-12-17
tags:
  - kind/design
  - topic/os-rice
  - topic/theming
  - topic/hardware
  - lang/sh
  - lang/c
  - os/linux
---

# os-rice - Design

Why os-rice is shaped the way it is. Code comments cite these sections as
`§N`, so a cited section keeps its number. What os-rice does and how to run
it is in [[os-rice/README|README]]; the code rules are in `AGENTS.md` and
`CODE_STYLE.md`.

> [!abstract] Problem
> Describe a whole rice (apps + modules + configs) as one readable list, and
> install it re-runnably on any unix-like distro, without pasting the same
> module once per package manager.

**Related:** [[PLAN_UNIVERSAL]], [[archive-decisions]],
[[proteus/README|Proteus]]

---

## Core principle

> Distro variance lives in exactly one place - `lib/pkg.c` + `lib/pkgmap/` +
> `lib/detect.c` - never smeared across modules.

A new distro means teaching `lib/pkg.c` its verbs and adding a map. Most
modules light up for free.

> [!note] Windows is a package model, not a separate world
> `build/osr.exe` is built from the same `osr.c`, `lib/` and `modules/` as
> `build/osr`, and its packages resolve through `lib/pkgmap/windows.map` the
> way a Debian box's resolve through `apt.map`. Where the two systems differ,
> they differ inside the unit that owns the question, under one `#ifdef`
> ([[#13a. One core for POSIX and Windows|§13a]]).

---

## Decisions in force

### D-1. POSIX sh for the front end

`osr` (the front end and the `curl | sh` bootstrap) and the shims
`install.sh` and `wallpaper.sh` are POSIX sh. They run on Alpine / busybox
`ash` before any compiler exists, so: no bash, no `[[ ]]`, no arrays.
Everything past the bootstrap is C.

### D-2. CLI output is ASCII-only

Every byte written to the terminal is 7-bit ASCII. No Unicode spinners, box
drawing, em dashes or checkmark glyphs.

| purpose | bytes |
| --- | --- |
| spinner frames | `-\|/` |
| success | `[ok]` |
| failure | `[!!]` |
| separators | `\|` `-` |

**Why:** busybox on fresh Alpine, a serial console, `LANG=C`, or a minimal
`TERM` mangle non-ASCII into mojibake. ANSI SGR color is still ASCII bytes and
stays gated on a TTY.

> [!info] Scope
> This governs **program output**. `test/lint.sh` enforces it over the string
> literals in `lib/` and `modules/` and over the header `osr -h` prints.

### D-3. The C harness

`nob.c` links `osr.c` (a command dispatcher) with one translation unit per
subsystem in `lib/`. The default output, `build/osr`, also links every module.
The optional runtime output keeps the same core and module registry but loads
module objects on demand (D-4a).

What C buys over a shell harness:

- **A step forks a function of the program.** `osr_step` runs a C callback
  in a child; a shell could only fork a shell function.
- **A module is a translation unit, not a sourced fragment.** It cannot
  clobber the runner's variables.
- **The contract is a header** (`lib/module.h`), not whatever happens to be
  defined by the time a script is sourced.
- **It is checkable.** A test runs a module under stubbed package tooling and
  asserts the complete list of commands it issued, which for a module is the
  whole of what it does (§13).

The cost: a module is not one readable POSIX script anyone can copy
and edit.

> [!important] `osr`'s self-bootstrap compiles nothing
> The block at the top of `osr` (the `curl | sh` path that installs git and a
> compiler, clones the repo and re-execs from the clone) runs before a
> toolchain is a given and stays pure sh. Past that point the tool assumes a C
> compiler, which is why that block's job is to make one present. It lives in
> `osr` so that the URL people pipe is the same program they run afterwards.
> See [[archive-decisions#A2|A2]].

### D-4. A module is a C unit

`modules/<name>.c` exports `int osrm_<name>(void)`, describes itself with
`OSR_MODULE` and `OSR_NEED` rows, and calls only `lib/module.h`. `nob.c`
collects the rows into `build/modules.gen.h`, from which `lib/modules.c` and
`lib/needs.c` make their tables, so no list has to be kept in step with the
files. The runner asks
`osr_module_has(<name>)` per manifest entry. There are no shell modules
(§11a).

**One file, not one per OS.** A module both systems have is one function; it
differs inside its body under one `#ifdef`, if at all. `modules/fastfetch.c`
is the example, and its row says `OSR_BOTH`.

### D-4a. Static and runtime module backends

Module dispatch has two build-time backends with one registry and one module
API:

- `./build/nob static` (also the no-argument default) produces `build/osr`,
  with every registry function pointer resolved at link time. It requires no
  compiler when modules run.
- `./build/nob runtime` produces `build/osr-runtime`, with registry names,
  needs and themable flags but no POSIX module objects. The first
  run of a registered name compiles its `modules/<name>.c` into a shared
  object, loads `osrm_<name>` with `dlopen`/`dlsym`, and invokes it through
  the same return contract. `./build/nob both` produces both outputs.

`OSR_C_MODULE_BACKEND=static|runtime` selects which output the `osr` launcher
builds and executes; static is the default. Runtime module compilation picks
`OSR_MODULE_CC`, then `CC`, then the first available of `cc`, `gcc`,
`clang` and `tcc`, and passes an argv directly rather than building a shell
command.

The cache is `${XDG_CACHE_HOME:-$HOME/.cache}/os-rice/modules/abi-1/`. A key
covers source content, `lib/module.h`, `lib/common.h`, compiler command,
internal ABI version, OS and architecture. Compilation happens under a
per-key lock, writes a unique temporary output, and atomically renames it
into place. A failed compile cannot become a cache hit. The registry is the
allowlist: arbitrary source names and path traversal never reach the
compiler, and `module has` does not compile.

Loaded modules call the existing `lib/module.h` host symbols. The runtime
host exports those symbols with `-rdynamic`, making this an internal host ABI
rather than a portable plugin ABI. Cache ABI versioning and public-header
hashing are therefore part of correctness, not optimization. Handles stay
loaded for the short life of the command so module code cannot outlive its
object.

This mode is POSIX/Linux-only; Windows is static. Runtime compilation is not
adaptive JIT: it compiles a requested source unit once and reuses the
content-addressed object. It is also not sandboxing: module source is trusted
installer code and runs with exactly the privileges available to the host.
Use `build/osr` for a compiler-free deployment.

### D-5. Rices are declarative manifests

A rice is a plain list of modules, one per line, with `#` comments. No
TOML/YAML: a newline list is more readable and needs no parser. The module
count in the list **is** the progress-bar denominator.

### D-6. A package has a *method*, not just a *name*

`pkgmap` name->name(s) only covers "same manager, different name". It has no
answer for "the install *method* itself varies": AUR on Arch, `apt` on
Debian, `cargo` where no package exists, `curl | sh` for starship, from-source
for paru. So a row's right-hand side may carry a **provider tag**. No tag =
native manager.

### D-7. Config is layered by ownership

| layer | owner | overwrite policy | rice-scoped? |
| --- | --- | --- | --- |
| `00-env` | user / machine | seeded once if absent, then kept | no |
| `10-*` `20-*` `30-*` | dotfiles repo | overwrite on update | no |
| `90-theme` | rice | **swapped** on rice switch | **yes** |
| `99-local` | machine | gitignored, never touched | no |

This is what makes rice-switching non-destructive: the user's env and aliases
are structurally out of os-rice's reach.

---

## 1. Package abstraction + one-to-many table

One map file per package manager, logical name -> real package(s). No entry =
pass the name through unchanged, so the common case is zero-effort. Only
packages that *actually differ* get a row.

```
# lib/pkgmap/apt.map          # lib/pkgmap/dnf.map
zsh = zsh                     zsh = zsh
build = build-essential       build = gcc gcc-c++ make      # one-to-many
dev-headers = libssl-dev      dev-headers = openssl-devel pkgconf
```

`lib/pkg.c` sends the native batch to the detected manager (`apt-get`,
`dnf`, `pacman`, `apk`, `xbps-install`, `emerge`; scoop, choco or winget on
Windows) in one call. Modules call `osr_pkg_install`, `osr_pkg_installed`,
`osr_pkg_refresh` and `osr_pkg_remove` (`lib/module.h`) and only ever name
the logical package: `build`, never `build-essential`.

### 1a. Facet qualifiers - `name@facet`, most specific wins

`OSR_PKG` is not the only axis of variance. Two more bite in practice:

- **Release version.** `ghostty` is native on Ubuntu 26.04 but must be built
  on older releases.
- **CPU arch.** Native managers resolve arch themselves; this bites
  artifact-fetching providers naming a specific asset.

Both are one mechanism: a map key may carry an `@facet`, and the resolver
checks most specific first, falling back to the bare name.

```
ghostty          = source:provide_ghostty       # default for apt
ghostty@noble    = source:provide_ghostty_deb
ghostty@resolute = ghostty                      # 26.04 ships it
```

**Resolution ladder:**

| key form | axis | match |
| --- | --- | --- |
| `name@trixie` | codename | exact |
| `name@3.21.3` | version_id | exact |
| `name@3.21` | version_id | dotted prefix, longest first |
| `name@<=3.21` | version_id | `<` `<=` `>` `>=`, first matching row wins |
| `name@x86_64` | arch | exact |
| `name` | - | the bare row |

Prefixes are **components**, not string prefixes: `name@3.21` covers 3.21.x
and never 3.210. Comparisons (`ver_cmp` in `lib/pkg.c`) are component-wise
and numeric, missing components count as 0, and each component keeps its
leading digits only, which is what makes `24.04`, `15-SP5` and `3.24_alpha`
comparable at all.

> [!warning] Boundary that follows from that
> `3.22.1` is **greater** than `3.22`. A bound meant to cover a whole series
> is `<3.23`, not `<=3.22`. Ranges have no specificity order between them, so
> **file order is the tie-break: write the tightest bound first.**

**Free properties:** the §2 idempotency probe follows automatically, since
the tag drives the probe and a qualified row resolves to a different tag per
release/arch. A version that flips to `source:` needs a toolchain; that stays
**out of `rice.list`**, and the builder declares its own prerequisite.

**Remaining ceiling:** no ranges on codename (unordered by nature) and none on
arch. Arch keeps two naming schemes (`OSR_ARCH`, `OSR_ARCH_DEB`); add a third
alias only when a third upstream convention forces it.

---

## 2. Idempotency - a hard contract

> [!important] Rule
> A module may be run 100 times and converge. It never errors on the 2nd run.

Idempotency comes from guarded helpers used instead of raw mutation:
`osr_pkg_installed` before `osr_pkg_install`, `osr_ensure_line` (append only
when absent), `osr_backup_once` (a `.bak` once, then overwrite),
`osr_install_file` (skip the write when the contents already match), and
`osr_user_shell_is` before `osr_set_login_shell`.

`osr_set_login_shell` exists because `chsh` is not a given: busybox images
have no such applet and minimal Fedora leaves it in `util-linux-user`, so a
chsh-only module quietly leaves those boxes on `/bin/sh`. It registers the
shell in `/etc/shells`, then tries `chsh` -> `usermod` -> a direct
`/etc/passwd` rewrite, **verifying the passwd entry after each** rather than
trusting an exit code.

Converging includes staying current. Every native install says what it
installs (`installing <pkg> <version>`), and a rerun checks each installed
package against the refreshed index. Up to date is a skip. A newer version is
upgraded alone where the manager can do that without touching the rest of the
system and keeps the user's modified config files (`apt-get --only-upgrade`
with `--force-confold`, `dnf upgrade`, `apk add -u`), and printed as
`upgrading <pkg> <old> -> <new>`. On pacman, xbps and portage it is only
reported: upgrading one package of a rolling distro is a partial upgrade, and
the system upgrade brings it. A `cargo:` package is upgraded, a `script:` one
too when its row names the repository its releases are in, and an `aur:` one is
reported. The rule itself is in `AGENTS.md`.

On Arch, installing from newer package lists than the system was upgraded to
is a partial upgrade as well, so lists are never refreshed alone. On a
terminal osr asks once, before the first install, whether it may run
`pacman -Syu`, and points at the Arch news, since some upgrades need manual
steps. Without a yes it upgrades nothing and installs from the lists that are
there. `OSR_SYSTEM_UPGRADE=1` or `=0` answers in advance.

Holds and pins are part of the contract: never reinstall, upgrade or override
a user-held, pinned or ignored package. That is "don't destroy user-defined
state" applied to packages.

---

## 3. Progress output - steps, no fake byte bars

A real byte-level progress bar is impossible: `apt`/`pacman` own their stdout
and report no parseable progress. So progress is counted in modules:
`[03/12]` is module 3 of the manifest's 12, exact and known up front.

Inside a module, each step is a **live step window**: a spinner line over a
dimmed tail of the step's own output, repainted in place, collapsing to one
`[ok]` or `[!!]` line when the step ends. The full output goes to a per-run
log, and its tail is shown on failure.

An install run on a live terminal is one **board**: a block at the bottom
of the screen, repainted in place, with the run's elapsed time and module
count, the module running now with its newest rows, the running step with
its time, and that step's tail. A finished module settles above the block
as one line with its time, and its warnings stay under it; the closing line
repeats every warning. Each frame is built whole, then written over the last
one in one write, so the block never blinks empty. Log lines the board
stopped showing, and the output of commands nothing captures, go to the run
log, and such a command reads `/dev/null`, as a captured step does: a
prompt nobody can see fails at once instead of hanging the run (`sudo` asks
on `/dev/tty` and is unaffected). A failed step leaves its module on screen
whole, with the failed row and the framed tail. An interrupt gives the
hidden cursor back. Windows paints the same frames through the console API.

**Auto-degrade** keys off a TTY on stdout. TTY -> the board, spinners and
hidden output. Piped, CI, `--verbose`, or `TERM` unset or `dumb` (no cursor
to move) -> plain streamed lines, no escape junk in logs.

> [!note] Honest caveat
> Hidden output means a hang shows a spinner, not the tool's live output.
> Mitigated by the tail, `--verbose` and the on-failure log dump, the same
> tradeoff `brew` and `paru` make.

All of it lives in `lib/ui.c`: the painting and the fork both, a step being
a function of the program (D-3).

---

## 4. Provider-tagged install methods

```
zsh      = zsh                                    # native (default)
build    = gcc gcc-c++ make                       # native, one-to-many
starship = script:https://starship.rs/install.sh  # downloaded, then run
xcolor   = cargo:xcolor                           # where no package exists
wleave   = aur:wleave                             # pacman.map only
paru     = source:provide_paru                    # a builder in lib/build_*.c
```

`osr_pkg_install` expands the names, groups them by method and dispatches
each group; native rows still batch into one call. Every `source:` row names
a builder in a `lib/build_*.c` table; a row naming one that does not exist is
fatal rather than silently installing nothing, and a test asserts every row
resolves. The package index is refreshed once per run, right before the
first native install that needs it (`osr_pkg_refresh_once`), though each
module runs in a process of its own.

**Each provider owns its idempotency probe** - the tag drives the skip check,
not just the install, or the §2 contract breaks.

| method | install | probe |
| --- | --- | --- |
| native | apt / dnf / pacman / ... | `dpkg -s` / `rpm -q` / `pacman -Q` |
| cargo | `cargo install` | `cargo install --list` |
| script | download, then `sh` | `command -v <bin>` |
| aur | `$AUR_HELPER -S` | `pacman -Q` |
| source | builder in `lib/build_*.c` | `command -v <bin>` or a marker file |

**Modules run in manifest order, each after what it needs.** A module that
cannot work without another names it in a row (§10):
`OSR_NEED("module", "==", "pacman-multilib", NEED_FAIL)`. That one runs
first, after its own needs, and once per run however many modules need it or
whether the rice lists it too. The needs of the whole chain are checked
before anything is installed. `nob` refuses to build modules that need each
other in a loop, or one that needs a module that does not exist.

Two modules need no row, because the package map already says so: `rust` runs
before the first `cargo:` package on a machine without cargo, and `paru`
before the first `aur:` package on one without an AUR helper.

> [!note] `script:` installers are not checksum-pinned
> Upstream drift is accepted for the convenience. Revisit only if a drifting
> installer actually burns a run. A failed or cut-off download runs nothing:
> the installer starts only once all of it is here.

---

## 5. Config layering - every config, not just zsh

A drop-in dir sourced in lexical order, plus managed marker blocks wherever a
single file is unavoidable.

```
~/.config/osr/zsh/rc.d/
  00-env.zsh      user / per-machine   seeded once if absent, never touched
  10-aliases.zsh  dotfiles             overwrite on update, rice-independent
  20-func.zsh     dotfiles             overwrite on update
  30-tools.zsh    dotfiles             guarded tool init (lazy nvm, shared
                                       ssh-agent) that must reach new
                                       machines, so not in 99-local
  90-theme.zsh    rice-owned           swapped on rice switch
  99-local.zsh    per-machine          gitignored, never touched
```

The shipped `~/.zshrc` is a thin loader. Where the target file must stay
singular, inject only a marked block:

```sh
# >>> os-rice:loader >>>   (managed -- edits between markers are overwritten)
for f in "$HOME"/.config/osr/zsh/rc.d/*.zsh; do . "$f"; done
# <<< os-rice:loader <<<
```

`osr_ensure_block` (`lib/config.c`) owns the marked region. DE configs layer
through their own include mechanisms:

| app | mechanism |
| --- | --- |
| hyprland | `source = ./00-env.conf` + `source = ./90-theme.conf` |
| waybar | `config.jsonc` + `90-theme.css` (rice-owned) |
| foot | `foot.ini` includes `foot-colors.ini` |
| btop | `btop.conf` selects `themes/rice.theme` |

**Two seeding rules:**

1. `00-env` / `99-local` are seeded once if absent, then never rewritten.
2. PATH/env mutation in `00-env` is **guard-style**, never a blind append, so
   a re-run never duplicates entries.

### 5a. System config paths vary by distro *family*

The variance is a narrow set of system config: `/etc/default/foo` (Debian) vs
`/etc/conf.d/foo` (OpenRC/Alpine) vs `/etc/sysconfig/foo` (RHEL). Because it
is family-wide, a per-package "confmap" is the wrong shape: it would be rows
of identical values. `lib/detect.c` resolves the base dir once as
`OSR_ETC_DEFAULT`; modules write to `$OSR_ETC_DEFAULT/foo`, never a literal.

- **Prefer a drop-in file over editing the package's own config**: §5's
  "write only what it owns", extended from `$HOME` to system config.
- The rare per-package *and* per-distro oddball gets an inline branch on the
  distro in that one module.
- A module that writes `/etc` by absolute path takes an override variable,
  so a test can aim it at a fixture (§11).

---

## 6. Rice switching - additive for packages, replace for owned config

```sh
osr switch <rice>:
  install manifest(rice)          # install missing pkgs; NEVER uninstall
  swap 90-theme.* layers          # replace rice-owned shell theme
  rewrite rice-owned DE config    # their 90-* layers only
  set wallpaper
```

Untouched: `00-env`, `10-aliases`, `20-func`, `99-local`, and every installed
toolchain. Old packages linger; disk cruft is the accepted cost.

### 6a. Themes are objects, not a folder inside a rice

A switch is still a full manifest run: package managers, source builds,
services, network. Minutes, and a sudo ticket. Nobody binds that to a key, so
appearance gets its own, much cheaper path.

| thing | is | lives in |
| --- | --- | --- |
| **rice** | a set of PACKAGES | `rices/<name>/rice.list` |
| **theme** | a set of APPEARANCE LAYERS | `themes/<name>/` |

```
themes/<name>/
  theme.list      metadata + palette, same `key: value` shape as rice.list
  config/         single-theme layers, one dir per app (optional)
  wallpapers/     0..n images
```

Any theme applies onto any rice. Layers for apps a rice never installed land
in `~/.config` and are simply never read, which is why this is safe.

```sh
osr theme <name>:
  run ONLY the modules carrying a theme layer, with every install/build/
  download/service verb neutralized (lib/apply.c)
  apply the theme's whole-dir `config:` entries
  set the wallpaper (per-theme choice, remembered)
  reload the running apps (lib/reload.c)
```

**The engine is the same modules, not a second copy of the mapping.** A
module already knows where gruvbox's dunst layer belongs; a declarative theme
manifest would duplicate that and then drift. So a theme apply runs the same
modules with the mutating entry points turned into no-ops: each one checks
`osr_theme_only()` (`lib/module.h`) first. The neutralized set is **the entry
points themselves** (`lib/apply.c` finds every `lib/*.c` function that asks)
rather than a list kept beside them, so a builder added to `lib/build_*.c`
tomorrow is inert here the day it is written.

Three properties make it hotkey-safe:

1. **No package manager, no network, no sudo prompt.** `osr_run_root`
   degrades to a no-op unless a sudo ticket already exists: a key press has no
   terminal to type a password into.
2. **Narrowed by the installed rice.** `~/.config/osr/state.yaml` records
   which manifest was installed, so a theme apply runs only that rice's
   themable modules.
3. **Never fatal.** A failing module costs its own layer and a warning; the
   desktop is not left half-painted.

`rice.list` gains `theme:` (installed with the rice) and `themes:` (the set
the picker offers). Both are advisory.

### 6b. A theme is a palette, not a directory of app configs

```
<app>/<file>.tmpl           ONE template per app, beside that app's dotfiles
themes/<name>/theme.list    the palette that fills it in
```

A new theme is one `theme.list`; a new app is one template. Per-theme copies
of every app config multiply with both counts and drift apart.

A template is the app's real config with `{{role}}` where a color goes.
`osr_render_template` (`lib/render.c`) substitutes every `color:` role, every
single-valued meta field, and `{{THEME}}`. No template language, for the same
reason `theme.list` is not TOML.

**The palette vocabulary** (spelled out, because it is the API a template is
written against):

- **the window:** `background` `foreground` `cursor` `selection_background`
  `selection_foreground` `background_opacity` `background_blur`
- **the 16 ANSI slots:** `ansi_black` .. `ansi_white`, `ansi_bright_black`
  .. `ansi_bright_white`
- **TUI chrome:** `text_primary` `text_metadata` `text_muted`
  `panel_background` `border` `highlight` `accent_red` .. `accent_cyan`
  `box_cpu` `box_memory` `box_network` `box_process` `gradient_mid`
  `gradient_peak`
- **semantic:** `surface` `text_dim` `accent` `success` `error` `warning`
  `prompt_secondary`

`background_opacity` and `background_blur` are palette values for the same
reason the colors are: how translucent a terminal is, is part of how the
theme looks, and every terminal in a theme should agree on it.

**Three spellings per color**, because the configs os-rice owns write a color
three ways:

| form | shape | consumers |
| --- | --- | --- |
| `{{role}}` | `#rrggbb` | GTK, Xresources, most TUIs |
| `{{role_rgb}}` | bare `rrggbb` | foot |
| `{{role_dec}}` | `r,g,b` | KDE color schemes, Konsole, CSS `rgba()` |

Non-color fields substitute the same way: `gtk_theme`, `icon_theme`,
`cursor_theme`, `cursor_size`, `ui_font`, `mono_font`, `gnome_accent`.

The chrome group is why this is a vocabulary and not just a color list. A
full-screen app paints furniture the ANSI slots have no name for, and *which*
intensity it accents with is a design choice: most themes accent with the
bright set, rosemary accents with the normal one because it is deliberately
muted. `accent_green` lets the theme answer. When a theme needs something
bespoke, add a role rather than a literal file.

> [!tip] Escape hatch
> A theme can still ship a literal file, and it wins: `osr_theme_source`
> (`lib/render.h`) returns `themes/<t>/config/<app>/<name>` when it exists
> and a rendered template otherwise. A theme's `config/` holds only what is
> genuinely single-theme, such as glass's Hyprland/waybar/sddm tree.

Modules go through `osr_install_theme_layer(app, name, dst)`, which returns
non-zero when the theme has neither a literal nor a template: the module's
cue to fall back to its dotfiles default. Which modules carry a theme layer is
the `THEMABLE` of their `OSR_MODULE` row.

The GUI half is **[[proteus/README|Proteus]]**, a standalone Rust crate. It
reads `theme.list` directly and shells out to `osr theme`, so neither half
depends on the other's internals.

---

## 7. Manifest format

```
# rices/arch-hyprland-glass/rice.list
theme: glass
require: arch:x86_64
base
zsh
hyprland
waybar
firefox
```

Plain list, `#` comments. Adding an app = one line. New rice = new list,
reuse every module.

---

## 8. Init and privilege

### Universal service control

`lib/service.c` gives two idempotent verbs, `osr_service_enable` (enable +
start now) and `osr_service_disable` (stop + disable). No module calls
`systemctl` directly.

Dispatch on `OSR_INIT`, checking current state before acting:

| init | enable | disable |
| --- | --- | --- |
| systemd | `systemctl enable --now` | `systemctl disable --now` |
| OpenRC | `rc-update add`, `rc-service start` | `rc-update del`, stop |
| runit | `ln -s /etc/sv/<s> /var/service/` | `rm /var/service/<s>` |
| sysvinit | `update-rc.d enable`, `service start` | `update-rc.d disable` |
| Windows | `sc.exe` | `sc.exe` |

Service *names* differ per init (`bluetooth` vs runit's `bluetoothd`), so
`lib/servicemap/` mirrors `pkgmap/`: a map file per init and one per package
manager (Debian's `smbd` is `smb` elsewhere), read `<init>.map`, `<pkg>.map`,
then `any.map`, rows only where names actually differ.

### Target-user model: root-for-root or user-for-user

`OSR_USER` is the account being riced.

| mode | behavior |
| --- | --- |
| **root-for-root** | as root, `OSR_USER=root`, `HOME=/root`, no drop |
| **user-for-user** | user work as that user; system steps escalate |

User-space work is cargo, oh-my-zsh, dotfiles and the login shell.
Resolution order: `--user <name>` > `$SUDO_USER` > current `$USER` > `root`.

> [!important] The key inversion
> **Root is the exception, not the default.** Most providers need no root at
> all; running as the user is the default and escalation is opt-in per step.

Modules call `osr_run_user` (runs directly when already that account, else
through `sudo -u`) and `osr_run_root` for the one command that needs root.
Never root followed by a `chown -R` afterthought: that is how root-owned files
end up in a user's home.

---

## 9. Testing - containers plus QEMU, no real machine

| what it exercises | how |
| --- | --- |
| unit and module behaviour | `test/unit_c/`, stubs that log argv (§13) |
| install logic, `pkgmap`, idempotency | podman/docker, `test/matrix.sh` |
| user-for-user mode | rootless podman |
| full DE / hyprland / sddm / GPU / wallpaper | QEMU VM, by hand |

- **The matrix is the idempotency test.** `test/matrix-run.sh` installs a
  rice twice in each distro image (Debian, Ubuntu, Alpine, Arch, Fedora,
  Void); the second run must be all skips with no errors, which **is** §2's
  acceptance. CI runs it one image per job.
- **Rootless podman** surfaces bad root assumptions for free; docker is the
  fallback.
- **QEMU is manual**, never per-commit: boot a VM, run the rice, screenshot.

What only real hardware exercises (GPU, display, firmware, a hypervisor) is
written best-effort: a missing tool or device costs a warning, never the
rice. Degrade, never break.

---

## 10. Rice preconditions - declare, fail before mutation

### Tier 1 - `require:` (cheap, declarative, pre-mutation)

Parsed by the runner and checked before step 1, exiting non-zero **before
anything is written**.

```
require: arch:x86_64          # fail on arm instead of 404ing a tarball
require: init:systemd
require: gpu:present
```

| fact | compared with | is |
| --- | --- | --- |
| `kernel` | all | `uname -r` |
| `windows` | all | the Windows build number: `10240` is the first Windows 10 |
| `glibc` | all | `getconf GNU_LIBC_VERSION`; none on musl |
| `release` | all | `OSR_VERSION_ID`; `==` and `!=` also `OSR_CODENAME` |
| `ram`, `disk` | all | GiB installed; GiB free for `/opt`: `ram>=16GiB` |
| `arch` | `==` `!=` | `uname -m` (or `OSR_ARCH`), or Debian's name |
| `init`, `distro`, `pkg` | `==` `!=` | the detected facts |
| `virt` | `==` `!=` | `OSR_VIRT`, `none` on bare metal |
| `libc` | `==` `!=` | `glibc`, `musl` or `other` |
| `cpu` | `==` `!=` | `intel`, `amd` |
| `desktop` | `==` `!=` | a name in `XDG_CURRENT_DESKTOP` |
| `session` | `==` `!=` | `x11`, `wayland`; met in any other session |
| `admin` | `==` `!=` | `yes` with Administrator rights (Windows) |
| `cmd` | `==` `!=` | `command -v` |
| `kmod` | `==` `!=` | a driver in the kernel, or loadable into it |
| `module` | `==` | another module, which runs first (§4); in a module only |
| `gpu` | `==` `!=` | `present`: `/dev/dri/renderD*` or a detected GPU |

"All" is `==` `!=` `<` `<=` `>` `>=`, by version number. `:` is the same as
`==`, and a line has no spaces inside a predicate: `require: kernel>=5.10`.

The value half may list alternatives with `|`
(`require: distro:void|debian|ubuntu`): `==` holds when any branch does, `!=`
when none does. Two `require:` lines already mean AND, so `|` is the only
combinator needed.

`lib/preflight.c` parses each and `lib/needs.c` answers it. Preflight runs on
`osr switch` too: you cannot switch into a rice the hardware cannot run.

### A module's own needs

A module states them in its own file with the same facts, one row each:
`OSR_NEED("glibc", ">=", "2.28", NEED_FAIL)`. They are checked before the
module runs. A module for both systems lists its needs of each together: one
about a fact this system does not have, such as `glibc` on Windows or
`windows` on Linux, does not apply. The last field says what an unmet one
means:

| level | meaning |
| --- | --- |
| `NEED_SKIP` | not meant for this system: skipped, a success |
| `NEED_FAIL` | cannot work: a rice goes on without it, `osr module` fails |
| `NEED_WARN` | may not work: said, and installed anyway |
| `NEED_HINT` | about the running session: said by `osr module` only |

A rice may be installed from a console or from the session it replaces, so
the session never rules a module out. `osr module needs [name]` lists the
rows and whether this machine meets them, for one module together with those
of every module it needs. A row must hold on
every distro; what one install route needs is that builder's own check.

### Tier 2 - functional capability probe, as an early module

"GPU present" is cheap; "Vulkan actually initializes" is not. The tool that
proves it is itself a package you have not installed, and a true probe
**touches the system**, colliding with "fail before mutation". So such a probe
is an early module, not a predicate: it installs only its **own**
prerequisites, runs headless, rejects a software fallback (llvmpipe), and
hard-fails with the driver diagnostic. None is written yet.

---

## 11. Modules

The runner asks `osr module has <name>` for each manifest entry and runs the
registered C module (D-4). A new module is written in C and asserted by what
it must do in `test/unit_c/modules_test.c`.

A module that writes `/etc` or `/usr/share` by absolute path takes an
override variable so it can be exercised without root and without asking the
developer's own box: `OSR_PACMAN_DIR`/`OSR_DNF_CONF` in `mirrors`, the
`OSR_MEMINFO`/`OSR_SWAPFILE` set in `swap`, `OSR_DESKTOP_DIRS` in
`yandex-browser`, `OSR_XFCE_HELPERS_DIR` in `helpers`. `lib/user.c` does the
same for `/etc/passwd`. Without the override such a module has no unit test.

### 11a. No shell modules

A module is C. Nothing runs a `.sh` file under `modules/`, and
`test/lint.sh` fails when one appears, so a dropped-in script cannot sit there
looking installed while doing nothing.

---

## 12. Hardware commands - `undervolt` and `benchmark`

Two commands that are not ricing at all. They live in the same binary because
it is already the thing that knows the machine.

### `osr undervolt cpu <verb>`

CPU voltage offsets, by hand or found automatically. The loop it exists to
automate:

```
undervolt -> stress -> crashed/errored ? back off : record, go deeper
          -> repeat -> long soak at the safe value
```

By hand that is an evening per machine, and it leaves no record of where you
were when the box locked up. The pieces exist (intel-undervolt, ryzen_smu,
stress-ng); what does not is anything that runs the loop, decides what
"stable" means, and **survives the machine dying mid-test**.

| verb | state |
| --- | --- |
| `probe` | implemented - what this machine exposes; **never writes anything** |
| `status` `set` `reset` | not yet |
| `test` | not yet (needs `lib/uv/stress.c`) |
| `auto` `resume` | not yet (needs `lib/uv/search.c`) |
| `apply` `enable-boot` `disable-boot` | not yet |

> [!tip] Start with `probe`
> On most machines the answer is that firmware has voltage control locked,
> and that is worth knowing before anything else. `probe` works on a machine
> with no voltage control at all, and its answer decides whether the rest of
> the command has anything to do.

| unit | responsibility | state |
| --- | --- | --- |
| `lib/uv/backend.h` | four verbs per vendor; all hardware knowledge | done |
| `lib/uv/generic_opp.c` | the only backend today; last, always claims | done |
| `lib/uv/journal.c` | crash-safe record of what was applied when | done |
| `lib/uv/stress.c` | the tiered validator | planned |
| `lib/uv/search.c` | vendor-neutral descent (see below) | planned |
| `lib/undervolt.c` | argument parsing and reports. No hardware. | done |

The search: coarse step, back off, refine, subtract a margin, soak.

Vendor backends (`amd_smu`, `intel_msr`, `arm_dt`) are what `backend.h`
exists for; none is written yet, and `uv_detect` walks the table
most-specific-first, so adding one is a row, not a refactor.

> [!important] The journal is load-bearing, not bookkeeping
> An undervolt one step too far does not return an error: it hard-locks the
> box between one instruction and the next, and the next thing that runs is
> the BIOS. So the search's memory cannot live in the search's process.
>
> ```
> append TRY <what we are about to apply>   <- fsync, file AND directory
> apply it
> run the test
> append OK (or FAIL) <the same thing>      <- fsync
> ```
>
> A `TRY` with no verdict after it is a machine that died mid-test.
> Distinguishing "died" from "still running" is what the boot id is for: a
> dangling `TRY` from a **previous** boot is a crash, one from **this** boot
> is an interrupted run (^C, killed). Those need opposite responses (back off
> versus carry on) and nothing else can tell them apart.
>
> The directory fsync matters for the same reason: a freshly created journal
> whose directory entry never reached the platter reads as "no journal at
> all" after the power cycle, which is exactly the case being survived.

Analysis is a pure function over a record array (`uv_journal_analyze`),
separate from file I/O.

### `osr benchmark cpu` / `osr benchmark sensors`

Throughput, power, thermals, clocks: `lib/benchmark.c` over
`lib/bench/{cpu,power,util}.c`. Its own command rather than a private corner
of the undervolt code, because "what is this machine actually doing" is worth
asking on its own, and the undervolt perf gate then consumes these numbers
instead of growing a second, subtly different measurement.

Flags: `--seconds`, `--json`, `--verbose`, `--save <file>`,
`--compare <file>`, `--install-deps`.

**The headline number for undervolting is ops per watt, not ops/s.**
Throughput barely moves when an undervolt works; what changes is the power
needed to reach it, and therefore how long the part holds boost.

Power has no portable interface on Linux, so it is layered exactly like
`lib/uv/backend.h`: try each source, take the first that answers, and if none
does, **say so rather than invent a number**.

| source | kind | caveats |
| --- | --- | --- |
| RAPL | energy counter (uJ) | accurate, misses no spike; wraps; root-only |
| hwmon | instantaneous (uW) | sampled and averaged; misses what falls between |
| SMU | Ryzen SMU PM table | best on Granite Ridge |
| battery | discharge rate | laptops only, and only on battery |

RAPL has been root-only on most kernels since PLATYPUS.

That difference is why the workload runs as a child process while the parent
polls: an instantaneous source needs sampling throughout, and the polling
loop is also where peak temperature and peak clock come from.

---

## 13. Behaviour tests

Every test under `test/unit_c/` states, by name, what a unit must do:

```c
osr_assert_log_is(&sb,
    "sudo rc-update add cups default\n"
    "rc-update add cups default\n"
    "sudo rc-service cups start\n"
    "rc-service cups start\n",
    "openrc: adds to the default runlevel, then starts");
```

When that fails you are told which promise broke. When you change the
behaviour on purpose you edit a line that says what the behaviour is. A diff
against a recorded run can only say that something changed, never what
promise broke, and it freezes the recording's defects along with the rest.

`test/harness.c` is the sandbox: `$PATH` reduced to stubs that log their own
argv, an environment built from nothing, stdout and stderr kept apart, and
assertions over the complete command list, the output, and the directory a
run left behind. A test links no lib object and drives `build/osr` as a
subprocess, so it survives the unit under it being renamed or split.

**Asserting the COMPLETE command list is the default**, not a substring: what
a verb did to a box is the whole of what it ran, so an extra command is as
much a defect as a missing one.

Where no fixed expectation is possible the test asserts **properties**
instead. `modules_test.c`'s sweep is the clearest example and the single most
valuable assertion in the suite: on a box where every package is already
installed, it runs every module and asserts that not one of them invokes a
package manager. One module forgetting its probe would add minutes to every
rerun of every rice it is in.

## 13a. One core for POSIX and Windows

One `osr.c`, one `lib/`, one `modules/`, one registry, one `lib/pkgmap/`.
`nob.c` builds `build/osr` or `build/osr.exe` from the same sources, and the
whole of what differs is inside the units.

**A subsystem is one file.** Where the two systems answer a question
differently, both answers live in the file that owns the question, under one
`#ifdef`, next to each other: never in a second file and never in a second
tree. `lib/pkg.c` holds the apt/dnf/pacman dispatch and the scoop/choco/winget
one. `lib/ui.c` holds the ANSI step window and the console-API one.
`lib/ui.h`, `lib/module.h`, `lib/fetch.h`, `lib/build.h` are each one header
over two bodies.

**A module is one function.** `int osrm_<name>(void)`, reading its context
through `osr_mod_*`, described by its own `OSR_MODULE` row; `lib/module.c` is
the module runtime on both systems. `modules/fastfetch.c` has a single
`#ifdef`, over the one thing that differs (what to fall back to when a theme
renders nothing).

**A package is a map row.** `lib/pkgmap/windows.map` sits beside `apt.map`
and `pacman.map` and is reached by the same resolver, with the same
`name@facet` ranking: `OSR_PKG=windows` names it exactly as `OSR_PKG=apt`
names apt's. Its one-provider-per-row rule is a trust boundary (scoop, choco
and winget are separate namespaces), enforced by the same code that checks
every row. The one deliberate asymmetry: `windows.map` does **not** fall
through to `any.map`, because those rows name Linux builders and Linux
install scripts; reaching one from Windows would be the wrong answer, not a
shared one.

**A builder is a registry row.** `provide_wezterm` is one name, a row in
`lib/build_release.c`'s table and one in `lib/build_win.c`'s, reached by
`source:provide_wezterm` from either map.

### What genuinely differs, and where it is written down

Each difference is documented at the place it happens:

- **Privilege is per process, not per command** (`lib/module.c`,
  `lib/elevate.h`). There is no `sudo`; a run that needs Administrator
  relaunches itself once, up front, and everything after is elevated. So
  `as_root` and `as_user` are the same act; they stay distinct functions
  because the module still means two different things.
- **There is no `fork`** (`lib/module.c`'s `osr_step`, `lib/apply.c`'s
  `run_layer`). A step's callback runs in this process. The isolation the
  fork bought is stated where it is lost.
- **A command is a line, not a vector** (`lib/module.c`'s `win_cmdline`).
  `CreateProcess` takes one string and the callee re-splits it, so every argv
  is joined and quoted once, in one place.
- **Color may need the console API** (`lib/common.c`'s `osr_color_mode`). A
  Windows 10 console takes ANSI once virtual-terminal processing is on; XP
  and 7 interpret no escape at all.
- **There is one init system** (`lib/service.c`): the SCM, through `sc.exe`.
  `lib/servicemap/` carries no `windows.map` because a Windows service's name
  is the name you use.
- **Nothing re-reads its config on a signal** (`lib/reload.c`). Explorer
  reads its settings at startup. The honest instruction is the one
  `modules/win-tweaks.c` prints (sign out), not a reload that quietly does
  nothing.

## Not doing (and why)

| not doing | why |
| --- | --- |
| byte-level progress bars | package managers will not feed them (§3) |
| TOML/YAML manifests | a newline list is more readable and needs no parser |
| per-commit QEMU CI | too slow; containers carry the per-commit matrix |
| a plugin/hook framework | YAGNI: a module is one C function |
| choosing a provider by its dependencies | the map names one; its module runs first (§4) |
| package removal on switch | risky, and hard to make idempotent |
| provider fallback chains | non-deterministic; explicit tags are predictable |
| pinning `curl \| sh` installers | accept upstream drift for the convenience |

A fallback chain is native -> cargo -> source. An opt-in `osr prune` may
come later.

---

## Open questions

- Is a two-digit numeric prefix (`00/10/20/90/99`) enough ordering headroom
  for every config, or will some need sub-layers?
- The `repo:` / `tarball:` / `brew:` / `flatpak:` providers are still open.
  Which, if any, is worth adding?
