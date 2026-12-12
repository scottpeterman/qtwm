# Working on qtwm in a Claude sandbox

Notes for a headless Linux sandbox session (no display, no GPU, Ubuntu-based).

## Packages

```bash
apt-get install -y qt6-base-dev libxcb1-dev libxcb-cursor0 pkg-config cmake g++ xvfb xterm x11-utils xdotool imagemagick wmctrl tint2
```

For the GTK test client: `apt-get install -y python3-gi gir1.2-gtk-3.0`. If apt can't find
`gir1.2-gtk-3.0`, run `apt-get update` first.

For the dark-mode theme: `apt-get install -y xsettingsd`. To check `qtwm-dark`, generate it with
`/usr/bin/python3.12 -I scripts/qtwm-gtk-theme ~/.themes/qtwm-dark`, then run a GTK window under Xvfb
with `GTK_THEME=qtwm-dark` and with `GTK_THEME=Adwaita:dark` and compare screenshots (`import -window
root`). Both log "Could not load a pixbuf from .../check-symbolic.svg": the sandbox has no SVG pixbuf
loader, so the check boxes draw without their SVG check marks there. That's the sandbox, not the theme.

## Python version mismatch

The sandbox's default `python3` may be a newer interpreter (for example `/usr/local/bin/python3`, 3.13)
than the one the distro's `python3-gi` was built for. If `import gi` fails with
"cannot import name '_gi' from partially initialized module", run the test client with the distro
interpreter instead:

```bash
ls /usr/lib/python3/dist-packages/gi/_gi.cpython-*.so
/usr/bin/python3.12 tests/gtkapp.py dialog quit
```

## Smoke test

`tests/smoke.sh` starts its own Xvfb, runs qtwm and checks window handling with xdotool, xprop and
wmctrl: client lists, WM_STATE, minimize and restore, focus fallback, the key bindings, Alt+Tab,
size hints on resize requests, panel struts (when tint2 is installed), Alt+F4 and the save set.

```bash
cmake -S . -B build && cmake --build build && tests/smoke.sh ./build/qtwm 57
```

It prints PASS or FAIL per check and exits non-zero on any failure. The second argument is the
display number; pick a free one.

Give test xterms `-e sleep 600`: an interactive shell rewrites the title from its prompt, and the
title is how the checks find windows.

Start every test Xvfb with `-noreset`. Without it Xvfb resets whenever its last client disconnects, so
the `xdpyinfo` used to wait for the server leaves it mid-reset and qtwm, started right after, sometimes
fails with "could not connect to display" and aborts. The test scripts all do this.

`smoke.sh` assumes the default HUD frame. Under `QTWM_FRAME_STYLE=porthole` two of its checks fail by
design (the porthole keeps its client square, so exact-size checks can't match); the other styles pass.

## Frame tests

`tests/buttons.sh ./build/qtwm 60` clicks every frame button in every style; it finds the buttons from
the "buttons 0x... frame=... close=x,y,w,h" lines in qtwm's log. `tests/frames.sh --sheet ./build/qtwm 59
/tmp/frames` builds a contact sheet of every style in every palette; look at it after any drawing change.

## App test

`tests/apps.sh` runs real terminals and GTK apps under qtwm (see README, Testing). To install the apps:

```bash
apt-get install -y --no-install-recommends xfce4-terminal gnome-terminal konsole alacritty mousepad thunar zenity dbus-x11 at-spi2-core
tests/apps.sh ./build/qtwm 58
```

- The sandbox runs as root, so Mousepad and Thunar show a red "root account" banner. It doesn't affect
  the checks.
- The `gnome-terminal` launcher is a Python script and hits the Python version mismatch above. The test
  uses `gnome-terminal.real` when it exists, which takes the same arguments.
- The sandbox's locale is `C`; the test switches to `C.UTF-8`, which GNOME Terminal requires.
- Alacritty renders with Mesa's software rasterizer under Xvfb. That's fine for these checks.
- The sandbox has no `XDG_RUNTIME_DIR`; the test makes a private one so Qt doesn't log a warning that
  would show as WARN.
- Results go to `/root/qtwm-logs/apps-latest/report.md`. To check the report itself, copy the script,
  break one check with sed (for example `MAXIMIZED_VERT` to `MAXIMIZED_NOPE`, or add
  `kill -SEGV $QTWM_PID` after `super+Down` for a qtwm crash and restart), and run the copy with
  `QTWM_APPS_OUT` set to a scratch folder.
- A full run of all eight apps takes about 50 seconds.

## Headless runs

Use Xvfb, not Xephyr. Pick a display number that's free.

```bash
cmake -S . -B build && cmake --build build
Xvfb :5 -screen 0 1100x700x24 & sleep 1
export DISPLAY=:5
QTWM_LOG=/tmp/qtwm.log ./build/qtwm & sleep 1
xterm -geometry 60x12+40+40 & sleep 1
```

## Checking results without a screen

- Frame geometry: `xwininfo -root -tree | grep '"qtwm": ("qtwm"'`. Frames are the top-level windows
  with class qtwm, and each client is a child of its frame.
- EWMH detection: `wmctrl -m` should print `Name: qtwm`.
- Window state: `xprop -name "<title>" _NET_WM_STATE _NET_FRAME_EXTENTS _MOTIF_WM_HINTS`
- Decisions: `cat /tmp/qtwm.log`
- Screenshot: `import -window root /tmp/shot.png`, then crop and enlarge for detail
  (`convert shot.png -crop WxH+X+Y -filter point -resize 200% zoom.png`).

## Driving the keyboard

Xvfb's default keymap has Super_L on Mod4, so `xdotool key super+Up` reaches qtwm's grabs. For Alt+Tab,
hold Alt across the Tab so the cycle commits on the release: `xdotool keydown alt key Tab keyup alt`.

## Driving the mouse

`xdotool` works against Xvfb. Points that are useful for a frame at `X,Y` with size `W,H`:

- HUD title bar (move, or double-click to switch to porthole): `X+80, Y+13`
- HUD close X: `X+W-12, Y+13`
- HUD resize grip, inside the shaped area on the bottom border: `X+W-16, Y+H-4`
- Porthole resize: anywhere in the rim right of the client

- HUD left or right edge resize: `X+3` or `X+W-3`, below the title bar
- Window menu: right-click the title bar. Desktop menu: right-click an empty spot.
- Super+drag: `xdotool mousemove PX PY keydown super mousedown 1 mousemove QX QY mouseup 1 keyup super`

The corner cuts are outside the window shape, so clicks there go to the window underneath.

## Reproducing a startx session

`xinit` with a throwaway home reproduces the real-hardware chain (xinit, `~/.xinitrc`, `qtwm-session`,
its private D-Bus bus, qtwm, the startup xterm) under Xvfb:

```bash
apt-get install -y xinit
H=$(mktemp -d /tmp/home.XXXX); mkdir -p $H/github; ln -s "$PWD" $H/github/qtwm
printf 'exec "$HOME/github/qtwm/scripts/qtwm-session"\n' > $H/.xinitrc
(cd $H && env -i HOME=$H PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin USER=root SHELL=/bin/bash LANG=C.UTF-8 TERM=linux xinit $H/.xinitrc -- /usr/bin/Xvfb :66 -screen 0 1280x800x24 &)
```

To see the environment qtwm gives programs it launches, add
`export QTWM_TERMINAL=/tmp/dumpenv.sh` to that `.xinitrc` (a script that runs `env > /tmp/qtwm-launch-env.txt`)
and press Super+Return. `/proc/PID/environ` only shows a process's environment from when it started,
not changes it made to itself afterwards.

## Lessons from real-hardware runs

- **Set environment before starting a private D-Bus session.** `dbus-run-session` and every service it
  starts for an app (the desktop portal, GNOME Terminal's server) take their environment from the moment
  it starts. Exports after it don't reach them. This bit both `apps.sh` (portal file chooser on the user's
  desktop) and `qtwm-session`.
- **A `startx` session shares the user D-Bus bus with the desktop login** unless it starts its own.
  Single-instance apps then hand their windows to copies on the desktop.
- **The sandbox has Qt 6.4 and older GTK, libadwaita and Zenity.** The HP (Ubuntu 26.04) has much newer
  ones. Zenity 4.2 uses the desktop portal for file choosers and Zenity 4.0 doesn't; Qt's GTK theme plugin
  was rewritten in 6.5. Behavior that depends on these versions has to be confirmed on the HP.
- **Results from the HP come back as zips** of `~/qtwm-logs/apps-*` folders or `~/qtwm-logs/shots`.

## Not available here

- Firefox and Chromium are snaps on Ubuntu, and snaps don't run in the sandbox. Browser behavior has to
  be checked on real hardware (`tests/browsers.sh`).
- Real-hardware sessions (`startx`, login-screen session) can't be tested. Xvfb covers all of the
  window-manager logic.

## Session lessons (2026-12-11)

- **Opening PRs:** `gh pr create` fails here (GraphQL is blocked). Use the REST API:
  `gh api repos/scottpeterman/qtwm/pulls -f title='...' -f head=BRANCH -f base=main -F body=@body.md`.
- **Background jobs in test scripts:** a bare `wait` also waits for a backgrounded Xvfb and hangs the
  command. Wait on the PID you need (`wait $PID`), and wrap test clients in `timeout`.
- **xfce4-panel under qtwm:** `apt-get install -y --no-install-recommends xfce4-panel xfconf`, run inside
  `dbus-run-session` (xfconfd is D-Bus activated), and copy `/etc/xdg/xfce4/panel/default.xml` to
  `$HOME/.config/xfce4/xfconf/xfce-perchannel-xml/xfce4-panel.xml` first to skip the first-start dialog.
  Check `_NET_WORKAREA` on root for the top bar's strut, and `panel.log` for "No window manager
  registered" (gone since qtwm claims `WM_S0`).
- **Snap apps** can't be tested here: there's no snapd.
