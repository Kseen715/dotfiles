---
title: i3 desktop component checklist
type: reference
status: reference-not-spec
tags:
  - kind/reference
  - topic/i3
  - topic/x11
  - os/linux
---

# i3wm full desktop - component checklist (distro-agnostic)

> [!info] Reference, not a spec
> What a full X11 desktop needs and why. The i3 modules cite its sections as
> `i3-sugg §N`. Nothing here says what is installed: `rices/i3-rosemary/
> rice.list` and the modules do, and `lib/pkgmap/*.map` has the real
> package name per distro.

Legend: **bold** = the usual pick; `[wl]` = Wayland-only, does **not** work
under i3/X11.

---

## 1. X session core

### 1.1 X server

| Component | Options |
|---|---|
| Server | **`xorg-server`** |
| Session start | **`xorg-xinit`** (`startx`) / a display manager (§1.4) |
| Core utils | **`xorg-xrandr`** `xorg-xset` `xorg-xsetroot` `xorg-xprop` ... |
| Window scripting | **`xdotool`** / `wmctrl` / `xdo` |
| Input config | `xorg-xinput`, `xkeyboard-config`, `/etc/X11/xorg.conf.d/` |
| Keyboard layout | **`setxkbmap`** / `xkb-switch` / `kbdd` (per window) |

- `xinit` is one less daemon; a DM gets you PAM keyring unlock for free.
- `xdotool` is the one every i3 script assumes.
- Layout switch: `setxkbmap -layout us,ru -option grp:alt_shift_toggle`.

### 1.2 Window manager

**`i3`**: i3-gaps merged upstream in 4.22, so `gaps inner 8` works in stock
i3. `i3-wm` ships `i3-msg`, `i3bar`, `i3status`, `i3-nagbar`, `i3-input`,
`i3-save-tree` (layout persistence, useful with `append_layout`).
`sway` `[wl]` reads an i3 config nearly verbatim.

### 1.3 Compositor - **mandatory**

Without one: screen tearing, no transparency/blur, Electron/Chromium flicker,
broken window shadows, video stutter.

| Option | Notes |
|---|---|
| **`picom`** | the standard; version 10+ for `--backend glx` + dual-kawase |
| `picom-ftlabs-git` | AUR fork with animations, closest to Hyprland feel |
| `compton` | dead ancestor of picom, don't |
| `xcompmgr` | minimal, no blur, only if picom breaks on your GPU |

### 1.4 Display / login manager

| Option | Notes |
|---|---|
| **`lightdm`** + `lightdm-gtk-greeter` | lightest full-featured DM |
| `sddm` | Qt, themeable, works fine for X11 sessions |
| `ly` / `emptty` | TUI, tiny, no X deps |
| `greetd` + `tuigreet` | config-as-file; needs a session wrapper for X |
| none: `startx` + `~/.xinitrc` | zero daemons; see the keyring note below |

Without a DM, add `pam_gnome_keyring` to `/etc/pam.d/login` or lose keyring
auto-unlock (§3.5).

### 1.5 Session bus & env propagation

Half of all "app silently does nothing" bugs live here.

```conf
# ~/.config/i3/config - first lines
exec --no-startup-id dbus-update-activation-environment --systemd --all
exec --no-startup-id systemctl --user import-environment DISPLAY XAUTHORITY
```

- `dbus` (or `dbus-broker`)
- `systemd --user`, or `elogind` + `seatd` on non-systemd distros
- `graphical-session.target`: hook user services (polybar, dunst, picom) onto
  it instead of `exec` lines if you want restart-on-crash

---

## 2. The Wayland -> X11 swap table

Each `[wl]` component of a Hyprland desktop, its X11 replacement (bold), and
alternatives:

- `waybar` -> **`polybar`**; `i3status-rust`, `i3blocks`, `i3status`,
  `yambar`, `xmobar`, `tint2`, `eww`
- `wofi` -> **`rofi`**; `dmenu`, `j4-dmenu-desktop`, `albert`, `ulauncher`
- `mako` -> **`dunst`**; `xfce4-notifyd`, `deadd-notification-center`
- `hyprlock`/`swaylock` -> **`i3lock-color`** + `xss-lock`;
  `betterlockscreen` (blurred wallpaper over i3lock-color), `xsecurelock`,
  `slock`, `physlock`
- `hypridle` -> **`xidlehook`**; `xautolock`, `xss-lock` + `xset dpms`
- `hyprpaper` -> **`feh`**; `nitrogen`, `xwallpaper`, `hsetroot`, `variety`
- `hyprpicker` -> **`xcolor`**; `gpick`, `gcolor3`
- `cliphist` -> **`copyq`** (GUI + history + scripting); `greenclip`,
  `clipmenu`, `parcellite`, `autocutsel` (fixes PRIMARY/CLIPBOARD desync)
- `wleave`/`wlogout` -> **a rofi script** (no package); `i3exit`
- `nwg-displays` -> **`arandr`** (GUI) + **`autorandr`** (profiles,
  hotplug); raw `xrandr`
- `luminance` -> **`redshift`**; `gammastep`, `sct`
- `hyprcursor` -> XCursor themes (§4); hyprcursor is unused on X11
- `grim`+`slurp` -> **`flameshot`**; `maim`+`slop`, `scrot`,
  `xfce4-screenshooter`
- `wf-recorder` -> **`obs-studio`**; `simplescreenrecorder`, `peek`,
  `ffmpeg -f x11grab`
- `foot` -> **`ghostty`** / **`wezterm`**; `alacritty`, `kitty`, `st`,
  `xterm` (keep one as a guaranteed fallback)
- `wl-clipboard` -> **`xclip`**; `xsel`

### 2.1 Clipboard notes

X11 has three selections (`PRIMARY`, `CLIPBOARD`, `SECONDARY`) and clipboard
contents **die with the owning process**. Either run a clipboard manager
(`copyq`, `clipmenu`, `greenclip`) or lose text when you close the app you
copied from. This has no Wayland analogue; don't skip it.

---

## 3. The invisible glue - "apps work without problems"

This is the section people skip, then wonder why GParted does nothing and
Firefox can't upload files.

### 3.1 Polkit agent - **mandatory**

Without a running agent, every GUI app needing root fails **silently** (disk
tools, printer config, timeshift, virt-manager, blueman pairing).

| Option | Notes |
|---|---|
| **`polkit-gnome`** | classic, one binary, no deps beyond GTK |
| `mate-polkit` | same, MATE branding |
| `lxqt-policykit` | Qt-native, lighter if you're already Qt-themed |
| `polkit-kde-agent` | pulls in KDE frameworks |

```conf
exec --no-startup-id /usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1
```

Also install `polkit` itself, and check `/etc/polkit-1/rules.d/` if you want
passwordless `udisks`/`NetworkManager` for your user.

### 3.2 XDG desktop portals

Needed by Chromium/Electron and anything sandboxed: file pickers,
screenshare, openURI, notifications, settings (theme/accent).

- `xdg-desktop-portal` (the frontend, always)
- **`xdg-desktop-portal-gtk`**: the backend for i3. Provides FileChooser,
  Settings, Print, AppChooser.
- `xdg-desktop-portal-wlr` `[wl]`: **not** applicable to i3

i3 has no portal backend of its own, so you **must** pin it:

```ini
# ~/.config/xdg-desktop-portal/i3-portals.conf
[preferred]
default=gtk
org.freedesktop.impl.portal.Settings=gtk
```

and export `XDG_CURRENT_DESKTOP=i3`: portals key off it, and it's also what
picks GTK's `prefers-color-scheme`.

Debug: `/usr/lib/xdg-desktop-portal -r -v`,
`busctl --user tree org.freedesktop.portal.Desktop`.

### 3.3 Mounting, trash, removable media

| Component | Options |
|---|---|
| Virtual FS layer | **`gvfs`** (+ `gvfs-mtp` `gvfs-gphoto2` `gvfs-smb` ...) |
| Block device daemon | **`udisks2`** |
| Automount | **`udiskie`** (tray + notifications) / `thunar-volman` |
| Android/MTP | `gvfs-mtp`, `jmtpfs`, `simple-mtpfs` |
| Network shares | `cifs-utils` (SMB), `nfs-utils`, `sshfs`, `rclone` |
| Trash | comes from `gvfs`; CLI: `trash-cli`, `gio trash` |

**Without gvfs, "Move to Trash" errors out in every GTK file manager**, and
the file-picker sidebar shows no devices.

### 3.4 XDG basics

- **`xdg-user-dirs`** + `xdg-user-dirs-gtk`: creates `~/Downloads`,
  `~/Pictures`, ... which browsers' default download path and picker
  sidebars rely on. Run `xdg-user-dirs-update` once.
- **`shared-mime-info`**: the MIME database; without it everything is
  `application/octet-stream`.
- **`desktop-file-utils`**: `update-desktop-database`; without it "Open
  With" is empty.
- **`xdg-utils`**: `xdg-open`, `xdg-mime`, `xdg-settings`,
  `xdg-screensaver`.
- `~/.config/mimeapps.list` is the actual defaults file.

### 3.5 Secrets / keyring

VS Code, Chrome/Chromium, the git credential helper, Nextcloud and Element
all expect a Secret Service on D-Bus.

| Option | Notes |
|---|---|
| **`gnome-keyring`** + `libsecret` (+ `seahorse`) | what everything targets |
| `kwallet` + `kwallet-pam` | if you're Qt-heavy |
| `keepassxc` | can act as a Secret Service provider |

PAM wiring (otherwise you type the keyring password on every login):

```
# /etc/pam.d/login and the DM's file
auth       optional  pam_gnome_keyring.so
session    optional  pam_gnome_keyring.so auto_start
```

Also `gcr` (the prompter UI), and
`exec --no-startup-id gnome-keyring-daemon --start --components=secrets,ssh`
if no DM starts it.

### 3.6 Thumbnails & previews

| Component | Options |
|---|---|
| Thumbnailer service | **`tumbler`** (works standalone via D-Bus) |
| Video thumbs | **`ffmpegthumbnailer`** |
| PDF/PS | `poppler-glib`, `libgsf` |
| RAW photos | `libopenraw` |
| Image loaders | `gdk-pixbuf2` + `webp-pixbuf-loader`, `librsvg`, `libheif` |

Missing pixbuf loaders = blank icons for WebP/AVIF/HEIC everywhere, including
your image viewer and browser downloads panel.

### 3.7 Codecs

`gstreamer` + `gst-plugins-base` `gst-plugins-good` `gst-plugins-bad`
`gst-plugins-ugly` `gst-libav` `gst-plugin-pipewire`, plus `ffmpeg`.
Hardware decode: `libva` + `intel-media-driver`/`libva-mesa-driver`/
`nvidia-vaapi-driver`, `libvdpau`, `vulkan-icd-loader`. Verify with
`vainfo`, `vdpauinfo`.

### 3.8 Autostart

XDG `.desktop` autostart files (installed by nm-applet, blueman, keyring,
etc.) are **not** started by i3 on their own.

- **`dex -a -s /etc/xdg/autostart/:~/.config/autostart/`** runs them.
- `systemctl --user start xdg-desktop-autostart.target` on systemd.
- Plain `exec --no-startup-id` lines: explicit, more maintenance.

---

## 4. Toolkit theming & consistency

i3 has no settings daemon, so **nothing applies your theme unless you install
one**.

- **Settings daemon:** **`xsettingsd`** (tiny, reads
  `~/.config/xsettingsd/xsettingsd.conf`, live-reload with
  `killall -HUP xsettingsd`). GTK4 reads gsettings directly; GTK3 needs
  xsettings or its ini file.
- **GTK:** GTK2 `~/.gtkrc-2.0`, GTK3 `~/.config/gtk-3.0/settings.ini`, GTK4
  `gsettings set org.gnome.desktop.interface gtk-theme ...` +
  `~/.config/gtk-4.0/`. GTK4/libadwaita apps ignore themes unless you use
  `adw-gtk3`; accept that some stay Adwaita.
- **Qt:** **`qt5ct`** + **`qt6ct`** with `QT_QPA_PLATFORMTHEME=qt6ct`;
  `kvantum` with `QT_STYLE_OVERRIDE=kvantum`.
- **Icons:** **`papirus-icon-theme`**, and always `adwaita-icon-theme` as the
  fallback: apps reference its names.
- **Cursors:** set via `~/.icons/default/index.theme` **and**
  `XCURSOR_THEME`; the root-window cursor needs
  `xsetroot -cursor_name left_ptr`.
- **Fonts:** `fontconfig` + Noto (incl. emoji and CJK) + Liberation + a Nerd
  Font. Emoji fallback needs a `fontconfig` rule or emoji render as tofu in
  terminals.
- **HiDPI:** X11 has no per-monitor scaling: `Xft.dpi` in `~/.Xresources`,
  `GDK_SCALE`, `QT_SCALE_FACTOR`. Mixed-DPI multi-monitor is genuinely bad on
  X11.

Session env, in `~/.xprofile` (sourced by DMs and by `~/.xinitrc`):

```sh
export XDG_CURRENT_DESKTOP=i3
export XDG_SESSION_TYPE=x11
export QT_QPA_PLATFORMTHEME=qt6ct
export _JAVA_AWT_WM_NONREPARENTING=1   # Java Swing: grey box without this
export MOZ_USE_XINPUT2=1               # smooth/pixel scrolling in Firefox
export SAL_USE_VCLPLUGIN=gtk3          # LibreOffice looks native
```

---

## 5. Input

| Need | Options |
|---|---|
| Touchpad/mouse | `xf86-input-libinput`; `libinput-gestures` for swipes |
| Keyboard layout | `setxkbmap`, `xkb-switch`, **`kbdd`** (per-window layout) |
| Input method | **`fcitx5`** (+ `-gtk` `-qt` `-configtool` + engines) |
| Numlock at boot | `numlockx` |
| Key remapping | `xcape` (dual-role keys), `keyd` (kernel-level) |
| Emoji picker | `rofimoji` |

An input method needs `GTK_IM_MODULE=fcitx QT_IM_MODULE=fcitx
XMODIFIERS=@im=fcitx`: without them a toolkit falls back to raw XIM and shows
no candidate window, which reads exactly like "fcitx5 is broken". Run only
one of `xcape`, `keyd`, `interception-tools`, `kmonad`: they fight over the
same evdev grabs.

---

## 6. Audio

- **Server:** **`pipewire`** + `wireplumber` + `pipewire-pulse` +
  `pipewire-alsa` (or `pulseaudio`, never both).
- **Mixer:** **`pavucontrol`**; `pulsemixer` (TUI), `pamixer` (CLI).
- **Patchbay / EQ:** `qpwgraph`, `easyeffects`.
- **Firmware:** `sof-firmware` (modern Intel laptops have **no sound at all
  without it**), `alsa-firmware`, `alsa-utils`.
- **MPRIS:** `playerctl`; `mpris-proxy` for Bluetooth headset buttons.

---

## 7. Network, Bluetooth, hardware services

### 7.1 Network

- **`networkmanager`** + **`network-manager-applet`** (`nm-applet`, the tray
  icon; without it no wifi/VPN password prompts in the GUI).
- DNS: `systemd-resolved` / `dnsmasq` / `dnscrypt-proxy`.
- Firewall: `ufw` + `gufw`, `firewalld`, `nftables`.
- Discovery: `avahi` + `nss-mdns` (`.local` hostnames, network printers).
  Without an `mdns` entry in `/etc/nsswitch.conf` a printer appears in CUPS
  but its name never resolves.
- Sharing: `samba`, `nfs-utils`, `kdeconnect`.

### 7.2 Bluetooth

`bluez` + `bluez-utils` + **`blueman`** (`blueman-applet` in the tray).
Enable `bluetooth.service` (`bluetoothd` on runit), plus `bluez-obex` for
file transfer.

### 7.3 Power & thermals

- **`tlp`** (+ `tlp-rdw`) *or* `power-profiles-daemon`, never both.
- `upower` (battery info for bars/notifications), `acpid`, `thermald`
  (Intel), `cpupower`, `powertop`.
- Lid/idle: `systemd-logind` (`/etc/systemd/logind.conf`) or `elogind`.

### 7.4 Backlight & sensors

**`brightnessctl`**; `xbacklight` is often broken on modern drivers.
`ddcutil` for external monitors over DDC/CI, `lm_sensors` for temps in the
bar.

### 7.5 Printing & scanning

`cups` + `cups-pdf` + `system-config-printer` + `avahi`/`nss-mdns`
(driverless network printers) + `gutenprint`/`hplip`; `sane` +
`sane-airscan` + `simple-scan`.

### 7.6 Storage & disks

`gnome-disks` (`udisks2` GUI) / `gparted`; `ntfs-3g`, `exfatprogs`,
`dosfstools`, `f2fs-tools`, `btrfs-progs`; `smartmontools`; `ncdu`/`baobab`
for disk usage.

---

## 8. File management

### 8.1 File managers

| Option | Notes |
|---|---|
| **`thunar`** (+ `thunar-volman`, `thunar-archive-plugin`) | lightest |
| `nautilus` | GNOME; drags in tracker/gnome deps |
| `pcmanfm` / `pcmanfm-qt` | very light |
| `dolphin` (+ `kio-extras`) | best-in-class features, Qt deps |
| **`yazi`** / `ranger` / `lf` / `nnn` | TUI |

Thunar is the lightest full GTK file manager and the best fit for i3.

### 8.2 File pickers - what breaks and why

| App type | Requires |
|---|---|
| GTK3/GTK4 native | `gvfs` (devices/trash sidebar), `xdg-user-dirs` |
| Qt native | `qt6ct` for theming |
| Chromium / Electron | portal + `-gtk` + `XDG_CURRENT_DESKTOP` |
| KDE apps | `kio` + `kio-extras` |
| Java/Swing | `_JAVA_AWT_WM_NONREPARENTING=1` to render |

### 8.3 Archives

`file-roller` (GTK) / `xarchiver` (light), backed by `p7zip` `unrar` `unzip`
`zip` `tar` `xz` `zstd` `lzip` `cabextract`; `atool`/`ouch` for the CLI.

---

## 12. Known X11 gotchas (the "why is this broken" list)

1. **Java/Swing apps show a grey box** -> `_JAVA_AWT_WM_NONREPARENTING=1`
2. **GUI root prompts do nothing** -> no polkit agent running (§3.1)
3. **Chromium file dialog is broken or blank** -> portal not installed or
   `XDG_CURRENT_DESKTOP` unset (§3.2)
4. **Copied text vanishes when the source app closes** -> no clipboard
   manager (§2.1)
5. **"Move to Trash" errors** -> no `gvfs`
6. **Theme applies to some apps only** -> no `xsettingsd` (§4)
7. **Qt apps look ancient** -> `QT_QPA_PLATFORMTHEME` unset (§4)
8. **Tearing during video** -> no compositor / vsync off (§1.3)
9. **Tray icons missing** -> bar's tray module disabled, or two bars fighting
   for the systray owner selection
10. **No sound on a new Intel laptop** -> missing `sof-firmware`
11. **Blank icons for WebP/AVIF** -> missing gdk-pixbuf loaders (§3.6)
12. **Screen never locks on suspend** -> no `xss-lock --transfer-sleep-lock`
13. **Mixed-DPI monitors look wrong** -> X11 limitation; pick one scale
14. **Screensaver kicks in during video** -> apps need `xdg-screensaver`/idle
    inhibit; `xset s off -dpms` as a blunt fix, or `caffeine-ng`
