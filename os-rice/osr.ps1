# os-rice/osr.ps1 -- the Windows front end. Mirror of ./osr, the POSIX one,
# and deliberately as thin: bootstrap the build tool if it is missing, build
# build\osr.exe if it is stale, then hand the command straight to it.
#
#   osr.ps1 install <rice> [-Theme <name>]
#                                     install a rice; every argument goes to
#                                     the core, so `install --module <name>`
#                                     works as it does in ./osr
#   osr.ps1 switch  <rice> [-Theme <name>]
#                                     install's engine with OSR_MODE=switch:
#                                     the theme-owned layers are replaced,
#                                     packages are only added
#   osr.ps1 theme   [<name>]          with a name: re-theme what is already
#                                     installed, no packages (hotkey-safe).
#                                     With none: print the current theme.
#   osr.ps1 wallpaper [<path>|-List|-Next]
#                                     show/list/step/set the wallpaper
#   osr.ps1 module <name>... [-Theme <name>]
#                                     install module(s) directly, no rice
#   osr.ps1 module needs [<name>]     what modules need, and is it met
#   osr.ps1 module check <name>       its packages on every distro
#   osr.ps1 list                      list available rices
#   osr.ps1 themes                    list available themes
#   osr.ps1 modules                   list available modules
#   osr.ps1 test                      build + run the unit tests
#   osr.ps1 <anything else>           passed through to build\osr.exe, so every
#                                     core command (detect, pkg, build, state,
#                                     config, ...) is reachable by name
#
# WHY THIS IS SHORT NOW. It used to hold a command table of its own, because
# what it drove was install.exe -- a separate program with a separate option
# set. There is one core now, build\osr.exe, with the same command words the
# POSIX ./osr uses, so this file's whole job is the two things a launcher can
# do that a compiled binary cannot: notice it has not been built yet, and
# build itself.
#
# Bootstraps its own build tool on first use: if build\nob.exe does not exist,
# it is compiled from nob.c with whatever gcc is on PATH. nob.exe then builds
# osr.exe on demand, so a first run here is the only time a build command runs
# by hand at all. Everything lands in build\, never next to the sources -- see
# nob.c's BUILD_DIR.
#
# osr.bat next to this is a thin cmd.exe launcher for it, for anyone who would
# rather type `osr` from an ordinary cmd.exe or double-click.

param(
    [Parameter(Position = 0)]
    [string]$Command = "",

    [Parameter(Position = 1, ValueFromRemainingArguments = $true)]
    [string[]]$Rest = @()
)

$ScriptDir = $PSScriptRoot
Set-Location $ScriptDir

$Osr = Join-Path $ScriptDir "build\osr.exe"

function ErrMsg([string]$msg) { Write-Host $msg -ForegroundColor Red }

function Show-Usage {
    Write-Host "Usage:"
    Write-Host "  osr.ps1 install <rice> [-Theme <name>]"
    Write-Host "  osr.ps1 switch  <rice> [-Theme <name>]  (same engine as install)"
    Write-Host "  osr.ps1 theme   [<name>]         re-theme (a name) or print current (none)"
    Write-Host "  osr.ps1 wallpaper [<path>|-List|-Next]"
    Write-Host "  osr.ps1 module <name>... [-Theme <name>]"
    Write-Host "  osr.ps1 module needs [<name>]    what modules need, and is it met"
    Write-Host "  osr.ps1 module check <name>      its packages on every distro"
    Write-Host "  osr.ps1 list                     list available rices"
    Write-Host "  osr.ps1 themes                   list available themes"
    Write-Host "  osr.ps1 modules                  list available modules"
    Write-Host "  osr.ps1 test                     build + run the unit tests"
    Write-Host ""
    Write-Host "Anything else is passed straight to build\osr.exe, which is the same"
    Write-Host "core the POSIX ./osr drives -- run it with no arguments for the full"
    Write-Host "command list."
    Write-Host ""
    Write-Host "Windows OS passes (they change the system, not your apps -- ask for"
    Write-Host "them by name, they are never part of a rice):"
    Write-Host "  osr.ps1 module win-tweaks    debloat services, Explorer/taskbar/snap, sudo"
    Write-Host "  osr.ps1 module win-update    ask Windows Update to run now"
    Write-Host "  osr.ps1 module win-remove-<part>   take a part of Windows out: bloat (stock"
    Write-Host "                               apps, Copilot, Widgets, telemetry, ads), onedrive,"
    Write-Host "                               productivity, phone-link, nahimic, hibernation, ai,"
    Write-Host "                               yandex-music"
    Write-Host "  osr.ps1 module win-restore-<part>  put it back (all but yandex-music)"
    Write-Host "  osr.ps1 module win-low-power   a power plan for a cool laptop: no CPU boost"
    Write-Host "  osr.ps1 module win-no-idle-sleep  idle only turns the screen off, no sleep"
    Write-Host "  osr.ps1 module win-ssh-path    the user's PATH (winget, gcc) in SSH sessions too"
    Write-Host "  osr.ps1 module english-layout  English as the default of several layouts"
    Write-Host "  osr.ps1 module win-debloat   Raphire's Win11Debloat (third-party)"
    Write-Host "  osr.ps1 module win-winutil   Chris Titus WinUtil (third-party, interactive)"
}

# Ensure-Nob -- compile build\nob.exe from nob.c if it is not there yet,
# creating build\ first: that is the one directory the bootstrap cannot ask nob
# to make for it.
function Ensure-Nob {
    $buildDir = Join-Path $ScriptDir "build"
    if (Test-Path (Join-Path $buildDir "nob.exe")) { return $true }
    $gcc = Get-Command gcc -ErrorAction SilentlyContinue
    if (-not $gcc) {
        ErrMsg "build\nob.exe not found and no gcc on PATH -- install a mingw-w64 gcc (e.g. 'scoop install gcc') and try again"
        return $false
    }
    Write-Host "build\nob.exe not found -- bootstrapping it with gcc..." -ForegroundColor Cyan
    if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }
    & gcc -o build\nob.exe nob.c
    return $LASTEXITCODE -eq 0
}

# Ensure-Osr -- build\osr.exe, up to date, on every run as ./osr does, so a
# `git pull` reaches the binary. Quiet unless the build fails; a failed build
# with an osr.exe already there is a warning, not a stop. OSR_NO_BUILD=1 skips
# the build.
function Ensure-Osr {
    if ($env:OSR_NO_BUILD) { return (Test-Path $Osr) }
    if (-not (Ensure-Nob)) { return (Test-Path $Osr) }
    $out = & .\build\nob.exe 2>&1
    if ($LASTEXITCODE -eq 0) { return $true }
    ErrMsg "[ERROR] osr: nob could not build $Osr"
    $out | ForEach-Object { Write-Host $_ }
    if (-not (Test-Path $Osr)) { return $false }
    Write-Host "[WARN]  osr: running the binary already in build\ instead" -ForegroundColor Yellow
    return $true
}

# Convert-Flags -- the PowerShell spelling of the options into the core's own.
# -Theme is the only one worth translating; everything else passes through, so
# a flag the core grows needs no change here.
# Not named $args: that is PowerShell's automatic variable, which shadows a
# parameter of the same name, so every argument came out empty.
function Convert-Flags([string[]]$argv) {
    $out = @()
    for ($i = 0; $i -lt $argv.Count; $i++) {
        if ($argv[$i] -eq "-Theme" -and $i + 1 -lt $argv.Count) {
            $out += @("--theme", $argv[$i + 1]); $i++
        } elseif ($argv[$i] -eq "-List") { $out += "--list" }
        elseif ($argv[$i] -eq "-Next")  { $out += "--next" }
        else { $out += $argv[$i] }
    }
    return $out
}

switch ($Command) {
    { $_ -in @("install", "switch") } {
        if (-not (Ensure-Osr)) { exit 1 }
        if ($Command -eq "switch") { $env:OSR_MODE = "switch" }
        & $Osr install run @(Convert-Flags $Rest)
        exit $LASTEXITCODE
    }
    "theme" {
        if (-not (Ensure-Osr)) { exit 1 }
        # With no name it is a question, not a command.
        if ($Rest.Count -eq 0 -or $Rest[0].StartsWith("-")) {
            # Read through the core: where the state file lives is its business.
            $cur = & $Osr state get theme
            if ($cur) { Write-Host $cur } else { Write-Host "(none applied)" }
            exit 0
        }
        & $Osr install run --theme-only --theme $Rest[0] @(Convert-Flags @($Rest | Select-Object -Skip 1))
        exit $LASTEXITCODE
    }
    "wallpaper" {
        if (-not (Ensure-Osr)) { exit 1 }
        & $Osr wallpaper @(Convert-Flags $Rest)
        exit $LASTEXITCODE
    }
    "module" {
        if (-not (Ensure-Osr)) { exit 1 }
        if ($Rest -and $Rest[0] -in "needs", "check") {
            & $Osr module @Rest
            exit $LASTEXITCODE
        }
        & $Osr install run --module @(Convert-Flags $Rest)
        exit $LASTEXITCODE
    }
    "list" {
        if (-not (Ensure-Osr)) { exit 1 }
        & $Osr install run --list
        exit $LASTEXITCODE
    }
    "themes" {
        if (-not (Ensure-Osr)) { exit 1 }
        & $Osr install run --list-themes
        exit $LASTEXITCODE
    }
    "modules" {
        if (-not (Ensure-Osr)) { exit 1 }
        & $Osr install run --list-modules
        exit $LASTEXITCODE
    }
    "test" {
        if (-not (Ensure-Nob)) { exit 1 }
        & .\build\nob.exe test
        exit $LASTEXITCODE
    }
    "" {
        Show-Usage
        exit 0
    }
    { $_ -eq "-h" -or $_ -eq "--help" } {
        Show-Usage
        exit 0
    }
    default {
        # Every core command by its own name: detect, pkg, build, config,
        # state, service, fonts, migrate, apply, reload, preflight, git.
        if (-not (Ensure-Osr)) { exit 1 }
        & $Osr $Command @Rest
        exit $LASTEXITCODE
    }
}
