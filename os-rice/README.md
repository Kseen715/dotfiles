---
title: os-rice
type: readme
status: past-MVP
updated: 2026-12-17
tags:
  - kind/readme
  - topic/os-rice
  - topic/theming
  - lang/sh
  - lang/c
  - os/linux
---

# os-rice

A DRY, declarative, POSIX-portable installer for unix-like apps, configs and
whole rices. One module written **once** installs across package managers; a
rice is a plain list of what to install.

**Read next:** [[os-rice/DESIGN|DESIGN]] (the rationale),
[[PLAN_UNIVERSAL]] (the Windows XP tier),
[[os-rice/modules/WINDOWS|the win- modules]], [[archive-decisions]]

`build/osr` is one C binary: the core, every module and the test runner.
`osr` is the POSIX sh front end and the barebone bootstrap; `install.sh` and
`wallpaper.sh` are two-line shims over it. The same sources build
`build/osr.exe` for Windows, with the differences inside each unit under one
`#ifdef` ([[os-rice/DESIGN#13a. One core for POSIX and Windows|DESIGN 13a]]).
The idempotency matrix passes on apt, apk and pacman.

---

## Layout

```text
os-rice/
  osr.c                the command table of the core (build/osr, build/osr.exe)
  lib/                 one unit per subsystem; where Windows answers a
                       question differently, both answers are in that unit
    module.h/.c        the API a module may call, and its runtime
    module_runtime.c   compile/cache/load backend for build/osr-runtime
    modules.c needs.c  the module registry (`osr module`), what each needs
    common.h/.c        strings, paths, files, processes, logging
    cmds.h             one declaration per command entry point
    install.c          `osr install`: the runner, listings, report
    ui.c log.c         the step window, the five log lines
    state.c user.c     ~/.config/osr/state.yaml, the target-user model
    detect.c           every distro and hardware probe
    pkg.c              the pkgmap resolver and the providers:
                       native/script/cargo/aur/source, scoop/choco/winget
    build.c            the source: registry, over one table per group:
    build_*.c            release, vendor, opt, source, win; buildkit.c the
                         POSIX toolkit they share
    ccsrc.c            compilers built from source
    fetch.c tls.c      downloads (curl/wget, WinINet, or BearSSL on XP)
    git.c archive.c    repos and oh-my-zsh; extracting without system tools
    service.c          enable/disable on 4 init systems + the Windows SCM
    config.c render.c  layers, owned blocks, the {{role}} template renderer
    theme.c apply.c    themes, and the theme-only apply (the hotkey path)
    reload.c           tell the running apps to re-read their config
    wallpaper.c        `osr wallpaper`
    preflight.c        the require: predicates
    needs.c            what each module needs, and the facts behind both
    fonts.c gnome.c    Nerd Fonts; GNOME keybindings
    migrate.c          in-place migrations of seeded layers
    update.c elevate.c `osr update`; one privilege prompt per run
    undervolt.c uv/    `osr undervolt cpu` (DESIGN 12)
    wintweak.c         registry, services and app removal for win-*.c
    benchmark.c bench/ `osr benchmark cpu|sensors` (DESIGN 12)
    pkgmap/            logical name -> real package(s), per manager
    servicemap/        logical service -> real unit, per init or distro
  modules/             ONE file per module, never one per OS
    <name>.c           int osrm_<name>(void)
    win-*.c            the Windows OS passes (see WINDOWS.md)
    win-data/          data files those passes carry
    src/               payloads built or applied on the target machine
  rices/<name>/        rice.list: which modules, and which themes
  themes/<name>/       theme.list (palette) + config/ + wallpapers/
  osr                  front-end CLI, and the `curl | sh` barebone entry
  osr.ps1 / osr.bat    the Windows front end
  install.sh           shim: exec ./osr install "$@"
  wallpaper.sh         shim: exec ./osr wallpaper "$@"
  nob.c                the build system; the Makefile only forwards to it
  test/                lint, unit tests, container matrix, XP check
  thirdparty/          vendored single-header libraries (VENDOR.md)
../proteus/            the GUI theme picker (Rust, X11 + Wayland)
```

---

## Usage

```sh
os-rice/osr install gruvbox            # rice for the invoking user
os-rice/osr install --user alice nord  # rice a specific account
os-rice/osr switch nord                # packages accrete; only 90-* config
                                       # and the wallpaper swap
os-rice/osr list
```

Themes are separate from rices: any theme applies onto any rice, in about a
second, with no packages, no network and no sudo. **This is the one to bind
to a hotkey.** See
[[os-rice/DESIGN#6a. Themes are objects, not a folder inside a rice|DESIGN 6a]].

```sh
os-rice/osr theme                      # print the theme in use
os-rice/osr theme nord                 # apply, then reload the running apps
os-rice/osr themes
os-rice/osr wallpaper ~/pic.png        # remembered per theme
os-rice/osr wallpaper --next
proteus                                # the GUI picker (X11 + Wayland)
```

```sh
os-rice/osr module <name>              # one module, nothing else
os-rice/osr modules                    # list them
os-rice/osr module needs [<name>]      # what they need, and is it met here
os-rice/osr update                     # replace osr with the latest release
os-rice/osr update --src               # fetch the sources and rebuild instead
os-rice/osr undervolt cpu probe        # never writes anything
os-rice/osr benchmark cpu
```

`--verbose` streams command output instead of spinners; that is automatic
when stdout is not a TTY, so piping to a logfile stays clean.

Every log line and every command run is also appended, with its time and pid,
to the action log: `/var/log/os-rice.log` when osr may write there (a root
run), else `os-rice-uid<uid>.log` in `$TMPDIR` or `/tmp`, one per user. Set
`$OSR_ACTION_LOG` to choose the file.

On Arch, osr asks before it upgrades the system with `pacman -Syu`, and does
not without a yes. Set `OSR_SYSTEM_UPGRADE=1` or `=0` to answer in advance,
for example where there is no terminal to ask on.

On a barebone box with no clone yet:

```sh
curl -fsSL \
  https://raw.githubusercontent.com/Kseen715/dotfiles/main/os-rice/osr |
  sh -s -- install gruvbox
```

`osr` piped from curl has no checkout around it, so it installs git and a C
compiler, clones the repo to `$OSR_DEST` (default
`~/.local/share/os-rice-dotfiles`) and re-execs itself from there with the
same arguments. Run from inside a checkout it does none of that. To see what
a box is missing without touching it, pipe it with `sh -s -- --check`.

### Thunderbird

`osr module thunderbird` installs the official Thunderbird tarball with an
os-rice patch for photos and contact cards from an LDAP address book. Close
Thunderbird before running the module. It reapplies the patch on upgrades and can patch an existing
installation at the current version; Thunderbird loads the patched code on
the next launch. If Mozilla changes the relevant code, os-rice warns and
installs the official release as shipped.

Photos also appear in message headers and the message list's Cards View.
Thunderbird uses the configured LDAPS directory for addresses in its domain,
and asks the Exchange server when the directory has no photo. Both use the
logins already saved in Thunderbird. A directory login that is also your mail
account uses the mail password, so there is only one to update when it changes.

Clicking a person's photo, name or address above a message opens their card,
laid out like the one in Outlook on the web, with the Contact, Notes and
Organization tabs. It can start a message or a meeting and save the person as
a contact. Thunderbird's own menu for the address stays on right-click.

The module also installs the Exchange quota bar add-on
(`config/thunderbird/ews-quota`) into every profile. It shows mailbox usage
against its quota at the bottom of the folder pane. Usage comes from EWS. The
limit comes from the LDAPS directory, because Exchange does not return it
over EWS. Both use the logins already saved in Thunderbird.

A second add-on (`config/thunderbird/reply-chain`) makes HTML replies and
forwards continue the mail chain the way Outlook does: From/Sent/To/Subject
lines (always in English), then the original message, not a quote.

A third (`config/thunderbird/full-conversation`) shows the whole chain of any
message, your own replies included, in full and newest first. A chain loads out
of sight and then appears in one go. Mail you send or receive joins an open
chain at once. Thunderbird's own conversation view opens only for collapsed
threads, shows one-line previews and does not update. The add-on folds the
history each reply repeats under "•••" and loads long threads as you scroll.
The buttons above a message and its right-click menu act on that message;
Thunderbird's own view applies them to the whole conversation. The view is a
Thunderbird beta: if an update changes it, the previews come back.

Where a profile has TbSync's Exchange ActiveSync provider, the module patches
it to retry a rejected login once, 10 seconds later, before pausing the
account. On-prem Exchange sometimes rejects a correct password once, and the
stock add-on then keeps the account paused until you sign in again. An update
of the add-on undoes the patch until the next run. If its code has changed,
os-rice warns and leaves it as shipped.

---

## Build modes

The default is a full executable with every POSIX module linked in. It runs
without a compiler:

```sh
mkdir -p build
cc -o build/nob nob.c
./build/nob static       # build/osr; same as ./build/nob with no argument
```

The runtime host keeps the same module registry and API but compiles
`modules/<name>.c` on first use, caches the shared object under
`${XDG_CACHE_HOME:-$HOME/.cache}/os-rice/modules/abi-1/` and loads it.
POSIX/Linux only; it needs a compiler for an uncached module
(`OSR_MODULE_CC`, then `CC`, then the first of `cc`, `gcc`, `clang`, `tcc`).
How the cache is keyed, and why it is not a sandbox:
[[os-rice/DESIGN#D-4a. Static and runtime module backends|DESIGN D-4a]].

```sh
./build/nob runtime      # build/osr-runtime
./build/nob both         # both outputs
OSR_C_MODULE_BACKEND=runtime ./osr module flameshot
```

With `$CC` unset, `nob` picks the fastest working compiler of tcc, clang,
gcc, `zig cc` and cc, and caches the answer in `build/cc.detected`.

### Cross-building for Windows (including XP)

`nob` builds for whichever system `$CC` targets, not for the one it runs on,
so a Windows binary is produced from Linux by naming a mingw-w64 cross
driver. The 32-bit driver is the Windows XP tier (`PLAN_UNIVERSAL.md`); the
`_WIN32_WINNT=0x0501` floor is always on for a Windows target:

```sh
CC=i686-w64-mingw32-gcc ./build/nob       # build/osr.exe, XP-compatible
CC=i686-w64-mingw32-gcc ./build/nob test  # builds the tests, runs none
sh test/xp.sh                             # cross-build, check the PE for XP
```

`NOB_TARGET=windows|posix` overrides the guess for a toolchain whose name
says nothing. Objects are not portable between targets, so switching `$CC`
rebuilds the tree: `build/` holds one target at a time.

`test/xp.sh` is the tier's acceptance check and the thing to run after
touching any Windows path: it asserts the linked image is a 32-bit PE with a
4.0 subsystem version, imports only DLLs XP ships, links `msvcrt.dll` rather
than UCRT, and imports no symbol from its post-XP tripwire list. It skips
(exit 0) where no i686 mingw-w64 is installed.

#### HTTPS on XP

XP's schannel stops at TLS 1.0, so WinINet cannot finish a handshake with a
modern host. On a pre-Vista Windows an `https://` URL goes through
`lib/tls.c` instead: TLS 1.2 over ws2_32 with the vendored BearSSL and the
Mozilla CA bundle compiled in (`thirdparty/VENDOR.md`). Everything else keeps
WinINet. `OSR_TLS=bearssl` forces the XP path anywhere, which is how it is
exercised without an XP box:

```sh
OSR_TLS=bearssl wine build/osr.exe net get https://example.com
OSR_TLS=bearssl wine build/osr.exe net final-url \
    https://github.com/cli/cli/releases/latest
```

> [!note] Still not run on real hardware
> The above is a cross build exercised under Wine. Nothing here has been run
> on an actual Windows XP install; see PLAN_UNIVERSAL.md's phase 2.

---

## Supported compiler targets

The tree builds and passes its tests with tcc, gcc and clang. The other
compilers below are installed by `osr module <name>`; each module's header
comment has the details. Measured with `nob -t` (serial, timed). Lower is
faster; the ratio is against **that host's** gcc.

### Working

x86_64:

| Compiler | Notes | Compile time | Output size |
| --- | --- | --- | --- |
| [tcc] 0.9.27 | - | 0.062x | 1.033x |
| [lacc] | needs the module's preprocessor patch | 0.166x | 1.730x |
| [cproc] + [QBE] | accepts every `nob` flag | 0.315x | 0.910x |
| [pcc] 1.2.0.DEVEL | - | 0.368x | 1.038x |
| [clang] 21.1.8 | - | 0.682x | 0.935x |
| [gcc] 15.2.0 | - | **BASE** | **BASE** |
| [zig] 0.14.1 (clang 20.1.8) | - | 1.579x | 2.395x |

QBE's arm64 backend does not carry over: on aarch64 cproc compiles a hello
world, but every os-rice unit dies in the kernel headers.

x86 / i386:

| Compiler | Notes | Compile time | Output size |
| --- | --- | --- | --- |
| [lcc] (drh) | - | 0.350x | 0.799x |
| [gcc] 15.2.0 `-m32` | `gcc-multilib`, `libc6-dev-i386` | **BASE** | **BASE** |

aarch64:

| Compiler | Notes | Compile time | Output size |
| --- | --- | --- | --- |
| [tcc] 0.9.27 | - | 0.078x | 1.207x |
| [gcc] 13.3.0 | - | **BASE** | **BASE** |
| [clang] 18.1.3 | - | 0.811x | 0.922x |
| [zig] 0.16.0 (clang 21.1.0) | - | 1.642x | 2.693x |

### In testing

| Compiler | Targets | Notes |
| --- | --- | --- |
| [SmallerC] | i386, 16-bit x86 | own libc, no `<dirent.h>`, no `-std=c89` |
| mingw-w64 | Windows PE | cannot be judged from a Linux box |
| [OrangeC] | Windows PE | same |

### Not working

| Compiler | Why it cannot build os-rice |
| --- | --- |
| [amacc] | ARM32 JIT for a C subset; no `-c` |
| [arocc] | front end only; codegen is a TODO |
| [Artfuscator] | an LLVM obfuscating backend, not a compiler |
| [bcc] | no libc |
| [chibicc] | cannot find or parse the compiler-private headers |
| [CompCert] | no binaries; Coq/opam build; research licence |
| [Cuik] | alpha; rejects `nob`'s flags; breaks `<linux/limits.h>` |
| [faucc] | 16/32-bit; `cc1` cannot parse glibc's headers |
| [sdcc] | targets microcontrollers only |
| [shecc] | ARMv7/RV32 only; own libc, aborts on `<stdio.h>` |
| [ts-c-compiler] | unfinished; 16-bit x86 only |
| [wrecc] | unfinished |
| [xcc] | own libc, no `<dirent.h>` |

[tcc]: https://bellard.org/tcc/
[lacc]: https://github.com/larmel/lacc
[cproc]: https://github.com/michaelforney/cproc
[QBE]: https://c9x.me/compile/
[pcc]: http://pcc.ludd.ltu.se/
[clang]: https://clang.llvm.org/
[gcc]: https://gcc.gnu.org/
[zig]: https://ziglang.org/
[lcc]: https://github.com/drh/lcc
[SmallerC]: https://github.com/alexfru/SmallerC
[OrangeC]: https://github.com/LADSoft/OrangeC
[amacc]: https://github.com/jserv/amacc
[arocc]: https://github.com/Vexu/arocc
[Artfuscator]: https://github.com/JuliaPoo/Artfuscator
[bcc]: https://github.com/realchonk/bcc
[chibicc]: https://github.com/rui314/chibicc
[CompCert]: https://github.com/AbsInt/CompCert
[Cuik]: https://github.com/RealNeGate/Cuik
[faucc]: https://github.com/FAU-AS-MOS/FAUcc
[sdcc]: https://sdcc.sourceforge.net/
[shecc]: https://github.com/sysprog21/shecc
[ts-c-compiler]: https://github.com/Mati365/ts-c-compiler
[wrecc]: https://github.com/PhilippRados/wrecc
[xcc]: https://github.com/tyfkda/xcc

---

## How it works

- **A package has a method, not just a name.** A `pkgmap` row may carry a
  provider tag (`script:`, `source:`, `cargo:`, `aur:`); untagged names pass
  through unchanged
  ([[os-rice/DESIGN#4. Provider-tagged install methods|DESIGN 4]]).
- **Every module describes itself.** Its file says which systems it is for,
  whether it reads the theme and what it needs (kernel, glibc, arch, driver,
  desktop, session), checked before it runs
  ([[os-rice/DESIGN#10. Rice preconditions - declare, fail before mutation|DESIGN 10]]).
- **Service name, per init.** One `osr_service_enable("bluetooth")` reaches
  `bluetooth.service` on systemd and `/etc/sv/bluetoothd` on runit through
  `lib/servicemap/`; no module branches on the init system.
- **Idempotent by contract.** A rerun skips what is current, upgrades a
  package alone only where that is safe, and never errors
  ([[os-rice/DESIGN#2. Idempotency - a hard contract|DESIGN 2]]).
- **Config layered by ownership.** `00-env` is the user's, `10-30` the
  dotfiles', `90-theme` the theme's, `99-local` the machine's
  ([[os-rice/DESIGN#5. Config layering - every config, not just zsh|DESIGN 5]]).

---

## Writing a module

A module installs one thing: a C translation unit `modules/<name>.c`.

```c
/* modules/flameshot.c */
#include "../lib/module.h"

OSR_MODULE("flameshot", flameshot, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)
OSR_PACKAGES(flameshot, "Installing screenshot tools",
             "flameshot maim slop xclip")
```

That file is all there is to add: `nob` reads the `OSR_MODULE` row of every
`modules/*.c` and makes the registry and its own source list from them. What
the module needs of the machine goes under it, one row each, for example
`OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)`. Another module it cannot work
without is a row too, `OSR_NEED("module", "==", "dkms", NEED_FAIL)`: that one
and whatever it needs run first. An app that comes from its
GitHub releases names them in an `OSR_RELEASE` row. A module that does more than
install packages has a function, `int osrm_flameshot(void)`, in place of
`OSR_PACKAGES`. `lib/module.h` explains each.

A package whose name differs between distros also takes a row in
`lib/pkgmap/<mgr>.map`. `osr module check flameshot` shows what each package
becomes on every distro and which names do not exist there (it asks
repology.org; `?` marks a name it cannot look up). `sh test/glibc.sh` compares the glibc rows with the newest
releases.

Static builds link the source into `build/osr`; runtime builds use the
registry as their allowlist and compile the source only when requested.
Everything a module may call is `lib/module.h`: packages (resolved through `lib/pkgmap/`),
steps, services, running commands as root or as the user, the config-file
primitives, and the detected facts.

What each module must do is stated in `test/unit_c/modules_test.c` and its
neighbours, by name, against a sandbox whose `$PATH` is a directory of
logging stubs: the argv log a module produces IS what it did to the box.

---

## Adding to a rice

- **An app/module:** one line in `rices/<name>/rice.list` (that count is the
  progress-bar denominator).
- **A package that differs per distro:** one row in `lib/pkgmap/<mgr>.map`.
- **A new rice:** `rices/<name>/rice.list`, naming its `theme:` and
  `themes:`.
- **A new theme:** `themes/<name>/theme.list` (the palette), plus
  `wallpapers/`. Templates live beside each app's dotfiles, one per app,
  never one per theme.

---

## Desktops

- [[os-rice/rices/arch-hyprland-glass/arch-hyprland-glass|arch-hyprland-glass]]:
  Wayland/Hyprland "glass" desktop, Arch + systemd only.
- [[os-rice/rices/i3-rosemary/i3-rosemary|i3-rosemary]]: i3/X11 in a muted
  rose palette, Void + Debian/Ubuntu.
- [[os-rice/rices/gruvbox/gruvbox|gruvbox]], `xin`, `catppuccin`, `nord`:
  shell/CLI rices, no DE.

[[os-rice/i3-sugg|i3-sugg]] is the reference for what an X11 desktop needs,
and why; the i3 modules cite it.

---

## Testing

```sh
sh os-rice/osr test                # lint + the C unit tests
sh os-rice/test/matrix.sh gruvbox  # docker/podman double-run idempotency
OSR_TEST_IMAGES="alpine:latest" sh os-rice/test/matrix.sh
```

Every test is a C behaviour test under `test/unit_c/` that states what a unit
must do, run against a sandbox of argv-logging stubs; how and why is
[[os-rice/DESIGN#13. Behaviour tests|DESIGN 13]].

The test binaries run in parallel, one per hardware thread by default;
`-j N` / `--jobs N` / `NOB_JOBS` caps it, and `-t` (per-command timing)
forces `-j 1`. Every sandbox is its own `mkdtemp`, and each test's output is
captured to `build/test/<name>.log`.

The readout is pytest's: one line per binary, one character per assertion, a
running percentage, and every failure's detail gathered under
`==== FAILURES ====` at the end.

```text
  detect_test     ................................ [  8%]
  net_test        ........F.......                 [ 14%]

  ==== 1 failed, 1701 passed in 4.13s ====
```

`nob -v test` turns the dots off and the binaries narrate every assertion
again, which is the mode for writing an expectation. Add `OSR_TEST_DUMP=1`
to print the whole actual command log on a failed comparison instead of only
the first line that differed. `NO_COLOR` and a non-tty both drop the colour.

CI runs lint and the unit tests on every push, and the matrix across
debian/alpine/arch/fedora (`.github/workflows/os-rice-ci.yml`).

> [!warning] Unit-tested is not verified
> Modules needing a GPU, a display, a real kernel or a hypervisor are
> unit-tested, but only a real machine or a QEMU boot exercises them end to
> end; see
> [[os-rice/DESIGN#9. Testing - containers plus QEMU, no real machine|DESIGN 9]]

---

## Out of scope

The `repo:` / `tarball:` / `brew:` / `flatpak:` providers, and `osr prune`
(package removal on rice switch: switching is additive on purpose). See
[[os-rice/DESIGN#Not doing (and why)|DESIGN, Not doing]] and
[[archive-decisions#A3]].
