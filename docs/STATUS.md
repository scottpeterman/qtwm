# qtwm status

Last updated 2026-12-11. qtwm 0.2.0 plus everything merged through PR #8.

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

## Open issue: dark mode doesn't reach apps on the HP

**Symptom.** In a `startx` session on the HP, Thunar and xfce4-terminal come up light. Running
`export GTK_THEME=Adwaita:dark` in a terminal and starting `thunar` from that same terminal (after
`thunar -q`) makes it dark. So GTK and the theme work; the variable isn't reaching the apps.

**What the HP has shown so far** (before PR #8 was merged):

- `~/.xinitrc` is correct: it exports `GTK_THEME=Adwaita:dark` and execs `scripts/qtwm-session`.
- A shell in the session had `QTWM_SESSION_BUS=1` and the session's private bus address, but an empty
  `GTK_THEME`. Its parent terminal's environment had no `GTK_THEME` either.
- Thunar (pid 49128) and xfce4-terminal (pid 48684) were on the session's private bus and `DISPLAY=:2`,
  without `GTK_THEME`.
- No shell startup file sets or clears `GTK_THEME` (checked `~/.bashrc`, `~/.profile`,
  `~/.bash_profile`, `/etc/bash.bashrc`, `/etc/environment`, `/etc/profile.d/*`).

**Fixed along the way, but not the cause on the HP:**

- PR #7: single-instance apps were handing their windows to copies on the desktop login's D-Bus bus.
  The session now has its own bus.
- PR #8: qtwm launched programs with its live environment and loaded Qt's GTK theme plugin into
  itself. It now launches with a snapshot taken at start-up and doesn't load the plugin. Still light
  on the HP after this.

**Not yet known:** which process in the chain loses `GTK_THEME`. The sandbox can't reproduce it (the
same chain keeps the variable there), so the remaining differences are the HP's newer Qt, GTK and
D-Bus, and whatever launched the light apps.

**Next checks, on the HP, in the qtwm session:**

1. Confirm the running qtwm is the PR #8 build and what it captured:
   `grep "launch environment" ~/qtwm.log | tail -1`
2. Start `thunar &` from a fresh terminal, then trace where the variable disappears. This lists Thunar
   and each parent up to xinit, with each one's `GTK_THEME`:

   ```bash
   p=$(pgrep -n thunar); { while [ "$p" -gt 1 ]; do echo "$p $(cat /proc/$p/comm) GTK_THEME=$(tr '\0' '\n' </proc/$p/environ 2>/dev/null | sed -n 's/^GTK_THEME=//p')"; p=$(awk '{print $4}' /proc/$p/stat); done; } > ~/env-chain.txt
   ```

   The first process without the variable is the one dropping it. `/proc/PID/environ` shows a process's
   environment as it started, so a process that has it in `/proc` but launched a child without it
   changed its own environment while running.
3. Repeat step 2 for a terminal opened with Super+Return and for the startup xterm, to see whether the
   two launch paths differ.

**Workaround until then:** `export GTK_THEME=Adwaita:dark` in the terminal you launch apps from.

## Backlog

- Resolve the dark-mode issue above.
- Parentless dialogs (Zenity's question dialog) open at the cascade position with a 1 px border; decide
  whether to center small parentless windows.
- `apps.sh`: optionally ignore GLib-CRITICAL lines printed in an app's first second (Mousepad 0.7 prints
  two at start-up with a fresh config).
- Compositing (picom) for antialiased shaped edges and translucency.
- Remember frame style (HUD or porthole) across a qtwm restart.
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

Before the PRs: the initial 0.1.0 (HUD and porthole frames, EWMH basics, client-side-decorated apps,
transient dialogs, fullscreen and maximize, decision log) and the session wrapper that pins toolkits to
X11.
