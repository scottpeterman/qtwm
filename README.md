# qtwm

A proof of concept for building your own X11 window manager, with frames you design yourself.

Raw XCB does the window-manager work: substructure redirect, reparenting, focus, ICCCM and EWMH.
Every frame is a Qt widget, so the decorations are just `QPainter` code plus a shaped window mask.
That makes non-rectangular windows (chamfered HUD panels, round portholes) a few lines of drawing
code rather than a theme format you have to fit inside.

![HUD frame and porthole frame](docs/screenshots/hud-and-porthole.png)

It is one C++ file (`src/main.cpp`, about 1,200 lines). xterm, GTK apps and Google Chrome have all
run under it on bare Xorg.

## Features

- **HUD frame**: chamfered corners, a notched top edge, a filled close block and a double inner line.
  Active and inactive windows use different palettes.
- **Porthole frame**: double-click a frame to turn it into a circle. The client becomes the square
  inscribed in the circle; the rim carries the title, rivets and close button. Double-click again to
  switch back.
- **Real window shapes**: corner cuts and circles come from the X Shape extension, so the desktop
  shows through them and clicks pass to the window underneath.
- **Apps that draw their own title bar** (GTK header bars, Chrome's tab strip) get a 1 px border
  instead of a second title bar, and can move and resize themselves through `_NET_WM_MOVERESIZE`.
  Switching Chrome's "Use system title bar" option swaps frames on the fly.
- **Dialogs** open centered over their parent, stay above it, and hand focus back when they close.
- **Fullscreen and maximize** requested by apps (F11, video players, header-bar double-click).
- **Window types**: docks, desktop windows, splash screens, notifications and menus are left unframed.
- **Click-to-focus**, `WM_TAKE_FOCUS` and the `WM_HINTS` input flag, `_NET_ACTIVE_WINDOW`.
- **Survives restarts**: clients are in the save set, so killing qtwm leaves them running, and a new
  qtwm adopts them where they were.
- **Fits windows to the screen**: a window that asks for more than the screen can hold is shrunk so
  its whole frame stays visible.
- **Decision log**: set `QTWM_LOG=/path` and every decision is written there (see Debugging).

![GTK header-bar app with a transient dialog](docs/screenshots/csd-and-dialog.png)

## Build

Ubuntu/Debian packages:

```bash
sudo apt install qt6-base-dev libxcb1-dev libxcb-cursor0 pkg-config cmake g++
```

`libxcb-cursor0` is needed at run time: Qt's X11 platform plugin will not load without it.

```bash
cmake -S . -B build && cmake --build build
./build/qtwm --version
```

## Run it

### Nested in a window (development)

Runs qtwm inside a Xephyr window on your existing desktop. Nothing about your real session changes.

```bash
sudo apt install xserver-xephyr x11-utils xterm
scripts/run-xephyr.sh
```

Rerun the script after a rebuild: it restarts qtwm and leaves Xephyr up. `Ctrl+Shift` inside the
Xephyr window grabs or releases the keyboard and mouse.

### On real hardware from a text console

This works on any distribution that still ships the Xorg server, regardless of what the login screen
supports. Your normal desktop keeps running on its own console.

```bash
sudo apt install xserver-xorg xinit xterm
cp scripts/xinitrc.example ~/.xinitrc
```

Then press `Ctrl+Alt+F3`, log in and run `startx`. qtwm starts full screen with an xterm.
To quit, run `pkill -x qtwm` in that xterm. Switch back to your desktop with `Ctrl+Alt+F2` (or F1).

`xinitrc.example` assumes the repo is cloned to `~/qtwm`. Edit the path if yours is elsewhere.

### From the login screen

```bash
sudo cmake --install build --prefix /usr/local
```

This installs `qtwm`, the `qtwm-session` wrapper and `/usr/local/share/xsessions/qtwm.desktop`.
Whether your login screen lists X11 sessions depends on the distribution. Recent GDM builds may not.

### The session wrapper matters

`scripts/qtwm-session` pins GTK, Qt, Firefox and Electron to X11 before starting qtwm. Without it,
apps launched from a text-console session can find your other desktop's Wayland socket in
`$XDG_RUNTIME_DIR` and open their windows there instead. Use the wrapper (or copy its `export`
lines) for any qtwm session.

## Using it

There is no launcher, taskbar or keybinding yet. Start apps from the xterm with `&`.

| Action | How |
|---|---|
| Move | Drag the title bar (HUD) or the rim (porthole) |
| Resize | Drag the bottom-right corner (HUD) or the right side of the rim (porthole) |
| Close | The X in the top-right block (HUD) or at the bottom of the rim (porthole) |
| HUD / porthole | Double-click the frame |
| Focus | Click anywhere in the window |

To test browsers alongside the ones on your normal desktop, use `tests/browsers.sh`. It gives each
browser its own profile so it can't hand off to an instance that's already running elsewhere.

## Debugging

Set `QTWM_LOG` to a file path. `qtwm-session` and `run-xephyr.sh` default it to `~/qtwm.log`.
Lines are flushed as they're written, so the log survives a crash and `tail -f` works.

```
07:01:57.303   fit 0x40000c: frame 500x818 does not fit screen, shrunk to 500x700
07:01:57.304 manage 0x40000c class=xterm/XTerm title="tall" req=484x784+10+10 bare=0 transient=0x0 types=- focus(input=1 take=0) -> frame 500x700+10+0 client-offset 8,26
```

The log records:

- **Startup**: the version, the root window size, and every screen Qt sees with its geometry.
- **Each window qtwm frames**: class, title, requested geometry, frame style, transient parent,
  window types, focus hints, and where the frame went (with a warning if it's off-screen).
- **Windows passed through without a frame**, and why.
- **Client messages, configure requests, fullscreen and maximize changes, focus, and move/resize
  requests.**
- **Qt's own warnings**, including X protocol errors.

If an app's windows never produce a `manage` line, they didn't reach this X display at all.
Check the session wrapper's environment first.

`tests/gtkapp.py` is a scripted GTK3 test client. Each argument is a step, run 1.5 s apart:

```bash
python3 tests/gtkapp.py dialog close-dialog fullscreen unfullscreen maximize unmaximize notification quit
```

## How it works

- Qt already holds an XCB connection, so qtwm borrows it through `QNativeInterface::QX11Application`
  and adds `SubstructureRedirect` to the root window's event mask.
- A `QAbstractNativeEventFilter` sees every X event before Qt does. Map, configure, client-message
  and property events for managed clients are handled there and never reach Qt.
- Frames are top-level `QWidget`s marked override-redirect, so qtwm never ends up managing its own
  frames. Each client window is reparented into its frame's X window.
- `Frame::clientRect()` and `Frame::frameSizeFor()` are the only places that know the geometry of a
  frame style. Adding a style means changing those two, the mask in `applyMask()`, and a paint function.
- Qt's high-DPI scaling is turned off so Qt widget coordinates and X pixel coordinates stay the same.

## Limitations

- **No keyboard handling**: no launcher binding, Alt+Tab, or close and maximize keys.
- **No minimize, taskbar or window list.** A buried window is reached by clicking a visible edge.
- **One screen**: fullscreen, maximize and fit-to-screen use the primary screen only.
- **Size hints are ignored** (`WM_NORMAL_HINTS` minimum sizes and resize steps).
- **No compositing**: shaped edges are 1-bit, so circles and diagonals are stair-stepped. Running a
  compositor such as `picom` and painting antialiased edges with an alpha channel would fix that.
- **Frame style isn't remembered** across a qtwm restart.
- **X11 only.** Many major distributions now ship Wayland-only GNOME sessions, but the Xorg server is still
  packaged on most distributions and runs Xfce, MATE, i3 and openbox. A Wayland version would be a
  compositor (wlroots or Smithay), not a port.

## License

GPL-3.0. See [LICENSE](LICENSE).
