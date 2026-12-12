# qtwm

> Current state, what's been verified where and the backlog are in
> [docs/STATUS.md](docs/STATUS.md).

A proof of concept for building your own X11 window manager, with frames you design yourself.

Raw XCB does the window-manager work: substructure redirect, reparenting, focus, ICCCM and EWMH.
Every frame is a Qt widget, so the decorations are just `QPainter` code plus a shaped window mask.
That makes non-rectangular windows (chamfered HUD panels, round portholes) a few lines of drawing
code rather than a theme format you have to fit inside.

![HUD frame and porthole frame](docs/screenshots/hud-and-porthole.png)

It is two C++ files: `src/main.cpp` for the window management and `src/frame_styles.cpp` for the frame
shapes and colors. xterm, GTK apps and Google Chrome have all
run under it on bare Xorg.

## Features

- **Four frame shapes**, picked per window from Frame shape in the window menu, with the default for new
  windows set in `qtwm.conf`. Active and inactive windows use different shades of the frame colors.
  - **HUD** (default): chamfered corners, a notched top edge, a double inner line, a filled close block
    and a filled tab beside it for minimize and maximize.
  - **Porthole**: a circle. The client becomes the square inscribed in it; the rim carries the title,
    rivets, and round minimize and close buttons. A porthole can't fill the screen, so maximizing or
    snapping one switches it to a rectangular frame, and restoring brings the porthole back.
  - **Bulkhead**: beveled corners and a double line, with outlined square buttons in the title bar.
  - **Tactical**: a sci-fi panel outline that steps in at the top-left, lower left and bottom, with solid
    tabs on the edges; the top-right tab holds the buttons. The tabs and steps keep their size on any
    window; only the straight runs between them stretch.
- **Buttons**: minimize (triangle), maximize (square; two squares to restore) and close (X), lit up
  under the pointer. A fixed-size window's maximize button is drawn dimmed and does nothing.
- **Frame colors**: cyan (default), amber, CRT green, or light (black lines on white). Set in
  `qtwm.conf` or switched live from the desktop menu; qtwm's own menus follow the frame colors.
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
- **Keyboard**: Alt+Tab window cycling, close, maximize, half-screen snapping, fullscreen, a window
  menu, a terminal key and an exit key (see Using it).
- **Minimize**: from the window menu, Super+Down, or an app's own minimize button (`WM_CHANGE_STATE`,
  `_NET_WM_STATE_HIDDEN`). Minimized windows come back from Alt+Tab, the desktop menu or a panel.
- **Menus**: right-click a frame (or Alt+Space, or a GTK header bar's right-click) for the window menu;
  right-click the desktop for a terminal, a list of all windows, and Exit.
- **Size hints**: `WM_NORMAL_HINTS` minimum and maximum sizes and resize steps are honored, so xterm
  resizes in whole character cells and fixed-size dialogs can't be resized.
- **Edge resizing**: left, right and bottom edges and both bottom corners resize, with matching cursors.
  Super+left-drag moves a window from anywhere in it, Super+right-drag resizes from the nearest corner.
- **Focus order**: closing or minimizing a window focuses the one used before it; a modal dialog keeps
  focus from its parent. `_NET_WM_STATE_FOCUSED` is set for GTK.
- **Wallpaper**: an image per monitor (fill, fit, center, tile, stretch) over a solid color, from
  `~/.config/qtwm/qtwm.conf` or `QTWM_WALLPAPER`.
- **Panels**: `_NET_WM_STRUT(_PARTIAL)` reserve screen edges, `_NET_WORKAREA` is published, and maximize
  and placement stay out of the reserved area. `_NET_CLIENT_LIST_STACKING`, one desktop, and
  `_NET_WM_STATE_ABOVE` (always on top) are supported, so panels such as tint2 work.
- **Multiple monitors**: fullscreen, maximize and snapping use the monitor the window is on; new
  windows open on the monitor with the pointer.
- **Dark mode for apps**, on by default in `qtwm-session`: GTK 3, GTK 4, libadwaita and Qt apps come up
  dark without touching your desktop's own appearance settings (see "Dark mode" below).
- **Screenshots**: Print saves the whole screen, Alt+Print the active window with its frame, and
  Shift+Print the whole screen after 5 seconds (time to open a menu). The desktop and window menus have
  the same entries. Shots go to `~/qtwm-logs/shots/`, or `$QTWM_SHOTS`, and each is logged.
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
`$XDG_RUNTIME_DIR` and open their windows there instead. Use the wrapper for any qtwm session.

It also gives the session its own D-Bus session bus. A `startx` session otherwise shares the user bus
with your desktop login, so single-instance apps (Thunar, xfce4-terminal, GNOME Terminal) hand their
windows to copies already running on the desktop, without this session's settings, and sometimes on the
other display. The trade-off is that apps in the qtwm session can't reach services on the desktop's bus,
such as GNOME Keyring (browsers fall back to their own password storage). `QTWM_OWN_BUS=0` turns this off.

### Dark mode

`scripts/qtwm-session` turns on dark mode for apps in the qtwm session only. Your desktop's own appearance
settings aren't touched.

| Apps | How |
|---|---|
| GTK 3 and plain GTK 4 (Thunar, Mousepad, xfce4-terminal) | The `qtwm-dark` GTK theme, through both `GTK_THEME` and XSETTINGS (`xsettingsd`) |
| libadwaita (Zenity 4, newer GNOME apps) | `ADW_DEBUG_COLOR_SCHEME=prefer-dark` |
| Qt 6 | `QT_QPA_PLATFORMTHEME=gtk3`, which follows the GTK theme. Needs `qt6-gtk-platformtheme`; skipped if it isn't installed |

```bash
sudo apt install xsettingsd libglib2.0-bin qt6-gtk-platformtheme
```

**qtwm-dark** is GTK's own Adwaita-dark recolored to the frame palette: greys become navy (the window
background is the frame's `#141b24`) and Adwaita's blues become the frame cyan. Warning, error and success
colors are unchanged. `scripts/qtwm-gtk-theme` builds it from the GTK libraries on the machine (with
`gresource`, from `libglib2.0-bin`) into `~/.themes/qtwm-dark`, for GTK 3 and, when installed, GTK 4.
`qtwm-session` runs it on the first start. Run it again after a GTK upgrade:

```bash
scripts/qtwm-gtk-theme
```

**Why XSETTINGS as well as `GTK_THEME`.** Single-instance apps (xfce4-terminal, Thunar, GNOME Terminal) run
every later window from the first instance's environment, and D-Bus-activated apps take the bus's
environment, so an environment variable alone gets lost along some launch paths. XSETTINGS belongs to the
X display, so every GTK app on the qtwm display reads it however it was started. `GTK_THEME` still takes
priority when it's set, so the session sets both to the same theme. Without `xsettingsd` installed,
`qtwm-session` logs a line to `~/qtwm.log` and apps may come up light.

- `QTWM_GTK_THEME=NAME` uses another installed GTK theme instead, for example `Adwaita-dark` (GTK 3 needs
  `gnome-themes-extra` for that one).
- `QTWM_DARK=0` turns dark mode off, for example `export QTWM_DARK=0` in `~/.xinitrc` before the `exec`
  line.
- libadwaita apps ignore GTK themes and stay Adwaita's dark grey. KDE apps such as Konsole keep their own
  KDE color scheme, and terminals keep their own colors.

![Thunar, Mousepad, a Zenity dialog, a Qt app and the desktop menu in dark mode](docs/screenshots/dark-mode.png)

## Using it

qtwm has no launcher of its own. Start apps from a terminal with `&`, or run a panel (see "Panels and
start-up programs" below).

| Action | How |
|---|---|
| Move | Drag the title bar, or the rim of a porthole, or Super+left-drag anywhere |
| Resize | Drag the left, right or bottom edge or a bottom corner, the right side of a porthole's rim, or Super+right-drag |
| Minimize / maximize / close | The frame's buttons (a porthole has minimize and close), or the window menu, or Alt+F4 to close |
| Maximize / restore | Double-click the frame, the maximize button, or Super+Up |
| Frame shape | Frame shape in the window menu |
| Focus | Click anywhere in the window |
| Switch windows | Alt+Tab, Alt+Shift+Tab; Escape while holding Alt cancels |
| Window menu | Right-click the frame, or Alt+Space |
| Desktop menu | Right-click the desktop: terminal, open windows, screenshots, Frame colors, Reload settings, Exit |
| Snap to left / right half | Super+Left, Super+Right |
| Step down | Super+Down: leaves fullscreen, then unmaximizes or unsnaps, then minimizes |
| Fullscreen | Super+F |
| Terminal | Super+Return (`$QTWM_TERMINAL`, else `x-terminal-emulator`, else `xterm`) |
| Screenshot | Print (whole screen), Alt+Print (active window), Shift+Print (whole screen in 5 s), or the desktop and window menus |
| Exit qtwm | Super+Shift+Q, or Exit in the desktop menu |

Key bindings are grabbed on the root window, so a binding another program already holds is skipped and
logged. Caps Lock and Num Lock don't affect them.

To test browsers alongside the ones on your normal desktop, use `tests/browsers.sh`. It gives each
browser its own profile so it can't hand off to an instance that's already running elsewhere.

### Wallpaper

qtwm paints the desktop background itself: an image on each monitor over a solid color, redrawn when
monitors are added, removed or resized. Set it in `~/.config/qtwm/qtwm.conf`:

```ini
[wallpaper]
path=~/Pictures/grid.png
mode=fill
color=#0b1016
```

| Key | Environment override | Values |
|---|---|---|
| `path` | `QTWM_WALLPAPER` | Any image Qt reads (PNG, JPEG, ...). Empty: solid color only |
| `mode` | `QTWM_WALLPAPER_MODE` | `fill` (default, crops to cover), `fit` (whole image, bars), `center`, `tile`, `stretch` |
| `color` | `QTWM_BACKGROUND` | Background color, default `#0b1016`; shows around `fit` and `center` |

After editing the file, choose Reload settings in the desktop menu. The background is published as
`_XROOTPMAP_ID`, so pseudo-transparent panels and terminals use it. Something else that sets the root
background later (`feh --bg-fill`, `xsetroot`) wins until the next reload or monitor change.

### Frame shape and colors

```ini
[frames]
style=hud
palette=cyan
```

| Key | Environment override | Values |
|---|---|---|
| `style` | `QTWM_FRAME_STYLE` | Shape for new windows: `hud` (default), `porthole`, `bulkhead`, `tactical` |
| `palette` | `QTWM_FRAME_PALETTE` | Colors for every frame and qtwm's menus: `cyan` (default), `amber`, `green`, `light` |

`qtwm --list-styles` and `qtwm --list-palettes` print the valid values. Reload settings in the desktop
menu applies the palette to every window at once and the style to windows opened afterwards. Frame
colors in the desktop menu and Frame shape in the window menu change things for this session only;
they don't write the file. The light palette only changes the frames: apps keep the GTK theme the
session started with (`qtwm-dark` in dark mode).

### Panels and start-up programs

`qtwm-session` runs `~/.config/qtwm/autostart` in the background, if it's executable, with the session's
environment (dark mode, the session's own D-Bus bus). Start from the example, which runs the Xfce panel:

```bash
mkdir -p ~/.config/qtwm && cp scripts/autostart.example ~/.config/qtwm/autostart && chmod +x ~/.config/qtwm/autostart
sudo apt install xfce4-panel
```

**xfce4-panel** works as is: qtwm treats it as a dock, honors its reserved edges, and its task list,
launchers and clock work. On its first start it asks whether to use the default configuration (a top bar
with the applications menu and task list, plus a bottom launcher dock) or one empty panel. For only the
launcher dock, take the default and remove the top bar in Panel > Panel Preferences. Panel settings are
stored by xfconf in `~/.config/xfce4/xfconf/xfce-perchannel-xml/xfce4-panel.xml`, which is shared with an
Xfce desktop login if you have one. Workspace switchers show a single workspace; qtwm has one.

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

## Testing

Both test scripts start their own Xvfb display, so they're safe to run from your normal desktop. Each
prints PASS or FAIL per check and exits non-zero on any failure.

```bash
sudo apt install xvfb xdotool x11-utils wmctrl imagemagick
```

`tests/smoke.sh` checks qtwm's own behavior with xterms: client lists, WM_STATE, minimize and restore,
focus fallback, the key bindings, Alt+Tab, size hints, panel struts and the save set.

```bash
tests/smoke.sh ./build/qtwm 57
```

`tests/apps.sh` runs real applications under qtwm. It tests whichever of these are installed and skips
the rest: xterm, xfce4-terminal, GNOME Terminal, Konsole and Alacritty (typing reaches the shell, edge
resize in the app's character steps, maximize and restore, Alt+F4), Mousepad (unsaved-changes dialog:
transient, centered, keeps focus while modal, hands focus back), Thunar (minimize, Alt+Tab restore)
and Zenity (file chooser and question dialog take keyboard focus).

```bash
tests/apps.sh ./build/qtwm 58
tests/apps.sh ./build/qtwm 58 konsole mousepad
```

It runs inside its own D-Bus session with throwaway app settings, so apps can't hand off to copies
running on your desktop, and your own configs are never read or written.

Every app also gets the same general checks: its window is listed, Normal, on screen and placed in its
frame where `_NET_FRAME_EXTENTS` says, the app doesn't die on a crash signal, and qtwm is still running
afterwards. If qtwm crashed, the test logs it and restarts qtwm so the remaining apps still run. New Qt
warnings or X errors in qtwm's log, and crash or X error lines in an app's output, show as WARN.

Each run writes a results folder, `~/qtwm-logs/apps-DATE-TIME`, and points `~/qtwm-logs/apps-latest`
at it. Set `QTWM_APPS_OUT` to use another folder.

- `report.md`: passes, failures and warnings per app with package versions, then one record per
  problem: the check and its condition, whether qtwm and the app were still running, each window's
  properties (class, state, type, transient-for, size hints, Motif hints, frame extents) and geometry,
  the active window and client list, qtwm's log since that app's test started, the app's own output
  and a screenshot (`problem-N.png`).
- `run.log`: the PASS, FAIL and WARN lines as printed.
- `qtwm.log` and `qtwm.stderr`: qtwm's own log and output.
- `NAME.out` and `NAME.png`: each app's output and the screenshots taken along the way.

```bash
less ~/qtwm-logs/apps-latest/report.md
```

`tests/buttons.sh` clicks the frame buttons in every style: hover repaints the button, minimize
iconifies, maximize fills the screen and the same button restores the old geometry, double-click
maximizes and restores (a porthole comes back as a porthole), and close closes the window. Name styles
after the display number to test only those.

```bash
tests/buttons.sh ./build/qtwm 60
tests/buttons.sh ./build/qtwm 60 tactical
```

`tests/frames.sh` takes screenshots of frames for checking them by eye or comparing pixels between
builds. With `--sheet` it shoots every style in every palette, with a button hovered, and assembles
`contact-sheet.png`.

```bash
tests/frames.sh ./build/qtwm 59 /tmp/frames-before
tests/frames.sh ./build/qtwm 59 /tmp/frames-after
compare -metric AE /tmp/frames-before/default-a.png /tmp/frames-after/default-a.png null:
tests/frames.sh --sheet ./build/qtwm 59 /tmp/frames
```

## How it works

- Qt already holds an XCB connection, so qtwm borrows it through `QNativeInterface::QX11Application`
  and adds `SubstructureRedirect` to the root window's event mask.
- A `QAbstractNativeEventFilter` sees every X event before Qt does. Map, configure, client-message
  and property events for managed clients are handled there and never reach Qt.
- Frames are top-level `QWidget`s marked override-redirect, so qtwm never ends up managing its own
  frames. Each client window is reparented into its frame's X window, and the frame also gets
  `SubstructureRedirect`, so a client's own resize and map requests still come to qtwm.
- Key bindings are passive grabs on the root window, looked up from keysyms with the core keyboard
  mapping, so there's no dependency beyond libxcb. Layout changes (`MappingNotify`) regrab them.
- Everything shape-specific lives in a `FrameStyle` subclass in `src/frame_styles.cpp`: the client
  rectangle, the frame size around a client, the mask, the buttons, the resize zones and the painting.
  Styles draw with whatever `Palette` they're given and never pick colors. Adding a style means one
  new class and an entry in `frameStyles()`.
- Qt's high-DPI scaling is turned off so Qt widget coordinates and X pixel coordinates stay the same.

## Limitations

- **No built-in taskbar or launcher.** Use a panel (xfce4-panel, tint2, polybar) and a launcher (rofi,
  dmenu); see "Panels and start-up programs".
- **One virtual desktop.**
- **Top edge doesn't resize** on the rectangular frames: it's the title bar. Use Super+right-drag near the top.
- **Aspect-ratio hints are ignored**, and keyboard focus follows clicks only (no focus-follows-mouse).
- **`_NET_WORKAREA` describes the primary monitor**, since EWMH has one work area per desktop.
- **Frozen apps aren't detected**: Close asks politely; use Kill in the window menu for a hung app.
- **No compositing**: shaped edges are 1-bit, so circles and diagonals are stair-stepped. Running a
  compositor such as `picom` and painting antialiased edges with an alpha channel would fix that.
- **Frame style isn't remembered** across a qtwm restart.
- **X11 only.** Many major distributions now ship Wayland-only GNOME sessions, but the Xorg server is still
  packaged on most distributions and runs Xfce, MATE, i3 and openbox. A Wayland version would be a
  compositor (wlroots or Smithay), not a port.

## License

GPL-3.0. See [LICENSE](LICENSE).
