# qtwm status

Last updated 2026-12-11. qtwm 0.2.0 plus everything merged through PR #15.

## Where it stands

qtwm runs as a real session on bare Xorg (started with `startx` from a text console) on an HP laptop
running Ubuntu 26.04, and nested in Xephyr or Xvfb for development and tests. On the HP it is now a
working desktop: a wallpaper, the dark `qtwm-dark` theme in GTK apps, and xfce4-panel with a task list and
a launcher dock, around the HUD and porthole frames. Still a proof of concept, but usable day to day for
terminals, file managers, editors, system monitors and Chrome.

### Verified on real hardware (HP, Ubuntu 26.04)

`tests/apps.sh` run on the HP: 67 passed, 0 failed, 1 warning (a Mousepad startup assertion, not
qtwm's).

| App | Version | Result |
|---|---|---|
| xterm | 407 | all checks pass |
| xfce4-terminal | 1.1.5 | all checks pass, resize in 10 px steps |
| GNOME Terminal | 3.58 | all checks pass, resize in 8 px steps |
| Konsole | 25.12 | all checks pass |
| Alacritty | 0.16 | all checks pass (real GPU) |
| Mousepad | 0.7 | unsaved-changes dialog: transient, centered, modal focus, focus returns |
| Thunar | 4.20 | minimize, Alt+Tab restore, Alt+F4 |
| Zenity | 4.2 | file chooser and question dialog take keyboard focus |
| Google Chrome | current | runs framed; drag and `_NET_ACTIVE_WINDOW` work |

Also confirmed by hand on the HP: HUD and porthole frames, xfce4-screenshooter, the screenshot keys'
menu entries, and the session wrapper's private D-Bus bus. After PR #13: the Frame shape and Frame colors
menus. After PR #14: the four shapes and their buttons; Tactical's lower-left edge was cut diagonally,
fixed in PR #15.

Confirmed by hand on the HP after PRs #10 and #11:

| Feature | Result |
|---|---|
| Dark mode | Thunar and xfce4-terminal dark once `xsettingsd` was installed; `qtwm-dark` theme in place of Adwaita-dark |
| Wallpaper | A JPEG from `~/.config/qtwm/qtwm.conf`, `mode=fill`, applied with Reload settings (was Reload wallpaper) |
| xfce4-panel | Started from `~/.config/qtwm/autostart`: default top bar (applications menu, task list of every framed window, clock) and the bottom launcher dock; launchers start apps framed |
| Google Chrome | Framed with its own profile (`--user-data-dir=~/chrome-qtwm`). With your desktop's profile, Chrome hands the window to the desktop's running Chrome instead |
| Firefox (snap) | Doesn't start: see Known issues |

### Verified in the sandbox only (Xvfb, Qt 6.4)

- `tests/smoke.sh`: 32/32, including Print and Alt+Print screenshots, the `WM_S0` owner and the published
  wallpaper pixmap.
- `tests/apps.sh`: 67/67 with all eight apps.
- The full `startx` chain reproduced with `xinit` and `scripts/qtwm-session` (see
  README-Claude-Sandbox.md): the dark-mode variables reach the startup xterm and every program qtwm
  launches.
- Wallpaper (fill and fit) and xfce4-panel 4.18's default configuration under qtwm on a private bus: both
  panels map as docks, the top one's strut is honored, and the panel finds qtwm through `WM_S0` without
  waiting.
- The `qtwm-dark` GTK theme renders in Xvfb on GTK 3.24.41, and `qtwm-session` starts `xsettingsd` with it
  once per display.
- Frame styles and palettes (PR #13): the HUD (active and inactive) and porthole frames are pixel-identical
  to before the refactor in `tests/frames.sh` shots, three runs out of three.
- Frame buttons and the Bulkhead and Tactical styles (PR #14): `tests/buttons.sh` 44/44, twice (hover,
  minimize, maximize and restore by button and by double-click, porthole back as a porthole, close, in
  all four styles). `tests/smoke.sh` 32/32 under hud, bulkhead and tactical. A fixed-size window (min =
  max size hints) gets a dimmed maximize button that ignores clicks and double-clicks.

## Known issues

- **Firefox as a snap doesn't start in the session.** `snap run` asks the systemd user manager, over the
  session bus, to put the app in its own `snap.firefox.firefox-*.scope`. The session's private bus has no
  systemd on it, so the scope isn't made and snap-confine refuses: "is not a snap cgroup for tag
  snap.firefox.firefox". Untested workaround: create the scope on the user bus and run Firefox with the
  session's bus and its own profile:

  ```bash
  DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$(id -u)/bus" systemd-run --user --scope -q --unit="snap.firefox.firefox-$(cat /proc/sys/kernel/random/uuid).scope" env DBUS_SESSION_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" firefox --profile "$HOME/ff-qtwm" --no-remote &
  ```

  Fallback: Firefox from Mozilla's APT repository instead of the snap.
- **No keyring in the session.** The private bus has no Secret Service, so Chrome logs
  `org.freedesktop.portal.Secret` errors and keeps saved passwords in its basic store, obfuscated rather
  than encrypted with the login keyring. Fine for a test profile. Likely fix: start `gnome-keyring-daemon`
  from `~/.config/qtwm/autostart`, which then needs unlocking since the session has no PAM login.
- **Browsers share profiles with the desktop login.** Chrome and Firefox lock their profile and hand new
  windows to a copy already running on the desktop. Give each its own profile in the qtwm session.

## Resolved: dark mode didn't reach apps on the HP

**Symptom.** In a `startx` session on the HP, Thunar and xfce4-terminal came up light, without
`GTK_THEME` in their environment.

**Fix (PR #10).** Confirmed on the HP: with `xsettingsd` installed, Thunar and xfce4-terminal come up
dark. `qtwm-session` now sets the theme through XSETTINGS as well as `GTK_THEME`. XSETTINGS belongs to the
X display, so every GTK app on it reads the theme however it was started. The HP was missing
`xsettingsd`; the session script now logs a line when it isn't installed.

**Why the environment alone wasn't enough.** xfce4-terminal and Thunar are single-instance: every later
window, and every shell a terminal opens, comes from the first instance's environment. D-Bus-activated
apps take the bus's environment instead of the caller's. The exact process that dropped `GTK_THEME` on
the HP was never pinned down. It wasn't Qt's GTK platform theme, which doesn't set or unset `GTK_THEME`,
and it wasn't xfce4-terminal or Thunar, which don't unset it either.

**Also in PR #10.** The `qtwm-dark` GTK theme (`scripts/qtwm-gtk-theme`): Adwaita-dark recolored to the
frame palette, navy backgrounds and cyan accents. `QTWM_GTK_THEME` picks another theme.

## Next session

Pick up from here:

1. Try the Firefox workaround above on the HP. If snap-confine accepts the scope, wrap it and the Chrome
   profile in `scripts/qtwm-run`; if not, switch to Mozilla's APT Firefox and document that.
2. Keyring: `gnome-keyring-daemon` from autostart, and how it gets unlocked without a PAM login.
3. Check Tactical's lower-left corner on the HP after PR #15.
4. Then the backlog below.

## Backlog

- Theme the selection highlight in the full frame cyan with dark selected text, as qtwm's own menus do.
- Parentless dialogs (Zenity's question dialog) open at the cascade position with a 1 px border; decide
  whether to center small parentless windows.
- `apps.sh`: optionally ignore GLib-CRITICAL lines printed in an app's first second (Mousepad 0.7 prints
  two at start-up with a fresh config).
- Compositing (picom) for antialiased shaped edges and translucency.
- Remember each window's frame style across a qtwm restart (the default style and palette are in
  `qtwm.conf` now).
- A `qtwm-light` GTK theme that switches with the light frame palette.
- Firefox snap and keyring (see Known issues); then `scripts/qtwm-run` wrappers so panel launchers start
  `chrome` and `firefox` with their own profiles.
- A menu plugin or launcher config in `autostart.example` tuned to qtwm (the default panel's Log Out action
  expects xfce4-session).
- Keyboard focus that follows the mouse, aspect-ratio hints, a top-edge resize on the HUD frame.

## History

| PR | Change |
|---|---|
| #1 | 0.2.0: keyboard bindings, Alt+Tab, minimize, size hints, window and desktop menus, panels, multi-monitor |
| #2 | `tests/apps.sh`: real terminals and GTK apps under qtwm |
| #3 | `apps.sh` problem reports in `~/qtwm-logs/` |
| #4 | `apps.sh`: test environment set before its private D-Bus session, so portal file choosers open on the test display |
| #5 | Screenshots: Print, Alt+Print, Shift+Print, menu entries; saved to `~/qtwm-logs/shots/` |
| #6 | Dark mode for apps in `qtwm-session` (GTK, libadwaita, Qt) |
| #7 | `qtwm-session` runs the session on its own D-Bus bus |
| #8 | qtwm launches programs with its start-up environment and doesn't load the GTK theme plugin; smoke.sh screenshot checks wait for a finished file |
| #9 | Docs: status, open dark-mode issue, sandbox lessons |
| #10 | Dark mode through XSETTINGS (`xsettingsd`) as well as `GTK_THEME`; the `qtwm-dark` GTK theme generated from the installed GTK |
| #11 | Wallpaper, `WM_S0` manager selection, `~/.config/qtwm/autostart` (xfce4-panel example) |
| #12 | Docs: status after testing on the HP |
| #13 | Frame styles and palettes: `FrameStyle` classes in `src/frame_styles.cpp`, cyan / amber / CRT green / light palettes, `[frames]` in `qtwm.conf`, Frame shape and Frame colors menus, `tests/frames.sh` |
| #14 | Bulkhead and Tactical styles; minimize / maximize / restore / close buttons with hover on every style; double-click maximizes; a porthole comes back after maximize or snap; `tests/buttons.sh`; test Xvfb runs with `-noreset` |
| #15 | Tactical: the lower-left edge below the left step is vertical again (a min/max mix-up cut it diagonally) |

Before the PRs: the initial 0.1.0 (HUD and porthole frames, EWMH basics, client-side-decorated apps,
transient dialogs, fullscreen and maximize, decision log) and the session wrapper that pins toolkits to
X11.
