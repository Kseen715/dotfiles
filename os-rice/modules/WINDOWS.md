---
title: The win- modules
type: readme
tags:
  - kind/reference
  - topic/os-rice
  - topic/windows
  - lang/c
  - os/windows
---

# The `win-` modules

OS-level passes over a Windows machine: debloat, tweaks, updates
(`modules/win-*.c`).

These are **not** app modules. `modules/fastfetch.c` and its siblings install
a program and paint its config; nothing here installs anything or has a theme
layer: each one changes the operating system. That is what the `win-` prefix
says, and it is a prefix rather than a folder because every module in this
repo is one file in `modules/`, whichever operating systems it runs on (see
[[PLAN_UNIVERSAL]] ([[archive-decisions#D12|D12]])). They are asked for by
name, never listed in a `rice.list`. A `--theme-only` run treats every one of
them as a no-op, on purpose.

They are ordinary modules in every other respect: `int osrm_win_tweaks(void)`,
an `OSR_MODULE` row each, run by the same `osr module run` as any other. The
row says `OSR_WINDOWS`, so the name is not offered on a system where it
would do nothing; see
[[os-rice/DESIGN#13a. One core for POSIX and Windows|DESIGN 13a]].

```powershell
.\osr.ps1 module win-tweaks     # services + Explorer/taskbar/snap + sudo
.\osr.ps1 module win-remove-bloat   # stock apps, Copilot, Widgets, telemetry, ads
.\osr.ps1 module win-restore-bloat  # and back
.\osr.ps1 module win-update     # ask Windows Update to run now
.\osr.ps1 module win-debloat    # Raphire's Win11Debloat  (third-party)
.\osr.ps1 module win-winutil    # Chris Titus WinUtil     (third-party)
```

`win-remove-<part>` takes one part of Windows out and `win-restore-<part>` puts
it back; both are in `modules/win-remove-<part>.c`, over one table:

| module | removes or turns off | what goes with it |
| --- | --- | --- |
| `win-remove-productivity` | Teams, new Outlook, To Do, Sticky Notes | unsynced notes |
| `win-remove-phone-link` | Phone Link, Cross Device | phone integration |
| `win-remove-onedrive` | OneDrive | refuses while an account is linked |
| `win-remove-yandex-music` | Yandex Music (Store) | the app; no restore, it is not a part of Windows |
| `win-remove-nahimic` | the Nahimic service | vendor audio effects |
| `win-remove-hibernation` | hibernation, `hiberfil.sys` | Fast Startup |
| `win-remove-ai` | the `WSAIFabricSvc` service | Windows AI features |

`win-low-power` makes and selects a power plan, `Low power`, for a cool, quiet
laptop: a copy of Balanced with CPU boost off, a stronger preference for saving
and the fan running before throttling when plugged in. Peak speed drops to the
base clock. `powercfg /setactive SCHEME_BALANCED` goes back.

`win-no-idle-sleep` turns off sleep and hibernation on idle in every power plan,
plugged in and on battery: only the screen turns off. The lid and the power
button still put the PC to sleep.

`win-ssh-path` adds the user's PATH, where winget and its packages are, to
Windows PowerShell and PowerShell 7 in SSH sessions, through a line in each
one's profile. It sets the account's execution policy for Windows PowerShell to
`RemoteSigned` where scripts are off, as a profile is a script.

`english-layout` has no prefix, as it runs on GNOME too: where there are several
keyboard layouts, it makes the English one the default from the next sign-in.

> [!warning] Two modules, one file
> `win-winutil` has no `win-winutil.c`; it lives in `modules/win-debloat.c`
> beside `win-debloat`, since the two differ only in which script is fetched.

All of them need Administrator for most of what they do and ask for it once, up
front, through `lib/elevate.c`: the same single UAC prompt the rest of a run
uses. `win-tweaks` degrades gracefully if you decline: the eleven per-user
(HKCU) settings still apply, and the services and the machine-wide `sudo` row
are skipped with one warning.

## Not `win11`

Almost nothing here is Windows 11 specific, so these modules are not named
for 11:

| scope | rows |
| --- | --- |
| XP, Vista, 7 | `HideFileExt`, `Hidden`, `DontPrettyPath`, `DisallowShaking` |
| XP, Vista, 7 | the `WSearch`, `SysMain`, `DPS`, `Fax`, `wuauserv` services |
| Windows 10+ | `SnapAssist`; the `DiagTrack`, `dmwappushservice` services |
| Windows 10+ | `usoclient` in `win-update.c`; both tools in `win-debloat.c` |
| Windows 11 only | `EnableTaskGroups`, `EnableSnapBar`, `DITest` |
| Windows 11 only | `EnableSnapAssistFlyout`, `TaskbarEndTask`, `sudo` (24H2+) |
| Windows 10 only | `ShowCortanaButton`: 11 has no such button |

Rows apply unconditionally rather than being gated on a detected version.
That is safe in one direction only, which is the reason for the choice:
writing an Explorer value this build ignores, or creating the `Sudo` key on a
build with no sudo, does nothing at all, while guessing a version wrong and
skipping a setting the machine did want fails silently.

## `win-remove-bloat` or `win-tweaks`

`win-remove-bloat` takes out what breaks nothing else: apps nobody asked for
(from every account and from the image new accounts are made from), the
Copilot desktop app, Widgets, `DiagTrack`, `MapsBroker`, suggested content and
Edge's launch at sign-in. `win-tweaks` is a matter of taste: it also turns off
Windows Search, SysMain and the troubleshooters, and changes Explorer. Neither
needs the other.

Restoring installs the apps from the Store through winget, for the account that
runs it: they do not return to the image new accounts are made from. Policies
are deleted, services go back to Automatic, suggested content is switched on.

## How `win-tweaks.c` is built

The registry rows and the service rows are two tables in `win-tweaks.c`.
Every setting is a row, including two that are deliberately switched off
(`DontPrettyPath` and the Fax service). `test/unit_c/wintweak_test.c` asserts
the tables row by row, so a lost or flipped setting fails the build rather
than a desktop.

The verbs (write a registry DWORD, set a service's start type, remove an app)
are in `lib/wintweak.h`, shared by the `win-` modules: nothing there knows what
a good tweak is, nothing in a module knows how a registry write works. Apps and
scheduled tasks go through Windows PowerShell, which is their only supported
interface; the registry and services never do.

## `win-data/`

Two saved tool profiles, kept as data because re-deriving a tweak selection
by hand is exactly the work this repo exists to avoid.

- **`ooshutup10.cfg`**: a saved profile for [O&O ShutUp10++]. That tool is
  not installed or driven by anything here; load this file in it (`Actions`
  -> `Import settings`) or apply it headlessly with
  `OOSU10.exe ooshutup10.cfg /quiet`.
- **`winutils.json`**: a saved tweak selection for Chris Titus's WinUtil,
  matching what `win-winutil` launches. WinUtil imports it from its own
  `Settings` -> `Import` menu. `win-winutil` does not pass it: a config that
  silently applies a dozen system tweaks is something to click through, not
  something a module should hand over on your behalf.

[O&O ShutUp10++]: https://www.oo-software.com/en/shutup10
