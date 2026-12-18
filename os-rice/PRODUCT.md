# Product

<!-- impeccable:product-schema 1 -->

## Platform

terminal

The design surface is the CLI output of `osr` / `build/osr` /
`build/osr.exe`: the live step window, the five log lines, `osr -h`, error
messages and end-of-run reports. Not web, not native GUI. Proteus (the GUI
theme picker in `../proteus`), the themes' desktop look and the Thunderbird
add-on are out of scope for this file.

## Users

- **Primary: the author**, ricing their own machines: desktops, laptops,
  VMs, a work box, sometimes a barebone or Windows XP target. They run
  `osr install`, `osr switch`, `osr theme` (often from a hotkey) and
  `osr module`, and read the output to know what happened.
- **Secondary: other Linux ricers** who find the repo. They should be able
  to run a rice, apply a theme or write a module from the README and the
  output alone, without asking the author.

## Product Purpose

A DRY, declarative, POSIX-portable installer for unix-like apps, configs and
whole rices. One module, written once, installs across package managers; a
rice is a plain list of what to install. Success is all three, equally:

1. A bare machine goes from nothing to the full desktop in one command, and
   re-running it never breaks anything (idempotency is a hard contract).
2. Switching themes is about a second, with no packages, no network and no
   sudo, and never breaks a running app.
3. Adding a distro, module or theme is a small, obvious change in one place.

## Positioning

Distro variance lives in exactly one place (`lib/pkg.c`, `lib/pkgmap/`,
`lib/detect.c`), never smeared across modules, and Windows is just another
package model built from the same C sources. One C binary carries the core,
every module and the test runner, and bootstraps from `curl | sh` on a box
that has no compiler yet.

## Operating Context

- Runs on fresh Alpine/busybox `ash`, Debian/apt, Arch/pacman, serial
  consoles, `LANG=C`, minimal `TERM`, piped into logfiles and CI, and in
  Windows consoles down to XP, which interpret no escape sequences.
- Long runs are mostly waiting on package managers that own their stdout
  and report no parseable progress.
- `osr theme <name>` is bound to a hotkey, so its output is often never
  seen; failures must still be findable.

## Capabilities and Constraints

- **ASCII-only output** (DESIGN D-2): spinner `-|/`, `[ok]`, `[!!]`, `|` and
  `-` separators. No Unicode glyphs, box drawing or em dashes. Enforced by
  `test/lint.sh`.
- **Color and cursor control only on a TTY** (DESIGN 3): piped, CI or
  `--verbose` output is plain streamed lines with no escape bytes.
- **Progress is counted in modules** (`[03/12]`), never fake byte bars.
- **Five log lines** (`lib/log.c`): info, debug (only with `$OSR_DEBUG`),
  warn, success, error, with the tag padded to 8 columns.
- **Step window** (`lib/ui.c`): spinner over a dimmed tail of the step's own
  output, collapsing to one `[ok]`/`[!!]` line; full output in a per-run log,
  its tail shown on failure. Two bodies: ANSI on POSIX, console API on
  Windows.
- Output names versions: `installing <name> <version>`.
- No em dashes or middle dots anywhere: code, output, docs, commits.

## Brand Commitments

- Name: **os-rice**, command **osr**.
- Voice (inferred from README/DESIGN, confirm if wrong): terse, factual,
  plain English; says what happened and why, no marketing, no emoji.

## Evidence on Hand

- `README.md`, `DESIGN.md`, `AGENTS.md`, `CODE_STYLE.md`.
- `test/unit_c/ui_test.c` specifies the POSIX step window.
- The idempotency matrix passes on apt, apk and pacman.
- No user testimonials, usage numbers or benchmarks exist; do not invent any.

## Product Principles

1. **Readable anywhere.** Output must survive the worst terminal it runs on;
   meaning never depends on color, Unicode or cursor movement alone.
2. **Honest progress.** Show only what is known: module counts, real step
   output, real versions. No fake bars or guessed percentages.
3. **Quiet when it works, loud and specific when it fails.** Success
   collapses to one line; failure shows the tail and points at the log.
4. **Re-runnable without fear.** Output should make a second run's
   "already done" as clear as a first run's work.
5. **One place per concern.** Presentation lives in `lib/ui.c`,
   `lib/log.c` and `lib/common.c`; modules never paint their own output.

## Accessibility & Inclusion

- Status is always carried by text (`[ok]`, `[!!]`, `[WARN]`), with color
  as a redundant cue.
- Works with `LANG=C`, minimal `TERM`, serial consoles and screen readers
  reading a plain log (`--verbose` or piped).
