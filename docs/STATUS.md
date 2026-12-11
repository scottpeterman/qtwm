# qtwm status

Last updated 2026-12-11. qtwm 0.2.0 plus everything merged through PR #11.

## Where it stands

qtwm runs as a real session on bare Xorg (started with `startx` from a text console) on an HP laptop
running Ubuntu 26.04, and nested in Xephyr or Xvfb for development and tests. It is a proof of concept
that is usable day to day for terminals, file managers, editors and browsers.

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
menu entries, and the session wrapper's private D-Bus bus.

### Verified in the sandbox only (Xvfb, Qt 6.4)

- `tests/smoke.sh`: 30/30, including Print and Alt+Print screenshots.
- `tests/apps.sh`: 67/67 with all eight apps.
- The full `startx` chain reproduced with `xinit` and `scripts/qtwm-session` (see
  README-Claude-Sandbox.md): the dark-mode variables reach the startup xterm and every program qtwm
  launches.
- Wallpaper (fill and fit) and xfce4-panel 4.18's default configuration under qtwm on a private bus: both
  panels map as docks, the top one's strut is honored, and the panel finds qtwm through `WM_S0` without
  waiting. `tests/smoke.sh` 32/32.
- The `qtwm-dark` GTK theme renders in Xvfb on GTK 3.24.41, and `qtwm-session` starts `xsettingsd` with it
  once per display.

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

## Backlog

- Theme the selection highlight in the full frame cyan with dark selected text, as qtwm's own menus do.
- Parentless dialogs (Zenity's question dialog) open at the cascade position with a 1 px border; decide
  whether to center small parentless windows.
- `apps.sh`: optionally ignore GLib-CRITICAL lines printed in an app's first second (Mousepad 0.7 prints
  two at start-up with a fresh config).
- Compositing (picom) for antialiased shaped edges and translucency.
- Remember frame style (HUD or porthole) across a qtwm restart.
- Firefox as a snap doesn't start on the session's private bus (`snap run` can't create its systemd scope);
  workaround under test: create the scope with `systemd-run --user --scope` on the user bus.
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

Before the PRs: the initial 0.1.0 (HUD and porthole frames, EWMH basics, client-side-decorated apps,
transient dialogs, fullscreen and maximize, decision log) and the session wrapper that pins toolkits to
X11.
