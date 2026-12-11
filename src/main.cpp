// qtwm - minimal reparenting X11 window manager. https://github.com/scottpeterman/qtwm
// Raw XCB does the window-manager work (redirect, reparent, focus, ICCCM/EWMH);
// Qt widgets are the frames, so all decoration is QPainter + a shaped mask.
//
// Frame styles:
//   Chamfer  - HUD-style rectangular frame with a title bar (default)
//   Porthole - circular frame; client is the square inscribed in the circle
//   (double-click the frame to switch between those two)
//   Bare     - 1 px border only, for apps that draw their own title bar (CSD / Motif no-decor)
//   Fullscreen / maximized / snapped / minimized are states on top of any of these.

#include <QApplication>
#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QAbstractNativeEventFilter>
#include <QHash>
#include <QPolygon>
#include <QRegion>
#include <QScreen>
#include <QCursor>
#include <QMenu>
#include <QAction>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QDir>
#include <QImage>
#include <QTimer>
#include <QStandardPaths>
#include <QtMath>
#include <QtGui/qguiapplication_platform.h>

#include <xcb/xcb.h>

#ifndef QTWM_VERSION
#define QTWM_VERSION "dev"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <vector>
#include <cstdarg>
#include <ctime>
#include <QDateTime>
#include <QFileInfo>
#include <QDir>
#include <QImage>
#include <QTimer>
#include <QRegularExpression>

// ---- debug log --------------------------------------------------------------
// Set QTWM_LOG=/path/to/file to get a line-buffered log of everything the WM decides.
static FILE *gLog = nullptr;

static void wmlog(const char *fmt, ...)
{
    if (!gLog)
        return;
    QByteArray ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz").toUtf8();
    fprintf(gLog, "%s ", ts.constData());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(gLog, fmt, ap);
    va_end(ap);
    fputc('\n', gLog);
    fflush(gLog);
}

// Qt's own warnings (including XCB protocol errors) go to the same log.
static void qtMessageToLog(QtMsgType, const QMessageLogContext &, const QString &msg)
{
    if (gLog)
        wmlog("qt: %s", msg.toUtf8().constData());
    else
        fprintf(stderr, "%s\n", msg.toUtf8().constData());
}

// ---- geometry -------------------------------------------------------------
constexpr int BORDER  = 8;   // HUD frame: side + bottom frame width
constexpr int TITLE   = 26;  // HUD frame: title bar height (client sits below it)
constexpr int TL_CH   = 12;  // HUD frame: top-left corner cut
constexpr int TR_CH   = 14;  // HUD frame: top-right corner cut
constexpr int BOT_CH  = 10;  // HUD frame: bottom corner cuts
constexpr int TR_BAND = 22;  // HUD frame: width of the filled top-right block holding the close X
constexpr int NOTCH   = 3;   // HUD frame: depth of the dip in the top edge
constexpr int GRIP    = 18;  // HUD frame: length of the corner resize zones along the edges
constexpr int RIM     = 8;   // porthole: gap between client corners and the circle edge
constexpr int MIN_D   = 220; // porthole: minimum diameter
constexpr int MIN_W   = 120; // smallest client width/height a drag-resize will produce
constexpr int MIN_H   = 60;

// ICCCM WM_STATE values.
constexpr uint32_t WITHDRAWN_STATE = 0, NORMAL_STATE = 1, ICONIC_STATE = 3;

// Keysyms used by the key bindings (values from X11/keysymdef.h).
namespace Key {
constexpr uint32_t Space = 0x0020, f = 0x0066, q = 0x0071, Tab = 0xff09, Return = 0xff0d, Escape = 0xff1b,
                   Left = 0xff51, Up = 0xff52, Right = 0xff53, Down = 0xff54, F4 = 0xffc1, Print = 0xff61,
                   MetaL = 0xffe7, MetaR = 0xffe8, AltL = 0xffe9, AltR = 0xffea, SuperL = 0xffeb, SuperR = 0xffec;
}
constexpr uint16_t MOD_SHIFT = XCB_MOD_MASK_SHIFT, MOD_CTRL = XCB_MOD_MASK_CONTROL, MOD_ALT = XCB_MOD_MASK_1,
                   MOD_SUPER = XCB_MOD_MASK_4;
constexpr uint16_t MOD_RELEVANT = MOD_SHIFT | MOD_CTRL | MOD_ALT | MOD_SUPER;  // ignore Caps/Num Lock

// ---- xcb globals ----------------------------------------------------------
static xcb_connection_t *C = nullptr;
static xcb_window_t ROOT = 0;

static struct Atoms {
    xcb_atom_t WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WM_CHANGE_STATE, UTF8_STRING, MOTIF_WM_HINTS;
    xcb_atom_t NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_CLIENT_LIST, NET_CLIENT_LIST_STACKING, NET_ACTIVE_WINDOW;
    xcb_atom_t NET_NUMBER_OF_DESKTOPS, NET_CURRENT_DESKTOP, NET_DESKTOP_GEOMETRY, NET_DESKTOP_VIEWPORT, NET_WORKAREA;
    xcb_atom_t NET_CLOSE_WINDOW, NET_WM_MOVERESIZE, NET_MOVERESIZE_WINDOW, NET_WM_NAME, NET_FRAME_EXTENTS, NET_REQUEST_FRAME_EXTENTS;
    xcb_atom_t NET_WM_DESKTOP, NET_WM_STRUT, NET_WM_STRUT_PARTIAL, NET_WM_ALLOWED_ACTIONS;
    xcb_atom_t ACT_MOVE, ACT_RESIZE, ACT_MINIMIZE, ACT_MAXIMIZE_HORZ, ACT_MAXIMIZE_VERT, ACT_FULLSCREEN, ACT_CLOSE,
        ACT_ABOVE;
    xcb_atom_t NET_WM_STATE, NET_WM_STATE_FULLSCREEN, NET_WM_STATE_MAXIMIZED_VERT, NET_WM_STATE_MAXIMIZED_HORZ,
        NET_WM_STATE_HIDDEN, NET_WM_STATE_ABOVE, NET_WM_STATE_FOCUSED, NET_WM_STATE_MODAL,
        NET_WM_STATE_SKIP_TASKBAR, NET_WM_STATE_SKIP_PAGER, NET_WM_STATE_DEMANDS_ATTENTION;
    xcb_atom_t NET_WM_WINDOW_TYPE, T_DESKTOP, T_DOCK, T_SPLASH, T_DIALOG, T_NOTIFICATION, T_TOOLTIP,
        T_MENU, T_POPUP_MENU, T_DROPDOWN_MENU, T_COMBO, T_DND, T_NORMAL, T_UTILITY;
    xcb_atom_t GTK_SHOW_WINDOW_MENU;
} A;

static xcb_atom_t internAtom(const char *name)
{
    auto *r = xcb_intern_atom_reply(C, xcb_intern_atom(C, 0, strlen(name), name), nullptr);
    xcb_atom_t a = r ? r->atom : xcb_atom_t(XCB_ATOM_NONE);
    free(r);
    return a;
}

static void internAll()
{
    A.WM_PROTOCOLS = internAtom("WM_PROTOCOLS");
    A.WM_DELETE_WINDOW = internAtom("WM_DELETE_WINDOW");
    A.WM_TAKE_FOCUS = internAtom("WM_TAKE_FOCUS");
    A.WM_STATE = internAtom("WM_STATE");
    A.WM_CHANGE_STATE = internAtom("WM_CHANGE_STATE");
    A.UTF8_STRING = internAtom("UTF8_STRING");
    A.MOTIF_WM_HINTS = internAtom("_MOTIF_WM_HINTS");
    A.NET_SUPPORTED = internAtom("_NET_SUPPORTED");
    A.NET_SUPPORTING_WM_CHECK = internAtom("_NET_SUPPORTING_WM_CHECK");
    A.NET_CLIENT_LIST = internAtom("_NET_CLIENT_LIST");
    A.NET_CLIENT_LIST_STACKING = internAtom("_NET_CLIENT_LIST_STACKING");
    A.NET_ACTIVE_WINDOW = internAtom("_NET_ACTIVE_WINDOW");
    A.NET_NUMBER_OF_DESKTOPS = internAtom("_NET_NUMBER_OF_DESKTOPS");
    A.NET_CURRENT_DESKTOP = internAtom("_NET_CURRENT_DESKTOP");
    A.NET_DESKTOP_GEOMETRY = internAtom("_NET_DESKTOP_GEOMETRY");
    A.NET_DESKTOP_VIEWPORT = internAtom("_NET_DESKTOP_VIEWPORT");
    A.NET_WORKAREA = internAtom("_NET_WORKAREA");
    A.NET_CLOSE_WINDOW = internAtom("_NET_CLOSE_WINDOW");
    A.NET_WM_MOVERESIZE = internAtom("_NET_WM_MOVERESIZE");
    A.NET_MOVERESIZE_WINDOW = internAtom("_NET_MOVERESIZE_WINDOW");
    A.NET_WM_NAME = internAtom("_NET_WM_NAME");
    A.NET_FRAME_EXTENTS = internAtom("_NET_FRAME_EXTENTS");
    A.NET_REQUEST_FRAME_EXTENTS = internAtom("_NET_REQUEST_FRAME_EXTENTS");
    A.NET_WM_DESKTOP = internAtom("_NET_WM_DESKTOP");
    A.NET_WM_STRUT = internAtom("_NET_WM_STRUT");
    A.NET_WM_STRUT_PARTIAL = internAtom("_NET_WM_STRUT_PARTIAL");
    A.NET_WM_ALLOWED_ACTIONS = internAtom("_NET_WM_ALLOWED_ACTIONS");
    A.ACT_MOVE = internAtom("_NET_WM_ACTION_MOVE");
    A.ACT_RESIZE = internAtom("_NET_WM_ACTION_RESIZE");
    A.ACT_MINIMIZE = internAtom("_NET_WM_ACTION_MINIMIZE");
    A.ACT_MAXIMIZE_HORZ = internAtom("_NET_WM_ACTION_MAXIMIZE_HORZ");
    A.ACT_MAXIMIZE_VERT = internAtom("_NET_WM_ACTION_MAXIMIZE_VERT");
    A.ACT_FULLSCREEN = internAtom("_NET_WM_ACTION_FULLSCREEN");
    A.ACT_CLOSE = internAtom("_NET_WM_ACTION_CLOSE");
    A.ACT_ABOVE = internAtom("_NET_WM_ACTION_ABOVE");
    A.NET_WM_STATE = internAtom("_NET_WM_STATE");
    A.NET_WM_STATE_FULLSCREEN = internAtom("_NET_WM_STATE_FULLSCREEN");
    A.NET_WM_STATE_MAXIMIZED_VERT = internAtom("_NET_WM_STATE_MAXIMIZED_VERT");
    A.NET_WM_STATE_MAXIMIZED_HORZ = internAtom("_NET_WM_STATE_MAXIMIZED_HORZ");
    A.NET_WM_STATE_HIDDEN = internAtom("_NET_WM_STATE_HIDDEN");
    A.NET_WM_STATE_ABOVE = internAtom("_NET_WM_STATE_ABOVE");
    A.NET_WM_STATE_FOCUSED = internAtom("_NET_WM_STATE_FOCUSED");
    A.NET_WM_STATE_MODAL = internAtom("_NET_WM_STATE_MODAL");
    A.NET_WM_STATE_SKIP_TASKBAR = internAtom("_NET_WM_STATE_SKIP_TASKBAR");
    A.NET_WM_STATE_SKIP_PAGER = internAtom("_NET_WM_STATE_SKIP_PAGER");
    A.NET_WM_STATE_DEMANDS_ATTENTION = internAtom("_NET_WM_STATE_DEMANDS_ATTENTION");
    A.NET_WM_WINDOW_TYPE = internAtom("_NET_WM_WINDOW_TYPE");
    A.T_DESKTOP = internAtom("_NET_WM_WINDOW_TYPE_DESKTOP");
    A.T_DOCK = internAtom("_NET_WM_WINDOW_TYPE_DOCK");
    A.T_SPLASH = internAtom("_NET_WM_WINDOW_TYPE_SPLASH");
    A.T_DIALOG = internAtom("_NET_WM_WINDOW_TYPE_DIALOG");
    A.T_NOTIFICATION = internAtom("_NET_WM_WINDOW_TYPE_NOTIFICATION");
    A.T_TOOLTIP = internAtom("_NET_WM_WINDOW_TYPE_TOOLTIP");
    A.T_MENU = internAtom("_NET_WM_WINDOW_TYPE_MENU");
    A.T_POPUP_MENU = internAtom("_NET_WM_WINDOW_TYPE_POPUP_MENU");
    A.T_DROPDOWN_MENU = internAtom("_NET_WM_WINDOW_TYPE_DROPDOWN_MENU");
    A.T_COMBO = internAtom("_NET_WM_WINDOW_TYPE_COMBO");
    A.T_DND = internAtom("_NET_WM_WINDOW_TYPE_DND");
    A.T_NORMAL = internAtom("_NET_WM_WINDOW_TYPE_NORMAL");
    A.T_UTILITY = internAtom("_NET_WM_WINDOW_TYPE_UTILITY");
    A.GTK_SHOW_WINDOW_MENU = internAtom("_GTK_SHOW_WINDOW_MENU");
}

// Read a property as a vector of 32-bit values (atoms, windows, cardinals).
static std::vector<uint32_t> readProp32(xcb_window_t w, xcb_atom_t prop, xcb_atom_t type, uint32_t maxLen = 64)
{
    std::vector<uint32_t> out;
    auto *r = xcb_get_property_reply(C, xcb_get_property(C, 0, w, prop, type, 0, maxLen), nullptr);
    if (r) {
        if (r->format == 32) {
            auto *v = static_cast<uint32_t *>(xcb_get_property_value(r));
            out.assign(v, v + xcb_get_property_value_length(r) / 4);
        }
        free(r);
    }
    return out;
}

static void setProp32(xcb_window_t w, xcb_atom_t prop, xcb_atom_t type, const std::vector<uint32_t> &v)
{
    xcb_change_property(C, XCB_PROP_MODE_REPLACE, w, prop, type, 32, uint32_t(v.size()), v.data());
}

static bool contains(const std::vector<uint32_t> &v, uint32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

template <typename T> static void eraseValue(std::vector<T> &v, T x) { v.erase(std::remove(v.begin(), v.end(), x), v.end()); }

static QString readStringProp(xcb_window_t w, xcb_atom_t prop, xcb_atom_t type)
{
    auto *r = xcb_get_property_reply(C, xcb_get_property(C, 0, w, prop, type, 0, 256), nullptr);
    QString s;
    if (r) {
        int len = xcb_get_property_value_length(r);
        auto *data = static_cast<const char *>(xcb_get_property_value(r));
        if (len > 0)
            s = (type == A.UTF8_STRING) ? QString::fromUtf8(data, len) : QString::fromLatin1(data, len);
        free(r);
    }
    return s;
}

static QString clientTitle(xcb_window_t w)
{
    QString t = readStringProp(w, A.NET_WM_NAME, A.UTF8_STRING);
    if (t.isEmpty())
        t = readStringProp(w, XCB_ATOM_WM_NAME, XCB_ATOM_STRING);
    return t;
}

// _MOTIF_WM_HINTS: {flags, functions, decorations, input_mode, status}; flags bit 1 = decorations valid.
static bool wantsNoDecorations(xcb_window_t w)
{
    auto v = readProp32(w, A.MOTIF_WM_HINTS, A.MOTIF_WM_HINTS, 5);
    return v.size() >= 3 && (v[0] & 2) && v[2] == 0;
}

static void setWmState(xcb_window_t w, uint32_t state)
{
    setProp32(w, A.WM_STATE, A.WM_STATE, {state, XCB_NONE});
}

// ---- WM_NORMAL_HINTS --------------------------------------------------------
// Layout: flags, x, y, w, h, min_w, min_h, max_w, max_h, inc_w, inc_h,
//         min_aspect(2), max_aspect(2), base_w, base_h, win_gravity.
struct SizeHints {
    int minW = 1, minH = 1, maxW = 0, maxH = 0;  // max 0 = no maximum
    int incW = 1, incH = 1, baseW = 0, baseH = 0;
    bool userPos = false;                         // USPosition: the user asked for this position

    bool fixed() const { return maxW > 0 && maxH > 0 && minW >= maxW && minH >= maxH; }

    // Clamp a client size to min/max and round it down to the resize increment.
    QSize constrain(int w, int h) const
    {
        auto axis = [](int v, int mn, int mx, int inc, int base) {
            v = std::max(v, mn);
            if (mx > 0)
                v = std::min(v, mx);
            if (inc > 1 && v > base) {
                v = base + ((v - base) / inc) * inc;
                if (v < mn)
                    v += inc;
                if (mx > 0 && v > mx)
                    v = mx;
            }
            return std::max(1, v);
        };
        return {axis(w, minW, maxW, incW, baseW), axis(h, minH, maxH, incH, baseH)};
    }
};

static SizeHints readSizeHints(xcb_window_t w)
{
    SizeHints h;
    auto v = readProp32(w, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_ANY, 18);
    if (v.empty())
        return h;
    const uint32_t fl = v[0];
    auto at = [&](size_t i) { return i < v.size() ? int(int32_t(v[i])) : 0; };
    h.userPos = fl & 1;
    const bool hasMin = (fl & 16) && v.size() > 6;
    const bool hasBase = (fl & 256) && v.size() > 16;
    if (hasMin) {
        h.minW = std::max(1, at(5));
        h.minH = std::max(1, at(6));
    }
    if (hasBase) {
        h.baseW = std::max(0, at(15));
        h.baseH = std::max(0, at(16));
    }
    // ICCCM 4.1.2.3: each of min and base stands in for the other when only one is given.
    if (!hasMin && hasBase) {
        h.minW = std::max(1, h.baseW);
        h.minH = std::max(1, h.baseH);
    }
    if (hasMin && !hasBase) {
        h.baseW = h.minW;
        h.baseH = h.minH;
    }
    if ((fl & 32) && v.size() > 8) {
        h.maxW = std::max(0, at(7));
        h.maxH = std::max(0, at(8));
    }
    if ((fl & 64) && v.size() > 10) {
        h.incW = std::max(1, at(9));
        h.incH = std::max(1, at(10));
    }
    return h;
}

// ---- screens ------------------------------------------------------------------
static QRect screenAt(QPoint p)
{
    QScreen *s = QGuiApplication::screenAt(p);
    if (!s)
        s = QGuiApplication::primaryScreen();
    return s->geometry();
}

static QRect primaryRect() { return QGuiApplication::primaryScreen()->geometry(); }
static QRect rootRect() { return QGuiApplication::primaryScreen()->virtualGeometry(); }

// Shrink a frame size so the whole frame fits in the area (the client shrinks with it).
// Porthole frames keep their square aspect.
static QSize fitTo(QSize fs, bool square, const QRect &area)
{
    if (square) {
        int d = std::min({fs.width(), area.width(), area.height()});
        return {d, d};
    }
    return {std::min(fs.width(), area.width()), std::min(fs.height(), area.height())};
}

static QByteArray atomName(xcb_atom_t a)
{
    if (a == XCB_ATOM_NONE)
        return "None";
    auto *r = xcb_get_atom_name_reply(C, xcb_get_atom_name(C, a), nullptr);
    QByteArray n = r ? QByteArray(xcb_get_atom_name_name(r), xcb_get_atom_name_name_length(r)) : QByteArray::number(a);
    free(r);
    return n;
}

static QByteArray atomList(const std::vector<uint32_t> &v)
{
    QByteArray out;
    for (uint32_t a : v)
        out += (out.isEmpty() ? "" : ",") + atomName(a);
    return out.isEmpty() ? QByteArray("-") : out;
}

// WM_CLASS is "instance\0class\0"; return "instance/class".
static QByteArray wmClass(xcb_window_t w)
{
    auto *r = xcb_get_property_reply(C, xcb_get_property(C, 0, w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 0, 64), nullptr);
    QByteArray out("-");
    if (r) {
        QByteArray raw(static_cast<const char *>(xcb_get_property_value(r)), xcb_get_property_value_length(r));
        if (!raw.isEmpty())
            out = raw.split('\0').mid(0, 2).join('/');
        free(r);
    }
    return out;
}

static const char *rectStr(const QRect &r)
{
    static char buf[4][64];
    static int i = 0;
    i = (i + 1) % 4;
    snprintf(buf[i], sizeof buf[i], "%dx%d+%d+%d", r.width(), r.height(), r.x(), r.y());
    return buf[i];
}

// Environment for programs qtwm starts: undo the high-DPI override qtwm sets for itself.
// The environment qtwm was started with, captured before Qt (or a Qt plugin) can change qtwm's own:
// programs qtwm launches get exactly what the session gave qtwm.
static QProcessEnvironment gLaunchEnv;

static void launch(QStringList argv)
{
    if (argv.isEmpty())
        return;
    QProcess p;
    p.setProgram(argv.takeFirst());
    p.setArguments(argv);
    p.setProcessEnvironment(gLaunchEnv);
    qint64 pid = 0;
    bool ok = p.startDetached(&pid);
    wmlog("launch %s %s pid=%lld", p.program().toUtf8().constData(), ok ? "ok" : "FAILED", (long long)pid);
}

// ---- wallpaper --------------------------------------------------------------
// The desktop background: an image (QTWM_WALLPAPER, or path= in ~/.config/qtwm/qtwm.conf [wallpaper]) drawn
// on each monitor in a mode (fill, fit, center, tile, stretch), over a solid color. Painted into a pixmap
// that becomes the root window's background, and published as _XROOTPMAP_ID / ESETROOT_PMAP_ID so
// pseudo-transparent panels and terminals can use it. qtwm keeps the pixmap until it replaces it.
static xcb_pixmap_t gWallPixmap = 0;

static QString wallpaperSetting(const char *env, const char *key, const QString &fallback)
{
    QString v = qEnvironmentVariable(env);
    if (!v.isEmpty())
        return v;
    QSettings s(QDir::homePath() + "/.config/qtwm/qtwm.conf", QSettings::IniFormat);
    return s.value(QString("wallpaper/") + key, fallback).toString();
}

static void applyWallpaper()
{
    QString path = wallpaperSetting("QTWM_WALLPAPER", "path", QString());
    QString mode = wallpaperSetting("QTWM_WALLPAPER_MODE", "mode", "fill").toLower();
    QString color = wallpaperSetting("QTWM_BACKGROUND", "color", "#0b1016");
    if (path.startsWith("~/"))
        path = QDir::homePath() + path.mid(1);

    auto *scr = xcb_setup_roots_iterator(xcb_get_setup(C)).data;
    if (scr->root_depth != 24 && scr->root_depth != 32) {
        wmlog("wallpaper: root depth %d not supported", scr->root_depth);
        return;
    }
    QImage img;
    if (!path.isEmpty() && !img.load(path))
        wmlog("wallpaper: can't load %s", path.toUtf8().constData());

    QRect vr = rootRect();
    QImage canvas(vr.size(), QImage::Format_RGB32);
    QColor bg(color.toLatin1().constData());
    canvas.fill(bg.isValid() ? bg : QColor(0x0b, 0x10, 0x16));
    if (!img.isNull()) {
        QPainter p(&canvas);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        for (QScreen *s : QGuiApplication::screens()) {
            QRect g = s->geometry().translated(-vr.topLeft());
            p.save();
            p.setClipRect(g);
            if (mode == "tile") {
                p.setBrushOrigin(g.topLeft());
                p.fillRect(g, QBrush(img));
            } else if (mode == "center") {
                p.drawImage(g.center() - QPoint(img.width() / 2, img.height() / 2), img);
            } else {
                Qt::AspectRatioMode ar = mode == "stretch" ? Qt::IgnoreAspectRatio
                                        : mode == "fit"     ? Qt::KeepAspectRatio
                                                            : Qt::KeepAspectRatioByExpanding;  // fill
                QSize sz = img.size().scaled(g.size(), ar);
                QRect target(QPoint(0, 0), sz);
                target.moveCenter(g.center());
                p.drawImage(target, img);
            }
            p.restore();
        }
    }

    // Upload in strips that fit the server's maximum request size. Format_RGB32 is 32 bits per pixel in
    // host byte order, which is what a local 24/32-bit TrueColor server takes as a ZPixmap.
    const int w = canvas.width(), h = canvas.height();
    xcb_pixmap_t pm = xcb_generate_id(C);
    xcb_create_pixmap(C, scr->root_depth, pm, ROOT, w, h);
    xcb_gcontext_t gc = xcb_generate_id(C);
    xcb_create_gc(C, gc, pm, 0, nullptr);
    const uint32_t maxBytes = xcb_get_maximum_request_length(C) * 4 - 64;
    const int rowsPer = std::max(1, int(maxBytes / uint32_t(canvas.bytesPerLine())));
    for (int y = 0; y < h; y += rowsPer) {
        int rows = std::min(rowsPer, h - y);
        xcb_put_image(C, XCB_IMAGE_FORMAT_Z_PIXMAP, pm, gc, w, rows, 0, y, 0, scr->root_depth,
                      rows * canvas.bytesPerLine(), canvas.constScanLine(y));
    }
    xcb_free_gc(C, gc);

    xcb_change_window_attributes(C, ROOT, XCB_CW_BACK_PIXMAP, &pm);
    xcb_clear_area(C, 0, ROOT, 0, 0, 0, 0);
    for (const char *name : {"_XROOTPMAP_ID", "ESETROOT_PMAP_ID"})
        xcb_change_property(C, XCB_PROP_MODE_REPLACE, ROOT, internAtom(name), XCB_ATOM_PIXMAP, 32, 1, &pm);
    if (gWallPixmap)
        xcb_free_pixmap(C, gWallPixmap);
    gWallPixmap = pm;
    xcb_flush(C);
    wmlog("wallpaper: %s mode=%s color=%s %dx%d", path.isEmpty() ? "(none)" : path.toUtf8().constData(),
          mode.toUtf8().constData(), color.toUtf8().constData(), w, h);
}

class WM;

// ---- frame ----------------------------------------------------------------
class Frame : public QWidget
{
public:
    enum Shape { Chamfer, Porthole };
    // _NET_WM_MOVERESIZE directions; edge drags on our own frame use the same values.
    enum Dir { TopLeft = 0, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left, Move = 8 };

    Frame(WM *wm, xcb_window_t client, bool bare)
        : QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint | Qt::X11BypassWindowManagerHint | Qt::WindowDoesNotAcceptFocus),
          wm(wm), client(client), bare(bare)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setMouseTracking(true);  // resize cursors on the frame edges
    }

    bool decorated() const { return !bare && !fullscreen; }

    // Where the client sits inside this frame, for the current style, state and size.
    QRect clientRect() const
    {
        if (fullscreen)
            return rect();
        if (bare)
            return rect().adjusted(1, 1, -1, -1);
        if (shape == Chamfer)
            return {BORDER, TITLE, width() - 2 * BORDER, height() - TITLE - BORDER};
        int s = sideForDiameter(width());
        return {(width() - s) / 2, (height() - s) / 2, s, s};
    }

    // Frame size needed to hold a client of the given size.
    QSize frameSizeFor(int cw, int ch) const
    {
        if (fullscreen)
            return size();
        if (bare)
            return {cw + 2, ch + 2};
        if (shape == Chamfer)
            return {cw + 2 * BORDER, ch + TITLE + BORDER};
        int d = diameterForSide(std::max(cw, ch));
        return {d, d};
    }

    void applyMask()
    {
        if (!decorated()) {
            clearMask();
        } else if (shape == Chamfer) {
            QPolygon tri;  // detached accent triangle in the bottom-left corner
            tri << QPoint(0, height()) << QPoint(0, height() - 5) << QPoint(5, height());
            setMask(QRegion(hudOutline(0)).united(QRegion(tri)));
        } else {
            setMask(QRegion(rect(), QRegion::Ellipse));
        }
    }

    void toggleShape();
    void startDrag(int dir, QPoint globalStart);  // used by _NET_WM_MOVERESIZE and Super+drag

    WM *wm;
    xcb_window_t client;
    xcb_window_t transientFor = XCB_NONE;
    QString title;
    bool active = false;
    bool bare = false;
    bool fullscreen = false;
    bool maximized = false;
    bool snapped = false;      // tiled to the left or right half of the screen
    bool iconic = false;       // minimized: frame hidden, client unmapped, WM_STATE Iconic
    bool above = false;        // _NET_WM_STATE_ABOVE
    bool acceptsInput = true;  // WM_HINTS input field
    bool takeFocus = false;    // WM_TAKE_FOCUS in WM_PROTOCOLS
    int ignoreUnmaps = 0;      // UnmapNotify events caused by our own unmaps
    SizeHints hints;
    std::vector<uint32_t> extraStates;  // _NET_WM_STATE atoms we keep but don't act on (modal, skip-taskbar...)
    QRect fsRestore, maxRestore, snapRestore;
    Shape shape = Chamfer;

    static Qt::CursorShape cursorFor(int dir)
    {
        switch (dir) {
        case Left: case Right: return Qt::SizeHorCursor;
        case Top: case Bottom: return Qt::SizeVerCursor;
        case TopLeft: case BottomRight: return Qt::SizeFDiagCursor;
        case TopRight: case BottomLeft: return Qt::SizeBDiagCursor;
        default: return Qt::ArrowCursor;
        }
    }

    void resetCursor()
    {
        if (!dragging && cursor().shape() != Qt::ArrowCursor)
            setCursor(Qt::ArrowCursor);
    }

protected:
    void resizeEvent(QResizeEvent *) override { applyMask(); }
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;

private:
    static int sideForDiameter(int d) { return std::max(1, int(std::floor((d / 2.0 - RIM) * M_SQRT2))); }
    static int diameterForSide(int s) { return std::max(MIN_D, 2 * (int(std::ceil(s / M_SQRT2)) + RIM) + 1); }

    // HUD outline inset by d px: four 45-degree corner cuts and a shallow dip in the top edge.
    // k nudges the cut so an inset line stays parallel to the outer one.
    QPolygon hudOutline(int d) const
    {
        int w = width() - 1, h = height() - 1, k = int(d * 0.414);
        int n1 = int(width() * 0.44), n2 = int(width() * 0.53);
        QPolygon p;
        p << QPoint(TL_CH + k, d)
          << QPoint(n1, d) << QPoint(n1 + NOTCH, d + NOTCH) << QPoint(n2 - NOTCH, d + NOTCH) << QPoint(n2, d)
          << QPoint(w - TR_CH - k, d) << QPoint(w - d, TR_CH + k)
          << QPoint(w - d, h - BOT_CH - k) << QPoint(w - BOT_CH - k, h - d)
          << QPoint(BOT_CH + k, h - d) << QPoint(d, h - BOT_CH - k)
          << QPoint(d, TL_CH + k);
        return p;
    }

    QRect closeRect() const
    {
        if (!decorated())
            return {};
        if (shape == Chamfer)
            return {width() - 19, 6, 14, 14};  // over the X in the filled top-right block
        QRect cr = clientRect();
        int band = height() - cr.bottom();
        return {width() / 2 - 7, cr.bottom() + band / 2 - 9, 14, 14};
    }

    // Which drag a press at p starts: a resize direction, or Move.
    int hitTest(QPoint p) const
    {
        if (!decorated() || hints.fixed())
            return Move;
        if (shape == Porthole)
            return p.x() > clientRect().right() ? BottomRight : Move;
        const bool l = p.x() < BORDER, r = p.x() >= width() - BORDER, b = p.y() >= height() - BORDER;
        if ((b && p.x() >= width() - GRIP) || (r && p.y() >= height() - GRIP))
            return BottomRight;
        if ((b && p.x() < GRIP) || (l && p.y() >= height() - GRIP))
            return BottomLeft;
        if (b)
            return Bottom;
        if (r && p.y() >= TITLE)
            return Right;
        if (l && p.y() >= TITLE)
            return Left;
        return Move;
    }

    void paintChamfer(QPainter &p, const QColor &bg, const QColor &line);
    void paintPorthole(QPainter &p, const QColor &bg, const QColor &line);

    bool dragging = false;
    bool grabbed = false;
    int dragDir = Move;
    QPoint dragStart;
    QRect startGeom;
};

// ---- window manager -------------------------------------------------------
class WM : public QAbstractNativeEventFilter
{
public:
    QHash<xcb_window_t, Frame *> frames;
    std::vector<xcb_window_t> clientOrder;  // mapping order, for _NET_CLIENT_LIST
    std::vector<xcb_window_t> stackOrder;   // bottom to top, for _NET_CLIENT_LIST_STACKING
    std::vector<xcb_window_t> mru;          // most recently focused first: Alt+Tab and focus fallback
    Frame *active = nullptr;
    xcb_window_t checkWindow = XCB_NONE;

    // Panels (_NET_WM_WINDOW_TYPE_DOCK) and the screen edges they reserve.
    struct Strut { int side; QRect area; };  // side: 0 left, 1 right, 2 top, 3 bottom
    QHash<xcb_window_t, std::vector<Strut>> docks;

    // ---- EWMH root properties ----
    void publishEwmh()
    {
        // _NET_SUPPORTING_WM_CHECK: a child of root that names us; apps use it to detect an EWMH WM.
        checkWindow = xcb_generate_id(C);
        xcb_create_window(C, XCB_COPY_FROM_PARENT, checkWindow, ROOT, -10, -10, 1, 1, 0,
                          XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        setProp32(ROOT, A.NET_SUPPORTING_WM_CHECK, XCB_ATOM_WINDOW, {checkWindow});
        setProp32(checkWindow, A.NET_SUPPORTING_WM_CHECK, XCB_ATOM_WINDOW, {checkWindow});
        xcb_change_property(C, XCB_PROP_MODE_REPLACE, checkWindow, A.NET_WM_NAME, A.UTF8_STRING, 8, 4, "qtwm");

        // ICCCM manager selection WM_S<screen>: xfce4-panel and others wait for its owner before starting.
        // SubstructureRedirect on root already made sure no other WM runs, so this is a plain claim.
        {
            int screenNum = 0;
            for (auto it = xcb_setup_roots_iterator(xcb_get_setup(C)); it.rem; xcb_screen_next(&it), ++screenNum)
                if (it.data->root == ROOT)
                    break;
            xcb_atom_t wmSel = internAtom(QByteArray("WM_S" + QByteArray::number(screenNum)).constData());
            xcb_set_selection_owner(C, checkWindow, wmSel, XCB_CURRENT_TIME);
            auto *o = xcb_get_selection_owner_reply(C, xcb_get_selection_owner(C, wmSel), nullptr);
            bool owned = o && o->owner == checkWindow;
            free(o);
            if (owned) {
                // Announce it: a MANAGER client message to root (ICCCM 2.8).
                xcb_client_message_event_t ev = {};
                ev.response_type = XCB_CLIENT_MESSAGE;
                ev.window = ROOT;
                ev.type = internAtom("MANAGER");
                ev.format = 32;
                ev.data.data32[0] = XCB_CURRENT_TIME;
                ev.data.data32[1] = wmSel;
                ev.data.data32[2] = checkWindow;
                xcb_send_event(C, 0, ROOT, XCB_EVENT_MASK_STRUCTURE_NOTIFY, reinterpret_cast<const char *>(&ev));
            }
            wmlog("WM_S%d selection %s", screenNum, owned ? "owned" : "NOT owned");
        }

        setProp32(ROOT, A.NET_SUPPORTED, XCB_ATOM_ATOM,
                  {A.NET_SUPPORTED, A.NET_SUPPORTING_WM_CHECK, A.NET_CLIENT_LIST, A.NET_CLIENT_LIST_STACKING,
                   A.NET_ACTIVE_WINDOW, A.NET_NUMBER_OF_DESKTOPS, A.NET_CURRENT_DESKTOP, A.NET_DESKTOP_GEOMETRY,
                   A.NET_DESKTOP_VIEWPORT, A.NET_WORKAREA, A.NET_CLOSE_WINDOW, A.NET_WM_MOVERESIZE,
                   A.NET_MOVERESIZE_WINDOW, A.NET_WM_NAME,
                   A.NET_FRAME_EXTENTS, A.NET_REQUEST_FRAME_EXTENTS, A.NET_WM_DESKTOP, A.NET_WM_STRUT,
                   A.NET_WM_STRUT_PARTIAL, A.NET_WM_ALLOWED_ACTIONS, A.ACT_MOVE, A.ACT_RESIZE, A.ACT_MINIMIZE,
                   A.ACT_MAXIMIZE_HORZ, A.ACT_MAXIMIZE_VERT, A.ACT_FULLSCREEN, A.ACT_CLOSE, A.ACT_ABOVE,
                   A.NET_WM_STATE, A.NET_WM_STATE_FULLSCREEN, A.NET_WM_STATE_MAXIMIZED_VERT,
                   A.NET_WM_STATE_MAXIMIZED_HORZ, A.NET_WM_STATE_HIDDEN, A.NET_WM_STATE_ABOVE,
                   A.NET_WM_STATE_FOCUSED, A.NET_WM_STATE_MODAL, A.NET_WM_STATE_SKIP_TASKBAR,
                   A.NET_WM_STATE_SKIP_PAGER, A.NET_WM_STATE_DEMANDS_ATTENTION, A.NET_WM_WINDOW_TYPE, A.T_DESKTOP,
                   A.T_DOCK, A.T_SPLASH, A.T_DIALOG, A.T_NOTIFICATION, A.T_TOOLTIP, A.T_MENU, A.T_POPUP_MENU,
                   A.T_DROPDOWN_MENU, A.T_COMBO, A.T_DND, A.T_NORMAL, A.T_UTILITY});
        // One desktop: pagers and taskbars (tint2 and friends) want these to exist.
        setProp32(ROOT, A.NET_NUMBER_OF_DESKTOPS, XCB_ATOM_CARDINAL, {1});
        setProp32(ROOT, A.NET_CURRENT_DESKTOP, XCB_ATOM_CARDINAL, {0});
        QRect vr = rootRect();
        setProp32(ROOT, A.NET_DESKTOP_GEOMETRY, XCB_ATOM_CARDINAL, {uint32_t(vr.width()), uint32_t(vr.height())});
        setProp32(ROOT, A.NET_DESKTOP_VIEWPORT, XCB_ATOM_CARDINAL, {0, 0});
        setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {XCB_NONE});
        updateClientList();
        updateWorkArea();
        xcb_flush(C);
    }

    void updateClientList()
    {
        setProp32(ROOT, A.NET_CLIENT_LIST, XCB_ATOM_WINDOW, clientOrder);
        setProp32(ROOT, A.NET_CLIENT_LIST_STACKING, XCB_ATOM_WINDOW, stackOrder);
    }

    // ---- work area (screen minus panel struts) ----
    QRect workArea(const QRect &screen) const
    {
        QRect wa = screen;
        for (auto it = docks.cbegin(); it != docks.cend(); ++it) {
            for (const Strut &s : it.value()) {
                if (!s.area.intersects(screen))
                    continue;
                switch (s.side) {
                case 0: wa.setLeft(std::max(wa.left(), s.area.right() + 1)); break;
                case 1: wa.setRight(std::min(wa.right(), s.area.left() - 1)); break;
                case 2: wa.setTop(std::max(wa.top(), s.area.bottom() + 1)); break;
                case 3: wa.setBottom(std::min(wa.bottom(), s.area.top() - 1)); break;
                }
            }
        }
        return (wa.width() < 100 || wa.height() < 100) ? screen : wa;  // ignore struts that eat the screen
    }

    QRect frameScreen(const Frame *f) const { return screenAt(f->geometry().center()); }

    void updateWorkArea()
    {
        QRect wa = workArea(primaryRect());
        setProp32(ROOT, A.NET_WORKAREA, XCB_ATOM_CARDINAL,
                  {uint32_t(wa.x()), uint32_t(wa.y()), uint32_t(wa.width()), uint32_t(wa.height())});
        for (Frame *f : std::as_const(frames)) {
            if (f->maximized && !f->fullscreen) {
                f->setGeometry(workArea(frameScreen(f)));
                placeClient(f);
            }
        }
        xcb_flush(C);
    }

    // _NET_WM_STRUT_PARTIAL: left, right, top, bottom, left_start_y, left_end_y, right_start_y, right_end_y,
    // top_start_x, top_end_x, bottom_start_x, bottom_end_x. _NET_WM_STRUT is the first four, full length.
    std::vector<Strut> readStruts(xcb_window_t w) const
    {
        const QRect root = rootRect();
        const int W = root.width(), H = root.height();
        auto p = readProp32(w, A.NET_WM_STRUT_PARTIAL, XCB_ATOM_CARDINAL, 12);
        if (p.size() < 12) {
            auto s = readProp32(w, A.NET_WM_STRUT, XCB_ATOM_CARDINAL, 4);
            if (s.size() < 4)
                return {};
            p = {s[0], s[1], s[2], s[3], 0, uint32_t(H - 1), 0, uint32_t(H - 1), 0, uint32_t(W - 1), 0, uint32_t(W - 1)};
        }
        auto span = [](uint32_t a, uint32_t b, int full) {  // a zero range means the whole edge
            return (a == 0 && b == 0) ? std::make_pair(0, full - 1) : std::make_pair(int(a), int(b));
        };
        std::vector<Strut> out;
        if (p[0]) { auto s = span(p[4], p[5], H);  out.push_back({0, QRect(QPoint(0, s.first), QPoint(int(p[0]) - 1, s.second))}); }
        if (p[1]) { auto s = span(p[6], p[7], H);  out.push_back({1, QRect(QPoint(W - int(p[1]), s.first), QPoint(W - 1, s.second))}); }
        if (p[2]) { auto s = span(p[8], p[9], W);  out.push_back({2, QRect(QPoint(s.first, 0), QPoint(s.second, int(p[2]) - 1))}); }
        if (p[3]) { auto s = span(p[10], p[11], W); out.push_back({3, QRect(QPoint(s.first, H - int(p[3])), QPoint(s.second, H - 1))}); }
        return out;
    }

    void manageDock(xcb_window_t w)
    {
        uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(C, w, XCB_CW_EVENT_MASK, &mask);
        docks.insert(w, readStruts(w));
        wmlog("dock 0x%x class=%s struts=%d", w, wmClass(w).constData(), int(docks.value(w).size()));
        xcb_map_window(C, w);
        uint32_t above = XCB_STACK_MODE_ABOVE;
        xcb_configure_window(C, w, XCB_CONFIG_WINDOW_STACK_MODE, &above);
        updateWorkArea();
    }

    void forgetDock(xcb_window_t w)
    {
        if (docks.remove(w)) {
            wmlog("dock 0x%x gone", w);
            updateWorkArea();
        }
    }

    // ---- event dispatch ----
    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override
    {
        if (type != "xcb_generic_event_t")
            return false;
        auto *ev = static_cast<xcb_generic_event_t *>(message);
        const bool synthetic = ev->response_type & 0x80;
        switch (ev->response_type & ~0x80) {
        case XCB_MAP_REQUEST:
            manage(reinterpret_cast<xcb_map_request_event_t *>(ev)->window);
            return true;
        case XCB_CONFIGURE_REQUEST:
            configureRequest(reinterpret_cast<xcb_configure_request_event_t *>(ev));
            return true;
        case XCB_UNMAP_NOTIFY: {
            auto *e = reinterpret_cast<xcb_unmap_notify_event_t *>(ev);
            if (Frame *f = frames.value(e->window)) {
                if (e->event == e->window && !synthetic) {
                    if (f->ignoreUnmaps > 0)
                        --f->ignoreUnmaps;  // our own unmap (minimize)
                    else
                        unmanage(e->window, false);
                    return true;
                }
                // ICCCM 4.1.4: a minimized client withdraws with a synthetic UnmapNotify sent to root.
                if (synthetic && e->event == ROOT) {
                    unmanage(e->window, false);
                    return true;
                }
            }
            if (e->event == e->window && docks.contains(e->window)) {
                forgetDock(e->window);
                return true;
            }
            return false;
        }
        case XCB_DESTROY_NOTIFY: {
            auto *e = reinterpret_cast<xcb_destroy_notify_event_t *>(ev);
            if (e->event == e->window && frames.contains(e->window)) {
                unmanage(e->window, true);
                return true;
            }
            if (e->event == e->window && docks.contains(e->window)) {
                forgetDock(e->window);
                return true;
            }
            return false;
        }
        case XCB_PROPERTY_NOTIFY:
            return propertyNotify(reinterpret_cast<xcb_property_notify_event_t *>(ev));
        case XCB_CLIENT_MESSAGE:
            return clientMessage(reinterpret_cast<xcb_client_message_event_t *>(ev));
        case XCB_BUTTON_PRESS:
            return buttonPress(reinterpret_cast<xcb_button_press_event_t *>(ev));
        case XCB_ENTER_NOTIFY: {
            // The pointer left a frame edge for the client: drop any resize cursor, since a client
            // without its own cursor shows the frame's.
            auto *e = reinterpret_cast<xcb_enter_notify_event_t *>(ev);
            if (Frame *f = frames.value(e->event)) {
                f->resetCursor();
                return true;
            }
            return false;
        }
        case XCB_KEY_PRESS: {
            auto *e = reinterpret_cast<xcb_key_press_event_t *>(ev);
            return e->event == ROOT && keyPress(e);
        }
        case XCB_KEY_RELEASE: {
            auto *e = reinterpret_cast<xcb_key_release_event_t *>(ev);
            return e->event == ROOT && keyRelease(e);
        }
        case XCB_MAPPING_NOTIFY: {
            auto *e = reinterpret_cast<xcb_mapping_notify_event_t *>(ev);
            if (e->request != XCB_MAPPING_POINTER)
                grabKeys();  // keyboard layout changed: keycodes for our bindings may have moved
            return false;    // Qt needs it too
        }
        default:
            return false;
        }
    }

    bool buttonPress(xcb_button_press_event_t *e)
    {
        // Click on the bare desktop: right button opens the root menu.
        if (e->event == ROOT) {
            if (e->child != XCB_NONE)
                return false;
            if (e->detail == 3)
                showRootMenu(QPoint(e->root_x, e->root_y));
            return true;
        }
        // Passive grab on a client: click-to-focus, then replay the click to the client.
        Frame *f = frames.value(e->event);
        if (!f)
            return false;
        focus(f);
        // Super + left drag moves, Super + right drag resizes from the nearest corner.
        if ((e->state & MOD_RELEVANT) == MOD_SUPER && (e->detail == 1 || e->detail == 3) && !f->fullscreen) {
            // End the passive grab this press activated, so the frame's own pointer grab (Qt uses an
            // XInput2 device grab) can take over while the button is still held.
            xcb_allow_events(C, XCB_ALLOW_ASYNC_POINTER, e->time);
            xcb_ungrab_pointer(C, e->time);
            xcb_flush(C);
            int dir = Frame::Move;
            if (e->detail == 3) {
                QPoint lp = QPoint(e->root_x, e->root_y) - f->pos();
                bool left = lp.x() < f->width() / 2, top = lp.y() < f->height() / 2;
                dir = top ? (left ? Frame::TopLeft : Frame::TopRight) : (left ? Frame::BottomLeft : Frame::BottomRight);
            }
            f->startDrag(dir, QPoint(e->root_x, e->root_y));
            xcb_flush(C);
            return true;
        }
        xcb_allow_events(C, XCB_ALLOW_REPLAY_POINTER, e->time);
        xcb_flush(C);
        return true;
    }

    bool propertyNotify(xcb_property_notify_event_t *e)
    {
        if (docks.contains(e->window)) {
            if (e->atom == A.NET_WM_STRUT || e->atom == A.NET_WM_STRUT_PARTIAL) {
                docks.insert(e->window, readStruts(e->window));
                updateWorkArea();
                return true;
            }
            return false;
        }
        Frame *f = frames.value(e->window);
        if (!f)
            return false;
        if (e->atom == A.NET_WM_NAME || e->atom == XCB_ATOM_WM_NAME) {
            f->title = clientTitle(e->window);
            f->update();
        } else if (e->atom == A.MOTIF_WM_HINTS) {
            // Apps can switch their own title bar on or off at runtime (Chrome's "use system title bar").
            bool bare = wantsNoDecorations(f->client);
            if (bare != f->bare) {
                QRect cr = f->clientRect();
                QPoint at = f->pos() + cr.topLeft();
                f->bare = bare;
                QSize fs = f->frameSizeFor(cr.width(), cr.height());
                QPoint off = f->clientRect().topLeft();
                if (!f->fullscreen && !f->maximized && !f->snapped)
                    f->setGeometry(QRect(at - off, fs));
                f->applyMask();
                placeClient(f);
                f->update();
            }
        } else if (e->atom == XCB_ATOM_WM_HINTS || e->atom == A.WM_PROTOCOLS) {
            readFocusHints(f);
        } else if (e->atom == XCB_ATOM_WM_NORMAL_HINTS) {
            f->hints = readSizeHints(f->client);
        } else if (e->atom == XCB_ATOM_WM_TRANSIENT_FOR) {
            auto tf = readProp32(f->client, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 1);
            f->transientFor = tf.empty() ? XCB_NONE : tf[0];
        } else {
            return false;
        }
        return true;
    }

    bool clientMessage(xcb_client_message_event_t *e)
    {
        Frame *f = frames.value(e->window);
        if (gLog && e->format == 32 && !QWidget::find(WId(e->window)))
            wmlog("clientmsg 0x%x %s [%u %u %u %u %u]%s", e->window, atomName(e->type).constData(),
                  e->data.data32[0], e->data.data32[1], e->data.data32[2], e->data.data32[3], e->data.data32[4],
                  (f || e->type == A.NET_REQUEST_FRAME_EXTENTS) ? "" : " (unmanaged window, ignored)");
        if (gLog && f && e->type == A.NET_WM_STATE)
            wmlog("  state action=%u %s %s", e->data.data32[0], atomName(e->data.data32[1]).constData(),
                  atomName(e->data.data32[2]).constData());
        const uint32_t *d = e->data.data32;

        // Sent before the window is mapped (GTK, Chrome) so the app can size itself for our frame.
        if (e->type == A.NET_REQUEST_FRAME_EXTENTS) {
            if (wantsNoDecorations(e->window))
                setProp32(e->window, A.NET_FRAME_EXTENTS, XCB_ATOM_CARDINAL, {1, 1, 1, 1});
            else
                setProp32(e->window, A.NET_FRAME_EXTENTS, XCB_ATOM_CARDINAL,
                          {uint32_t(BORDER), uint32_t(BORDER), uint32_t(TITLE), uint32_t(BORDER)});
            xcb_flush(C);
            return true;
        }
        if (!f)
            return false;
        if (e->type == A.NET_WM_STATE) {
            // data: action (0 remove, 1 add, 2 toggle), prop1, prop2
            auto apply = [&](bool cur) { return d[0] == 2 ? !cur : d[0] == 1; };
            bool maxDone = false;
            for (uint32_t atom : {d[1], d[2]}) {
                if (atom == XCB_ATOM_NONE)
                    continue;
                if (atom == A.NET_WM_STATE_FULLSCREEN) {
                    setFullscreen(f, apply(f->fullscreen));
                } else if (atom == A.NET_WM_STATE_MAXIMIZED_VERT || atom == A.NET_WM_STATE_MAXIMIZED_HORZ) {
                    if (!maxDone)  // qtwm maximizes both ways or not at all
                        setMaximized(f, apply(f->maximized));
                    maxDone = true;
                } else if (atom == A.NET_WM_STATE_HIDDEN) {
                    if (apply(f->iconic))
                        iconify(f);
                    else
                        focus(f);
                } else if (atom == A.NET_WM_STATE_ABOVE) {
                    setAbove(f, apply(f->above));
                } else if (atom != A.NET_WM_STATE_FOCUSED) {  // FOCUSED is ours to set
                    bool cur = contains(f->extraStates, atom);
                    bool want = apply(cur);
                    if (want && !cur)
                        f->extraStates.push_back(atom);
                    else if (!want && cur)
                        eraseValue(f->extraStates, atom);
                    updateNetState(f);
                }
            }
            return true;
        }
        if (e->type == A.WM_CHANGE_STATE) {  // ICCCM 4.1.4: data[0] == IconicState asks to be minimized
            if (d[0] == ICONIC_STATE)
                iconify(f);
            return true;
        }
        if (e->type == A.NET_ACTIVE_WINDOW) {
            focus(f);  // also un-minimizes
            return true;
        }
        if (e->type == A.NET_CLOSE_WINDOW) {
            close(f);
            return true;
        }
        if (e->type == A.NET_WM_MOVERESIZE) {
            // data: x_root, y_root, direction, button, source. 0-7 size, 8 move, 11 cancel.
            if (d[2] <= 8 && !f->fullscreen)
                f->startDrag(int(d[2]), QPoint(int(int32_t(d[0])), int(int32_t(d[1]))));
            return true;
        }
        if (e->type == A.NET_MOVERESIZE_WINDOW) {
            // data: gravity|flags (bits 8-11: x, y, width, height present), x, y, width, height.
            // Pagers and wmctrl -e use it. Gravity is treated as static, like a ConfigureRequest.
            if (!(f->fullscreen || f->maximized || f->snapped))
                moveResizeClient(f, (d[0] >> 8) & 0xf, int(int32_t(d[1])), int(int32_t(d[2])), int(d[3]), int(d[4]));
            return true;
        }
        if (e->type == A.GTK_SHOW_WINDOW_MENU) {  // GTK header bar right-click: data = device, x_root, y_root
            showWindowMenu(f, QPoint(int(int32_t(d[1])), int(int32_t(d[2]))));
            return true;
        }
        if (e->type == A.NET_WM_DESKTOP)  // one desktop only
            return true;
        return false;
    }

    void readFocusHints(Frame *f)
    {
        // WM_HINTS: {flags, input, ...}; flags bit 0 = input field valid.
        auto h = readProp32(f->client, XCB_ATOM_WM_HINTS, XCB_ATOM_WM_HINTS, 9);
        f->acceptsInput = !(h.size() >= 2 && (h[0] & 1) && h[1] == 0);
        f->takeFocus = contains(readProp32(f->client, A.WM_PROTOCOLS, XCB_ATOM_ATOM, 32), A.WM_TAKE_FOCUS);
    }

    // ---- manage / unmanage ----
    // adopting = window was already mapped at startup (e.g. after a WM restart): its current
    // position is the client's, so shift back to put the frame where the old frame was.
    void manage(xcb_window_t w, bool adopting = false)
    {
        if (Frame *f = frames.value(w)) {  // a minimized client mapping itself again asks to be restored
            wmlog("map 0x%x already managed%s", w, f->iconic ? ", restoring" : "");
            if (f->iconic)
                focus(f);
            else
                xcb_map_window(C, w);
            xcb_flush(C);
            return;
        }
        auto *a = xcb_get_window_attributes_reply(C, xcb_get_window_attributes(C, w), nullptr);
        if (!a)
            return;
        bool skip = a->override_redirect;
        free(a);
        if (skip || QWidget::find(WId(w)) || w == checkWindow || docks.contains(w)) {
            wmlog("map 0x%x passthrough (override=%d own=%d dock=%d)", w, int(skip),
                  int(QWidget::find(WId(w)) != nullptr || w == checkWindow), int(docks.contains(w)));
            xcb_map_window(C, w);
            xcb_flush(C);
            return;
        }

        // Window types that never get a frame: panels, desktops, popups, notifications.
        auto types = readProp32(w, A.NET_WM_WINDOW_TYPE, XCB_ATOM_ATOM, 16);
        for (xcb_atom_t t : {A.T_DESKTOP, A.T_DOCK, A.T_SPLASH, A.T_NOTIFICATION, A.T_TOOLTIP, A.T_MENU,
                             A.T_POPUP_MENU, A.T_DROPDOWN_MENU, A.T_COMBO, A.T_DND}) {
            if (contains(types, t)) {
                wmlog("map 0x%x unframed type=%s class=%s", w, atomName(t).constData(), wmClass(w).constData());
                if (t == A.T_DOCK) {
                    manageDock(w);
                    xcb_flush(C);
                    return;
                }
                if (t == A.T_DESKTOP) {
                    uint32_t below = XCB_STACK_MODE_BELOW;
                    xcb_configure_window(C, w, XCB_CONFIG_WINDOW_STACK_MODE, &below);
                }
                if (t == A.T_SPLASH)
                    centerUnframed(w);
                xcb_map_window(C, w);
                xcb_flush(C);
                return;
            }
        }

        auto *g = xcb_get_geometry_reply(C, xcb_get_geometry(C, w), nullptr);
        if (!g)
            return;
        int x = g->x, y = g->y, cw = g->width, ch = g->height;
        free(g);

        auto *f = new Frame(this, w, wantsNoDecorations(w));
        f->title = clientTitle(w);
        auto tf = readProp32(w, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 1);
        if (!tf.empty())
            f->transientFor = tf[0];
        readFocusHints(f);
        f->hints = readSizeHints(w);

        Frame *parent = frames.value(f->transientFor);
        const bool placed = adopting || f->hints.userPos || x > 0 || y > 0;
        QPoint anchor = parent ? parent->geometry().center() : placed ? QPoint(x, y) : QCursor::pos();
        QRect sr = workArea(screenAt(anchor));

        QSize want = f->frameSizeFor(cw, ch);
        f->resize(fitTo(want, false, sr));
        if (f->size() != want)
            wmlog("  fit 0x%x: frame %dx%d does not fit work area %s, shrunk to %dx%d", w, want.width(), want.height(),
                  rectStr(sr), f->width(), f->height());
        QPoint off = f->clientRect().topLeft();

        QPoint pos;
        if (adopting) {
            pos = QPoint(x, y) - off;
        } else if (parent) {  // dialogs open centered over the window they belong to
            QRect r(QPoint(0, 0), f->size());
            r.moveCenter(parent->geometry().center());
            pos = r.topLeft();
        } else if (placed) {
            pos = QPoint(x, y);
        } else if (contains(types, A.T_DIALOG)) {
            QRect r(QPoint(0, 0), f->size());
            r.moveCenter(sr.center());
            pos = r.topLeft();
        } else {  // client didn't ask for a position: cascade
            static int n = 0;
            pos = sr.topLeft() + QPoint(40 + (n % 10) * 30, 40 + (n % 10) * 30);
            ++n;
        }
        pos.setX(std::clamp(pos.x(), sr.left(), std::max(sr.left(), sr.right() + 1 - f->width())));
        pos.setY(std::clamp(pos.y(), sr.top(), std::max(sr.top(), sr.bottom() + 1 - f->height())));
        f->move(pos);
        wmlog("manage 0x%x class=%s title=\"%s\" req=%s bare=%d transient=0x%x%s types=%s focus(input=%d take=%d) hints(min=%dx%d max=%dx%d inc=%dx%d us=%d) -> frame %s client-offset %d,%d%s",
              w, wmClass(w).constData(), f->title.toUtf8().constData(), rectStr(QRect(x, y, cw, ch)), int(f->bare),
              f->transientFor, parent ? "" : (f->transientFor ? "(parent not managed)" : ""), atomList(types).constData(),
              int(f->acceptsInput), int(f->takeFocus), f->hints.minW, f->hints.minH, f->hints.maxW, f->hints.maxH,
              f->hints.incW, f->hints.incH, int(f->hints.userPos), rectStr(f->geometry()), off.x(), off.y(),
              adopting ? " [adopted]" : "");
        if (!rootRect().intersects(f->geometry()))
            wmlog("  WARNING frame %s is outside the screen %s", rectStr(f->geometry()), rectStr(rootRect()));
        auto fid = xcb_window_t(f->winId());
        // Redirect the client's own map and configure requests through us: once the client is our
        // frame's child, the root window's redirect no longer covers it. Keep the mask Qt selected.
        {
            auto *fa = xcb_get_window_attributes_reply(C, xcb_get_window_attributes(C, fid), nullptr);
            uint32_t fm = (fa ? fa->your_event_mask : 0) | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
            free(fa);
            xcb_change_window_attributes(C, fid, XCB_CW_EVENT_MASK, &fm);
        }

        uint32_t noBorder = 0;
        xcb_configure_window(C, w, XCB_CONFIG_WINDOW_BORDER_WIDTH, &noBorder);
        xcb_change_save_set(C, XCB_SET_MODE_INSERT, w);  // client survives if we crash
        xcb_reparent_window(C, w, fid, int16_t(off.x()), int16_t(off.y()));
        // Select after reparenting so the reparent's own UnmapNotify (for already-mapped
        // windows at startup) is never delivered to us.
        uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_ENTER_WINDOW;
        xcb_change_window_attributes(C, w, XCB_CW_EVENT_MASK, &mask);
        xcb_grab_button(C, 0, w, XCB_EVENT_MASK_BUTTON_PRESS, XCB_GRAB_MODE_SYNC, XCB_GRAB_MODE_ASYNC,
                        XCB_NONE, XCB_NONE, XCB_BUTTON_INDEX_ANY, XCB_MOD_MASK_ANY);

        frames.insert(w, f);
        clientOrder.push_back(w);
        stackOrder.push_back(w);
        mru.push_back(w);
        setProp32(w, A.NET_WM_DESKTOP, XCB_ATOM_CARDINAL, {0});
        setProp32(w, A.NET_WM_ALLOWED_ACTIONS, XCB_ATOM_ATOM,
                  {A.ACT_MOVE, A.ACT_RESIZE, A.ACT_MINIMIZE, A.ACT_MAXIMIZE_HORZ, A.ACT_MAXIMIZE_VERT,
                   A.ACT_FULLSCREEN, A.ACT_CLOSE, A.ACT_ABOVE});
        setWmState(w, NORMAL_STATE);
        updateClientList();
        f->show();
        xcb_map_window(C, w);

        // Honor states the client asked for before mapping (games, mpv --fs, restored browsers),
        // and keep the ones we don't act on (modal, skip-taskbar...) so they survive our updates.
        auto st = readProp32(w, A.NET_WM_STATE, XCB_ATOM_ATOM, 16);
        for (uint32_t s : st) {
            if (s != A.NET_WM_STATE_FULLSCREEN && s != A.NET_WM_STATE_MAXIMIZED_VERT &&
                s != A.NET_WM_STATE_MAXIMIZED_HORZ && s != A.NET_WM_STATE_HIDDEN && s != A.NET_WM_STATE_ABOVE &&
                s != A.NET_WM_STATE_FOCUSED && !contains(f->extraStates, s))
                f->extraStates.push_back(s);
        }
        f->above = contains(st, A.NET_WM_STATE_ABOVE);
        if (contains(st, A.NET_WM_STATE_MAXIMIZED_VERT) || contains(st, A.NET_WM_STATE_MAXIMIZED_HORZ))
            setMaximized(f, true);
        if (contains(st, A.NET_WM_STATE_FULLSCREEN))
            setFullscreen(f, true);

        placeClient(f);
        updateNetState(f);
        focus(f);
        xcb_flush(C);
    }

    void centerUnframed(xcb_window_t w)
    {
        auto *g = xcb_get_geometry_reply(C, xcb_get_geometry(C, w), nullptr);
        if (!g)
            return;
        if (g->x <= 0 && g->y <= 0) {
            QRect r(0, 0, g->width, g->height);
            r.moveCenter(screenAt(QCursor::pos()).center());
            uint32_t v[2] = {uint32_t(r.x()), uint32_t(r.y())};
            xcb_configure_window(C, w, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
        }
        free(g);
    }

    void unmanage(xcb_window_t w, bool destroyed)
    {
        Frame *f = frames.take(w);
        if (!f)
            return;
        wmlog("unmanage 0x%x (%s) title=\"%s\"", w, destroyed ? "destroyed" : "withdrawn", f->title.toUtf8().constData());
        eraseValue(clientOrder, w);
        eraseValue(stackOrder, w);
        eraseValue(mru, w);
        if (!destroyed) {
            uint32_t none = 0;
            xcb_change_window_attributes(C, w, XCB_CW_EVENT_MASK, &none);
            xcb_ungrab_button(C, XCB_BUTTON_INDEX_ANY, w, XCB_MOD_MASK_ANY);
            QPoint at = f->pos() + f->clientRect().topLeft();
            xcb_reparent_window(C, w, ROOT, int16_t(at.x()), int16_t(at.y()));
            xcb_change_save_set(C, XCB_SET_MODE_DELETE, w);
            // ICCCM 4.1.4 / EWMH: a withdrawn window loses the state the WM put on it.
            xcb_delete_property(C, w, A.WM_STATE);
            xcb_delete_property(C, w, A.NET_WM_STATE);
            xcb_delete_property(C, w, A.NET_WM_DESKTOP);
        }
        const bool wasActive = active == f;
        if (wasActive)
            active = nullptr;
        xcb_window_t parent = f->transientFor;
        f->hide();
        f->deleteLater();
        updateClientList();
        xcb_flush(C);
        if (wasActive)
            focusNext(parent);  // closing a dialog returns focus to its parent
    }

    // ---- configure requests ----
    void configureRequest(xcb_configure_request_event_t *e)
    {
        if (Frame *f = frames.value(e->window)) {
            const bool locked = f->fullscreen || f->maximized || f->snapped;
            wmlog("configure-request 0x%x mask=0x%x %dx%d+%d+%d%s", e->window, e->value_mask, e->width, e->height,
                  e->x, e->y, locked ? " (geometry ignored: fullscreen/maximized/snapped)" : "");
            if ((e->value_mask & XCB_CONFIG_WINDOW_STACK_MODE) && e->stack_mode == XCB_STACK_MODE_ABOVE && !f->iconic)
                restack(f);  // XRaiseWindow on a managed client raises its frame
            if (locked) {  // geometry is ours while in these states
                sendConfigureNotify(f);
                return;
            }
            if (!(e->value_mask & (XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
                                   XCB_CONFIG_WINDOW_HEIGHT))) {
                sendConfigureNotify(f);
                return;
            }
            moveResizeClient(f, e->value_mask, e->x, e->y, e->width, e->height);
            return;
        }
        // Unmanaged window: pass the request through untouched. Value order follows mask bit order.
        uint32_t v[7];
        int i = 0;
        uint16_t m = e->value_mask;
        if (m & XCB_CONFIG_WINDOW_X)            v[i++] = uint32_t(int32_t(e->x));
        if (m & XCB_CONFIG_WINDOW_Y)            v[i++] = uint32_t(int32_t(e->y));
        if (m & XCB_CONFIG_WINDOW_WIDTH)        v[i++] = e->width;
        if (m & XCB_CONFIG_WINDOW_HEIGHT)       v[i++] = e->height;
        if (m & XCB_CONFIG_WINDOW_BORDER_WIDTH) v[i++] = e->border_width;
        if (m & XCB_CONFIG_WINDOW_SIBLING)      v[i++] = e->sibling;
        if (m & XCB_CONFIG_WINDOW_STACK_MODE)   v[i++] = e->stack_mode;
        xcb_configure_window(C, e->window, m, v);
        xcb_flush(C);
    }

    // A client asked for a new position and/or size (ConfigureRequest or _NET_MOVERESIZE_WINDOW).
    // x,y are where the client wants itself, so the frame goes that far up-left of it.
    void moveResizeClient(Frame *f, uint32_t mask, int x, int y, int w, int h)
    {
        QRect cr = f->clientRect();
        QPoint off = cr.topLeft();
        QSize c = f->hints.constrain((mask & XCB_CONFIG_WINDOW_WIDTH) ? w : cr.width(),
                                     (mask & XCB_CONFIG_WINDOW_HEIGHT) ? h : cr.height());
        int nx = (mask & XCB_CONFIG_WINDOW_X) ? x - off.x() : f->x();
        int ny = (mask & XCB_CONFIG_WINDOW_Y) ? y - off.y() : f->y();
        QRect area = workArea(screenAt(QPoint(nx, ny) + QPoint(f->width() / 2, f->height() / 2)));
        QSize fs = fitTo(f->frameSizeFor(c.width(), c.height()), f->decorated() && f->shape == Frame::Porthole, area);
        f->setGeometry(nx, ny, fs.width(), fs.height());
        placeClient(f);
    }

    // ---- window states ----
    void setFullscreen(Frame *f, bool on)
    {
        if (on == f->fullscreen)
            return;
        QRect scr = frameScreen(f);
        wmlog("fullscreen 0x%x %s screen=%s", f->client, on ? "on" : "off", rectStr(scr));
        if (on) {
            f->fsRestore = f->geometry();
            f->fullscreen = true;
            f->setGeometry(scr);
        } else {
            f->fullscreen = false;
            f->setGeometry(f->maximized ? workArea(scr) : f->fsRestore);
        }
        f->applyMask();
        placeClient(f);
        if (!f->iconic)
            restack(f);
        updateNetState(f);
        f->update();
    }

    void setMaximized(Frame *f, bool on)
    {
        if (on == f->maximized)
            return;
        QRect wa = workArea(frameScreen(f));
        wmlog("maximize 0x%x %s area=%s", f->client, on ? "on" : "off", rectStr(wa));
        if (on) {
            f->maxRestore = f->snapped ? f->snapRestore : f->geometry();
            f->snapped = false;
            f->shape = Frame::Chamfer;  // a screen-filling porthole isn't useful
            f->maximized = true;
            if (!f->fullscreen)
                f->setGeometry(wa);
        } else {
            f->maximized = false;
            if (!f->fullscreen)
                f->setGeometry(f->maxRestore);
        }
        f->applyMask();
        placeClient(f);
        updateNetState(f);
        f->update();
    }

    // Tile to the left (side < 0) or right half of the work area.
    void snap(Frame *f, int side)
    {
        if (f->fullscreen || f->hints.fixed())
            return;
        if (f->maximized)
            setMaximized(f, false);
        QRect wa = workArea(frameScreen(f));
        if (!f->snapped)
            f->snapRestore = f->geometry();
        f->snapped = true;
        f->shape = Frame::Chamfer;
        int half = wa.width() / 2;
        QRect g = side < 0 ? QRect(wa.left(), wa.top(), half, wa.height())
                           : QRect(wa.left() + half, wa.top(), wa.width() - half, wa.height());
        wmlog("snap 0x%x %s -> %s", f->client, side < 0 ? "left" : "right", rectStr(g));
        f->setGeometry(g);
        f->applyMask();
        placeClient(f);
        f->update();
    }

    void unsnap(Frame *f)
    {
        if (!f->snapped)
            return;
        f->snapped = false;
        f->setGeometry(f->snapRestore);
        f->applyMask();
        placeClient(f);
        f->update();
    }

    void setAbove(Frame *f, bool on)
    {
        f->above = on;
        wmlog("above 0x%x %s", f->client, on ? "on" : "off");
        updateNetState(f);
        restack(active);
    }

    // Minimize: hide the frame, unmap the client (ICCCM IconicState). Its dialogs go with it.
    void iconify(Frame *f, bool refocus = true)
    {
        if (f->iconic)
            return;
        wmlog("minimize 0x%x \"%s\"", f->client, f->title.toUtf8().constData());
        f->iconic = true;
        f->active = false;
        f->hide();
        ++f->ignoreUnmaps;
        xcb_unmap_window(C, f->client);
        setWmState(f->client, ICONIC_STATE);
        updateNetState(f);
        for (Frame *t : transientsOf(f))
            iconify(t, false);
        if (refocus && (!active || active->iconic)) {
            active = nullptr;
            focusNext(XCB_NONE);
        }
        xcb_flush(C);
    }

    void deiconify(Frame *f)
    {
        if (!f->iconic)
            return;
        wmlog("restore 0x%x \"%s\"", f->client, f->title.toUtf8().constData());
        f->iconic = false;
        xcb_map_window(C, f->client);
        f->show();
        setWmState(f->client, NORMAL_STATE);
        updateNetState(f);
        for (Frame *t : transientsOf(f))
            deiconify(t);
        xcb_flush(C);
    }

    std::vector<Frame *> transientsOf(const Frame *f) const
    {
        std::vector<Frame *> out;
        for (xcb_window_t w : stackOrder)
            if (Frame *t = frames.value(w); t && t != f && t->transientFor == f->client)
                out.push_back(t);
        return out;
    }

    void updateNetState(Frame *f)
    {
        std::vector<uint32_t> st = f->extraStates;
        if (f->fullscreen)
            st.push_back(A.NET_WM_STATE_FULLSCREEN);
        if (f->maximized) {
            st.push_back(A.NET_WM_STATE_MAXIMIZED_VERT);
            st.push_back(A.NET_WM_STATE_MAXIMIZED_HORZ);
        }
        if (f->iconic)
            st.push_back(A.NET_WM_STATE_HIDDEN);
        if (f->above)
            st.push_back(A.NET_WM_STATE_ABOVE);
        if (f == active)
            st.push_back(A.NET_WM_STATE_FOCUSED);  // GTK draws its header bar active/backdrop from this
        setProp32(f->client, A.NET_WM_STATE, XCB_ATOM_ATOM, st);
        xcb_flush(C);
    }

    // Put the client where the frame's current style, state and size say it goes.
    void placeClient(Frame *f)
    {
        QRect cr = f->clientRect();
        uint32_t v[4] = {uint32_t(cr.x()), uint32_t(cr.y()),
                         uint32_t(std::max(1, cr.width())), uint32_t(std::max(1, cr.height()))};
        xcb_configure_window(C, f->client,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, v);
        // _NET_FRAME_EXTENTS: left, right, top, bottom
        setProp32(f->client, A.NET_FRAME_EXTENTS, XCB_ATOM_CARDINAL,
                  {uint32_t(cr.left()), uint32_t(f->width() - cr.right() - 1),
                   uint32_t(cr.top()), uint32_t(f->height() - cr.bottom() - 1)});
        sendConfigureNotify(f);
        xcb_flush(C);
    }

    // ICCCM 4.1.5: tell the client its root-relative position after a move.
    void sendConfigureNotify(Frame *f)
    {
        QRect cr = f->clientRect();
        xcb_configure_notify_event_t ce{};
        ce.response_type = XCB_CONFIGURE_NOTIFY;
        ce.event = ce.window = f->client;
        ce.x = int16_t(f->x() + cr.x());
        ce.y = int16_t(f->y() + cr.y());
        ce.width = uint16_t(cr.width());
        ce.height = uint16_t(cr.height());
        ce.above_sibling = XCB_NONE;
        xcb_send_event(C, 0, f->client, XCB_EVENT_MASK_STRUCTURE_NOTIFY, reinterpret_cast<const char *>(&ce));
        xcb_flush(C);
    }

    // ---- stacking ----
    void raiseOne(Frame *f)
    {
        f->raise();
        eraseValue(stackOrder, f->client);
        stackOrder.push_back(f->client);
    }

    // A window, then its dialogs above it (and theirs above them).
    void raiseTree(Frame *f, int depth = 0)
    {
        raiseOne(f);
        if (depth > 8)
            return;
        for (Frame *t : transientsOf(f))
            if (!t->iconic)
                raiseTree(t, depth + 1);
    }

    // Raise `top` with its family, then always-on-top windows, then panels. A focused
    // fullscreen window goes over all of them.
    void restack(Frame *top)
    {
        if (top) {
            Frame *root = top;
            for (int i = 0; i < 8; ++i) {  // raise the whole family the window belongs to
                Frame *p = frames.value(root->transientFor);
                if (!p || p == root)
                    break;
                root = p;
            }
            raiseTree(root);
            if (root != top)
                raiseTree(top);
        }
        const std::vector<xcb_window_t> order = stackOrder;
        for (xcb_window_t w : order)
            if (Frame *f = frames.value(w); f && f->above && !f->iconic)
                raiseTree(f);
        if (active && active->fullscreen && !active->iconic) {
            raiseTree(active);
        } else {
            uint32_t above = XCB_STACK_MODE_ABOVE;
            for (auto it = docks.cbegin(); it != docks.cend(); ++it)
                xcb_configure_window(C, it.key(), XCB_CONFIG_WINDOW_STACK_MODE, &above);
        }
        updateClientList();
        xcb_flush(C);
    }

    // ---- focus ----
    // record = false while Alt+Tab is cycling, so the most-recently-used order only changes on commit.
    void focus(Frame *f, bool record = true)
    {
        if (!f)
            return;
        if (f->iconic)
            deiconify(f);
        // A modal dialog keeps focus away from the window it belongs to.
        Frame *target = f;
        for (Frame *t : transientsOf(f))
            if (!t->iconic && contains(t->extraStates, A.NET_WM_STATE_MODAL))
                target = t;

        if (active && active != target) {
            Frame *old = active;
            old->active = false;
            old->update();
            active = target;
            updateNetState(old);
        }
        active = target;
        target->active = true;
        target->update();
        restack(target);
        if (record) {
            eraseValue(mru, target->client);
            mru.insert(mru.begin(), target->client);
        }

        wmlog("focus 0x%x \"%s\"%s", target->client, target->title.toUtf8().constData(),
              target != f ? " (modal dialog of the clicked window)" : "");
        if (target->acceptsInput)
            xcb_set_input_focus(C, XCB_INPUT_FOCUS_POINTER_ROOT, target->client, XCB_CURRENT_TIME);
        if (target->takeFocus) {
            xcb_client_message_event_t cm{};
            cm.response_type = XCB_CLIENT_MESSAGE;
            cm.format = 32;
            cm.window = target->client;
            cm.type = A.WM_PROTOCOLS;
            cm.data.data32[0] = A.WM_TAKE_FOCUS;
            cm.data.data32[1] = XCB_CURRENT_TIME;
            xcb_send_event(C, 0, target->client, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&cm));
        }
        setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {target->client});
        updateNetState(target);
        xcb_flush(C);
    }

    // Focus `prefer` if it is a visible managed window, else the most recently used visible one.
    void focusNext(xcb_window_t prefer)
    {
        Frame *n = frames.value(prefer);
        if (!n || n->iconic) {
            n = nullptr;
            for (xcb_window_t w : mru)
                if (Frame *c = frames.value(w); c && !c->iconic) {
                    n = c;
                    break;
                }
        }
        if (n) {
            focus(n);
            return;
        }
        if (active) {
            Frame *old = active;
            old->active = false;
            old->update();
            active = nullptr;
            updateNetState(old);
        }
        wmlog("focus none");
        xcb_set_input_focus(C, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_CURRENT_TIME);
        setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {XCB_NONE});
        xcb_flush(C);
    }

    // ---- close ----
    void close(Frame *f)
    {
        if (contains(readProp32(f->client, A.WM_PROTOCOLS, XCB_ATOM_ATOM, 32), A.WM_DELETE_WINDOW)) {
            wmlog("close 0x%x (WM_DELETE_WINDOW)", f->client);
            xcb_client_message_event_t cm{};
            cm.response_type = XCB_CLIENT_MESSAGE;
            cm.format = 32;
            cm.window = f->client;
            cm.type = A.WM_PROTOCOLS;
            cm.data.data32[0] = A.WM_DELETE_WINDOW;
            cm.data.data32[1] = XCB_CURRENT_TIME;
            xcb_send_event(C, 0, f->client, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&cm));
        } else {
            kill(f);
        }
        xcb_flush(C);
    }

    void kill(Frame *f)
    {
        wmlog("kill 0x%x", f->client);
        xcb_kill_client(C, f->client);
        xcb_flush(C);
    }

    // ---- menus ----
    static QString menuText(QString s)
    {
        if (s.size() > 60)
            s = s.left(57) + "...";
        return s.replace('&', "&&");  // '&' marks a mnemonic in QMenu
    }

    // Run fn on the frame for client w, if it still exists when the menu item fires.
    template <typename Fn> void addMenuItem(QMenu *m, const QString &text, xcb_window_t w, Fn fn, bool enabled = true)
    {
        QAction *a = m->addAction(text);
        a->setEnabled(enabled);
        QObject::connect(a, &QAction::triggered, [this, w, fn] {
            if (Frame *f = frames.value(w))
                fn(f);
        });
    }

    void showWindowMenu(Frame *f, QPoint at)
    {
        const xcb_window_t w = f->client;
        auto *m = new QMenu;
        m->setAttribute(Qt::WA_DeleteOnClose);
        addMenuItem(m, "Minimize", w, [this](Frame *c) { iconify(c); });
        addMenuItem(m, f->maximized ? "Restore" : "Maximize", w, [this](Frame *c) { setMaximized(c, !c->maximized); },
                    !f->fullscreen && !f->hints.fixed());
        addMenuItem(m, f->fullscreen ? "Leave fullscreen" : "Fullscreen", w,
                    [this](Frame *c) { setFullscreen(c, !c->fullscreen); });
        if (!f->bare)
            addMenuItem(m, f->shape == Frame::Chamfer ? "Porthole frame" : "HUD frame", w,
                        [](Frame *c) { c->toggleShape(); }, !f->maximized && !f->fullscreen && !f->snapped);
        addMenuItem(m, f->above ? "Always on top: on" : "Always on top: off", w,
                    [this](Frame *c) { setAbove(c, !c->above); });
        m->addSeparator();
        addMenuItem(m, "Screenshot of this window", w, [this](Frame *c) {
            const xcb_window_t cw = c->client;  // shoot once the menu has closed and the screen repainted
            QTimer::singleShot(MENU_CLOSE_MS, [this, cw] { if (Frame *x = frames.value(cw)) screenshot(x); });
        });
        m->addSeparator();
        addMenuItem(m, "Close", w, [this](Frame *c) { close(c); });
        addMenuItem(m, "Kill", w, [this](Frame *c) { kill(c); });
        wmlog("window menu 0x%x at %d,%d", w, at.x(), at.y());
        m->popup(at);
    }

    void showRootMenu(QPoint at)
    {
        auto *m = new QMenu;
        m->setAttribute(Qt::WA_DeleteOnClose);
        QObject::connect(m->addAction("Terminal"), &QAction::triggered, [this] { launchTerminal(); });
        bool first = true;
        for (xcb_window_t w : clientOrder) {
            Frame *f = frames.value(w);
            if (!f || frames.contains(f->transientFor))  // dialogs come with their parent
                continue;
            if (first)
                m->addSeparator();
            first = false;
            QString t = f->title.isEmpty() ? QString::fromUtf8(wmClass(w)) : f->title;
            addMenuItem(m, menuText(f->iconic ? "[" + t + "]" : t), w, [this](Frame *c) { focus(c); });
        }
        m->addSeparator();
        QObject::connect(m->addAction("Screenshot"), &QAction::triggered,
                         [this] { QTimer::singleShot(MENU_CLOSE_MS, [this] { screenshot(nullptr); }); });
        QObject::connect(m->addAction(QString("Screenshot in %1 s").arg(SHOT_DELAY_MS / 1000)), &QAction::triggered,
                         [this] { QTimer::singleShot(SHOT_DELAY_MS, [this] { screenshot(nullptr); }); });
        QObject::connect(m->addAction("Reload wallpaper"), &QAction::triggered, [] { applyWallpaper(); });
        m->addSeparator();
        QObject::connect(m->addAction("Exit qtwm"), &QAction::triggered, [] { QCoreApplication::quit(); });
        wmlog("root menu at %d,%d", at.x(), at.y());
        m->popup(at);
    }

    // ---- screenshots ----
    static constexpr int SHOT_DELAY_MS = 5000;  // Shift+Print: time to open a menu before the shot
    static constexpr int MENU_CLOSE_MS = 300;   // shots taken from a menu wait for it to close

    static QString shotDir()
    {
        QString d = qEnvironmentVariable("QTWM_SHOTS");
        return d.isEmpty() ? QDir::homePath() + "/qtwm-logs/shots" : d;
    }

    // Read part of the root window straight from the X server, so a shot shows exactly what's on
    // screen across every monitor, frames and all. Expects the usual 24/32-bit TrueColor root.
    static QImage grabRoot(QRect r)
    {
        auto *g = xcb_get_geometry_reply(C, xcb_get_geometry(C, ROOT), nullptr);
        if (!g)
            return {};
        r = r.intersected(QRect(0, 0, g->width, g->height));
        free(g);
        if (r.isEmpty())
            return {};
        xcb_generic_error_t *err = nullptr;
        auto *img = xcb_get_image_reply(C, xcb_get_image(C, XCB_IMAGE_FORMAT_Z_PIXMAP, ROOT, int16_t(r.x()), int16_t(r.y()),
                                                         uint16_t(r.width()), uint16_t(r.height()), ~0u), &err);
        if (!img) {
            wmlog("screenshot: GetImage failed (error %d)", err ? err->error_code : -1);
            free(err);
            return {};
        }
        const int len = xcb_get_image_data_length(img);
        const int stride = len / r.height();
        QImage out;
        if ((img->depth == 24 || img->depth == 32) && stride >= r.width() * 4 &&
            xcb_get_setup(C)->image_byte_order == XCB_IMAGE_ORDER_LSB_FIRST) {
            out = QImage(xcb_get_image_data(img), r.width(), r.height(), stride, QImage::Format_RGB32).copy();
        } else {
            wmlog("screenshot: unsupported root format (depth %d, %d bytes per row)", img->depth, stride);
        }
        free(img);
        return out;
    }

    // f = nullptr: the whole screen; otherwise that window, frame included.
    void screenshot(Frame *f)
    {
        QRect r = f ? f->geometry() : QRect(0, 0, 1 << 15, 1 << 15);
        QImage img = grabRoot(r);
        if (img.isNull()) {
            wmlog("screenshot: nothing captured");
            return;
        }
        QString name = "qtwm-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz");
        if (f) {
            QString cls = QString::fromUtf8(wmClass(f->client)).section('/', 0, 0);
            cls.replace(QRegularExpression("[^A-Za-z0-9._-]+"), "_");
            name += "-" + (cls.isEmpty() || cls == "-" ? QString("window") : cls);
        }
        const QString dir = shotDir();
        QDir().mkpath(dir);
        const QString path = dir + "/" + name + ".png";
        if (img.save(path, "PNG"))
            wmlog("screenshot: %s %dx%d -> %s", f ? "window" : "screen", img.width(), img.height(),
                  path.toUtf8().constData());
        else
            wmlog("screenshot: could not write %s", path.toUtf8().constData());
    }

    void launchTerminal()
    {
        QStringList argv = QProcess::splitCommand(qEnvironmentVariable("QTWM_TERMINAL"));
        if (argv.isEmpty()) {
            for (const char *c : {"x-terminal-emulator", "xterm"}) {
                if (!QStandardPaths::findExecutable(c).isEmpty()) {
                    argv = QStringList{c};
                    break;
                }
            }
        }
        if (argv.isEmpty()) {
            wmlog("launch: no terminal found (set QTWM_TERMINAL)");
            return;
        }
        launch(argv);
    }

    // ---- keyboard ----
    enum class Act { CycleNext, CyclePrev, Close, Terminal, Maximize, Down, SnapLeft, SnapRight, Fullscreen, Menu, Exit,
                     ShotScreen, ShotWindow, ShotDelayed };
    struct Binding { uint32_t sym; uint16_t mods; Act act; const char *name; };
    const std::vector<Binding> bindings = {
        {Key::Tab, MOD_ALT, Act::CycleNext, "Alt+Tab"},
        {Key::Tab, MOD_ALT | MOD_SHIFT, Act::CyclePrev, "Alt+Shift+Tab"},
        {Key::F4, MOD_ALT, Act::Close, "Alt+F4"},
        {Key::Space, MOD_ALT, Act::Menu, "Alt+Space"},
        {Key::Return, MOD_SUPER, Act::Terminal, "Super+Return"},
        {Key::Up, MOD_SUPER, Act::Maximize, "Super+Up"},
        {Key::Down, MOD_SUPER, Act::Down, "Super+Down"},
        {Key::Left, MOD_SUPER, Act::SnapLeft, "Super+Left"},
        {Key::Right, MOD_SUPER, Act::SnapRight, "Super+Right"},
        {Key::f, MOD_SUPER, Act::Fullscreen, "Super+F"},
        {Key::q, MOD_SUPER | MOD_SHIFT, Act::Exit, "Super+Shift+Q"},
        {Key::Print, 0, Act::ShotScreen, "Print"},
        {Key::Print, MOD_ALT, Act::ShotWindow, "Alt+Print"},
        {Key::Print, MOD_SHIFT, Act::ShotDelayed, "Shift+Print"},
    };
    std::vector<uint32_t> keymap;  // keysyms, keyPer per keycode starting at keyMin
    int keyMin = 0, keyPer = 0;

    void loadKeymap()
    {
        const xcb_setup_t *s = xcb_get_setup(C);
        keyMin = s->min_keycode;
        keyPer = 0;
        keymap.clear();
        int count = s->max_keycode - s->min_keycode + 1;
        auto *r = xcb_get_keyboard_mapping_reply(C, xcb_get_keyboard_mapping(C, s->min_keycode, uint8_t(count)), nullptr);
        if (!r)
            return;
        keyPer = r->keysyms_per_keycode;
        auto *syms = xcb_get_keyboard_mapping_keysyms(r);
        keymap.assign(syms, syms + xcb_get_keyboard_mapping_keysyms_length(r));
        free(r);
    }

    // The unshifted keysym of a keycode (first column), which is what the bindings name.
    uint32_t keysymOf(xcb_keycode_t kc) const
    {
        size_t i = size_t(int(kc) - keyMin) * size_t(keyPer);
        return (keyPer > 0 && int(kc) >= keyMin && i < keymap.size()) ? keymap[i] : 0;
    }

    std::vector<xcb_keycode_t> keycodesFor(uint32_t sym) const
    {
        std::vector<xcb_keycode_t> out;
        for (int pass = 0; pass < 2 && out.empty(); ++pass)  // first column first, then any column
            for (size_t i = 0; keyPer > 0 && i < keymap.size(); ++i)
                if (keymap[i] == sym && (pass == 1 || i % size_t(keyPer) == 0)) {
                    auto kc = xcb_keycode_t(keyMin + int(i / size_t(keyPer)));
                    if (std::find(out.begin(), out.end(), kc) == out.end())
                        out.push_back(kc);
                }
        return out;
    }

    void grabKeys()
    {
        xcb_ungrab_key(C, XCB_GRAB_ANY, ROOT, XCB_MOD_MASK_ANY);
        loadKeymap();
        // Grab each binding with every Caps Lock / Num Lock (Mod2) combination so they still work when on.
        static const uint16_t locks[] = {0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2};
        for (const Binding &b : bindings) {
            auto codes = keycodesFor(b.sym);
            if (codes.empty())
                wmlog("keys: %s has no key on this keyboard layout", b.name);
            bool failed = false;
            for (xcb_keycode_t kc : codes)
                for (uint16_t l : locks)
                    if (auto *err = xcb_request_check(C, xcb_grab_key_checked(C, 0, ROOT, uint16_t(b.mods | l), kc,
                                                                            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC))) {
                        failed = true;
                        free(err);
                    }
            if (failed)
                wmlog("keys: %s is already grabbed by another program", b.name);
        }
        wmlog("keys: %d bindings grabbed", int(bindings.size()));
        xcb_flush(C);
    }

    bool keyPress(xcb_key_press_event_t *e)
    {
        const uint32_t sym = keysymOf(e->detail);
        const uint16_t mods = e->state & MOD_RELEVANT;
        if (cycling) {  // keyboard is grabbed while Alt+Tab is held
            if (sym == Key::Tab)
                cycleStep((mods & MOD_SHIFT) ? -1 : 1);
            else if (sym == Key::Escape)
                cycleEnd(false);
            return true;
        }
        for (const Binding &b : bindings) {
            if (b.sym == sym && b.mods == mods) {
                wmlog("key %s", b.name);
                run(b.act);
                return true;
            }
        }
        return false;
    }

    bool keyRelease(xcb_key_release_event_t *e)
    {
        if (cycling) {
            const uint32_t sym = keysymOf(e->detail);
            if (sym == Key::AltL || sym == Key::AltR || sym == Key::MetaL || sym == Key::MetaR)
                cycleEnd(true);
        }
        return true;  // releases of our grabbed keys are ours
    }

    void run(Act act)
    {
        Frame *f = active;
        switch (act) {
        case Act::CycleNext: cycleStep(1); break;
        case Act::CyclePrev: cycleStep(-1); break;
        case Act::Terminal: launchTerminal(); break;
        case Act::Exit: QCoreApplication::quit(); break;
        case Act::ShotScreen: screenshot(nullptr); break;
        case Act::ShotWindow: screenshot(f); break;
        case Act::ShotDelayed:
            wmlog("screenshot: whole screen in %d s", SHOT_DELAY_MS / 1000);
            QTimer::singleShot(SHOT_DELAY_MS, [this] { screenshot(nullptr); });
            break;
        case Act::Close: if (f) close(f); break;
        case Act::Menu: if (f) showWindowMenu(f, f->pos() + QPoint(TL_CH + 4, TITLE)); break;
        case Act::Fullscreen: if (f) setFullscreen(f, !f->fullscreen); break;
        case Act::SnapLeft: if (f) snap(f, -1); break;
        case Act::SnapRight: if (f) snap(f, 1); break;
        case Act::Maximize:
            if (f && !f->fullscreen && !f->hints.fixed())
                setMaximized(f, !f->maximized);
            break;
        case Act::Down:  // step back one state: fullscreen -> maximized/snapped -> normal -> minimized
            if (!f)
                break;
            if (f->fullscreen)
                setFullscreen(f, false);
            else if (f->maximized)
                setMaximized(f, false);
            else if (f->snapped)
                unsnap(f);
            else
                iconify(f);
            break;
        }
    }

    // ---- Alt+Tab ----
    bool cycling = false;
    std::vector<xcb_window_t> cycleList;
    int cycleIdx = 0;
    xcb_window_t cycleTemp = XCB_NONE;    // a minimized window restored only for the preview
    xcb_window_t cycleOrigin = XCB_NONE;  // focus to return to on Escape

    void cycleStep(int dir)
    {
        const bool starting = !cycling;
        if (starting) {
            cycleList.clear();
            for (xcb_window_t w : mru)
                if (Frame *f = frames.value(w); f && !frames.contains(f->transientFor))
                    cycleList.push_back(w);
            if (cycleList.empty())
                return;
            const int n = int(cycleList.size());
            cycleOrigin = active ? active->client : XCB_NONE;
            Frame *top = active;
            if (top && frames.contains(top->transientFor))  // a focused dialog counts as its parent
                top = frames.value(top->transientFor);
            cycleIdx = (top && cycleList[0] == top->client) ? 0 : (dir > 0 ? -1 : n);
            // Grab the keyboard so we see more Tabs and the Alt release that ends the cycle.
            auto *g = xcb_grab_keyboard_reply(C, xcb_grab_keyboard(C, 0, ROOT, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC,
                                                                   XCB_GRAB_MODE_ASYNC), nullptr);
            const bool ok = g && g->status == XCB_GRAB_STATUS_SUCCESS;
            free(g);
            if (!ok)
                wmlog("alt-tab: keyboard grab failed, switching once");
            cycling = true;
            cycleTemp = XCB_NONE;
            if (!ok) {
                cycleAdvance(dir);
                cycleEnd(true);
                return;
            }
        }
        cycleAdvance(dir);
        if (starting) {  // Alt already released (a very quick tap)? Then commit right away.
            auto *q = xcb_query_pointer_reply(C, xcb_query_pointer(C, ROOT), nullptr);
            const bool altDown = q && (q->mask & MOD_ALT);
            free(q);
            if (!altDown)
                cycleEnd(true);
        }
    }

    void cycleAdvance(int dir)
    {
        if (Frame *t = frames.value(cycleTemp))  // put back a minimized window we only previewed
            iconify(t, false);
        cycleTemp = XCB_NONE;
        const int n = int(cycleList.size());
        for (int tries = 0; tries < n; ++tries) {
            cycleIdx = ((cycleIdx + dir) % n + n) % n;
            Frame *f = frames.value(cycleList[size_t(cycleIdx)]);
            if (!f)
                continue;
            if (f->iconic)
                cycleTemp = f->client;
            focus(f, false);
            return;
        }
    }

    void cycleEnd(bool commit)
    {
        if (!cycling)
            return;
        cycling = false;
        xcb_ungrab_keyboard(C, XCB_CURRENT_TIME);
        if (commit) {
            if (active) {
                eraseValue(mru, active->client);
                mru.insert(mru.begin(), active->client);
                wmlog("alt-tab: switched to 0x%x", active->client);
            }
        } else {
            if (Frame *t = frames.value(cycleTemp))
                iconify(t, false);
            if (Frame *o = frames.value(cycleOrigin))
                focus(o);
            else
                focusNext(XCB_NONE);
        }
        cycleTemp = XCB_NONE;
        xcb_flush(C);
    }
};

// ---- frame shape toggle ---------------------------------------------------
void Frame::toggleShape()
{
    if (!decorated() || maximized || snapped)
        return;
    QRect cr = clientRect();
    QPoint center = geometry().center();
    int cw = cr.width(), ch = cr.height();
    if (shape == Chamfer) {
        shape = Porthole;
        int s = (cw + ch) / 2;  // square client: average the old sides
        cw = ch = s;
    } else {
        shape = Chamfer;
    }
    QRect g(QPoint(0, 0), frameSizeFor(cw, ch));
    g.moveCenter(center);
    g.moveTopLeft(QPoint(std::max(0, g.left()), std::max(0, g.top())));  // keep it on screen
    setGeometry(g);
    applyMask();  // re-apply even if the size happened not to change
    wm->placeClient(this);
    update();
}

// ---- frame painting -------------------------------------------------------
void Frame::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QColor bg   = active ? QColor(0x14, 0x1b, 0x24) : QColor(0x17, 0x1b, 0x21);
    const QColor line = active ? QColor(0x22, 0xc4, 0xf0) : QColor(0x4a, 0x68, 0x7a);
    if (fullscreen) {
        p.fillRect(rect(), Qt::black);
    } else if (bare) {
        p.fillRect(rect(), bg);
        p.setPen(line);
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    } else if (shape == Chamfer) {
        paintChamfer(p, bg, line);
    } else {
        paintPorthole(p, bg, line);
    }
}

void Frame::paintChamfer(QPainter &p, const QColor &bg, const QColor &line)
{
    const int w = width() - 1, h = height() - 1;
    const QColor dim = active ? QColor(0x1d, 0x5a, 0x73) : QColor(0x2a, 0x36, 0x40);
    p.fillRect(rect(), bg);
    p.setRenderHint(QPainter::Antialiasing, false);

    // Inner dim line, broken into segments along the top and bottom.
    p.setPen(QPen(dim, 1));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(hudOutline(5));
    p.fillRect(QRect(int(w * 0.28), 0, int(w * 0.30), 12), bg);      // top gap (through the notch)
    p.fillRect(QRect(int(w * 0.16), h - 9, int(w * 0.24), 6), bg);   // bottom gap
    p.setPen(QPen(dim, 2));                                            // heavier top-left run
    p.drawLine(TL_CH + 6, 6, int(w * 0.25), 6);

    // Bright outer stroke, 2 px.
    p.setPen(QPen(line, 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    p.drawPolygon(hudOutline(1));

    // Thick accent along the top-left cut: down the left edge and along the top.
    p.setPen(QPen(line, 4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    p.drawPolyline(QPolygon() << QPoint(2, int(h * 0.45)) << QPoint(2, TL_CH + 1)
                              << QPoint(TL_CH + 1, 2) << QPoint(TL_CH + 34, 2));

    // Filled top-right block with a dark close X in it.
    p.setPen(Qt::NoPen);
    p.setBrush(line);
    p.drawPolygon(QPolygon() << QPoint(w - TR_CH - TR_BAND, 0) << QPoint(w - TR_CH, 0)
                             << QPoint(w, TR_CH) << QPoint(w, TR_CH + TR_BAND));
    p.setPen(QPen(bg, 2, Qt::SolidLine, Qt::FlatCap));
    const QPoint xc(w - 11, 13);
    p.drawLine(xc + QPoint(-4, -4), xc + QPoint(4, 4));
    p.drawLine(xc + QPoint(4, -4), xc + QPoint(-4, 4));

    // Detached accent triangle in the bottom-left corner.
    p.setPen(Qt::NoPen);
    p.setBrush(line);
    p.drawPolygon(QPolygon() << QPoint(0, h + 1) << QPoint(0, h - 4) << QPoint(5, h + 1));

    // Title.
    QFont f = font();
    f.setBold(true);
    f.setPointSize(9);
    p.setFont(f);
    p.setPen(line);
    int tx = TL_CH + 10, tw = (w - TR_CH - TR_BAND - 10) - tx;
    p.drawText(QRect(tx, 5, tw, TITLE - 6), Qt::AlignVCenter | Qt::AlignLeft,
               p.fontMetrics().elidedText(title, Qt::ElideRight, tw));
}

void Frame::paintPorthole(QPainter &p, const QColor &bg, const QColor &line)
{
    p.fillRect(rect(), bg);
    p.setRenderHint(QPainter::Antialiasing, true);  // inside the mask, so smoothing is safe
    const QPointF c(width() / 2.0, height() / 2.0);
    const double r = width() / 2.0;

    p.setPen(QPen(line, 1.2));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, r - 2, r - 2);  // double ring
    p.drawEllipse(c, r - 5, r - 5);

    // Rivets around the rim, skipping the four diagonals where the client's corners sit.
    p.setBrush(line);
    p.setPen(Qt::NoPen);
    const double half = clientRect().width() / 2.0;
    for (int i = 0; i < 24; ++i) {
        double rad = qDegreesToRadians(i * 15.0);
        double cs = std::cos(rad), sn = std::sin(rad);
        double edge = half / std::max(std::abs(cs), std::abs(sn));  // client edge along this ray
        double gap = (r - 6) - edge;
        if (gap < 10 || i == 6 || i == 18)  // near a client corner, or where the close button / title sit
            continue;
        double rr = edge + gap / 2.0;
        p.drawEllipse(QPointF(c.x() + rr * cs, c.y() + rr * sn), 1.8, 1.8);
    }

    // Title in the top band, close button in the bottom band.
    QRect cr = clientRect();
    p.setPen(line);
    p.setBrush(Qt::NoBrush);
    QFont f = font();
    f.setBold(true);
    f.setPointSize(9);
    p.setFont(f);
    int tw = cr.width() - 20;
    p.drawText(QRect(cr.left() + 10, 0, tw, cr.top()).adjusted(0, int(cr.top() * 0.35), 0, 0),
               Qt::AlignHCenter | Qt::AlignTop, p.fontMetrics().elidedText(title, Qt::ElideRight, tw));

    p.setRenderHint(QPainter::Antialiasing, false);
    QRect cb = closeRect();
    p.drawRect(cb.adjusted(0, 0, -1, -1));
    p.drawLine(cb.topLeft() + QPoint(3, 3), cb.bottomRight() - QPoint(4, 4));
    p.drawLine(QPoint(cb.right() - 4, cb.top() + 3), QPoint(cb.left() + 3, cb.bottom() - 4));
}

// ---- frame mouse ----------------------------------------------------------
void Frame::startDrag(int dir, QPoint globalStart)
{
    // The client released its own pointer grab before asking; only take over if a button is still down.
    auto *q = xcb_query_pointer_reply(C, xcb_query_pointer(C, ROOT), nullptr);
    bool down = q && (q->mask & (XCB_BUTTON_MASK_1 | XCB_BUTTON_MASK_2 | XCB_BUTTON_MASK_3));
    free(q);
    wmlog("moveresize 0x%x dir=%d at %d,%d button-down=%d", client, dir, globalStart.x(), globalStart.y(), int(down));
    if (!down)
        return;
    wm->focus(this);
    if (maximized)  // dragging a maximized window un-maximizes it
        wm->setMaximized(this, false);
    snapped = false;  // a dragged tile keeps its size but is a normal window again
    dragging = true;
    dragDir = dir;
    dragStart = globalStart;
    startGeom = geometry();
    grabMouse(QCursor(dir == Move ? Qt::SizeAllCursor : cursorFor(dir)));
    grabbed = QWidget::mouseGrabber() == this;
    if (!grabbed) {  // without the grab we'd never see the release; don't leave a drag half started
        wmlog("moveresize 0x%x: pointer grab failed", client);
        dragging = false;
    }
}

void Frame::mousePressEvent(QMouseEvent *e)
{
    wm->focus(this);
    QPoint lp = e->position().toPoint();
    if (e->button() == Qt::RightButton && decorated()) {
        wm->showWindowMenu(this, e->globalPosition().toPoint());
        return;
    }
    if (e->button() != Qt::LeftButton || fullscreen)
        return;
    if (closeRect().contains(lp)) {
        wm->close(this);
        return;
    }
    if (maximized)
        return;
    snapped = false;
    dragging = true;
    dragDir = hitTest(lp);
    dragStart = e->globalPosition().toPoint();
    startGeom = geometry();
}

void Frame::mouseMoveEvent(QMouseEvent *e)
{
    if (!dragging) {  // hover: show which edge would resize
        QPoint lp = e->position().toPoint();
        Qt::CursorShape c = (maximized || fullscreen || closeRect().contains(lp)) ? Qt::ArrowCursor : cursorFor(hitTest(lp));
        if (cursor().shape() != c)
            setCursor(c);
        return;
    }
    QPoint d = e->globalPosition().toPoint() - dragStart;
    if (dragDir == Move) {
        move(startGeom.topLeft() + d);
        wm->sendConfigureNotify(this);
        return;
    }
    if (decorated() && shape == Porthole) {
        int dd = std::max(MIN_D, startGeom.width() + 2 * d.x());  // grow about the center
        QRect g(0, 0, dd, dd);
        g.moveCenter(startGeom.center());
        setGeometry(g);
    } else {
        // Resize from the dragged edges, keeping the opposite edges fixed, honoring WM_NORMAL_HINTS
        // (minimum/maximum size and resize steps, e.g. xterm's character cells).
        QRect g = startGeom;
        const bool l = dragDir == TopLeft || dragDir == Left || dragDir == BottomLeft;
        const bool r = dragDir == TopRight || dragDir == Right || dragDir == BottomRight;
        const bool t = dragDir == TopLeft || dragDir == Top || dragDir == TopRight;
        const bool b = dragDir == BottomLeft || dragDir == Bottom || dragDir == BottomRight;
        const QSize deco = frameSizeFor(0, 0);
        int w = g.width() + (r ? d.x() : l ? -d.x() : 0);
        int h = g.height() + (b ? d.y() : t ? -d.y() : 0);
        QSize c = hints.constrain(std::max(MIN_W, w - deco.width()), std::max(MIN_H, h - deco.height()));
        QSize fs = c + deco;
        if (l)
            g.setLeft(g.right() - fs.width() + 1);
        else
            g.setWidth(fs.width());
        if (t)
            g.setTop(g.bottom() - fs.height() + 1);
        else
            g.setHeight(fs.height());
        if (g == geometry())
            return;
        setGeometry(g);
    }
    wm->placeClient(this);
}

void Frame::mouseReleaseEvent(QMouseEvent *)
{
    if (dragging)
        wm->sendConfigureNotify(this);
    dragging = false;
    if (grabbed) {
        releaseMouse();
        grabbed = false;
    }
}

void Frame::mouseDoubleClickEvent(QMouseEvent *e)
{
    dragging = false;
    if (e->button() == Qt::LeftButton && !closeRect().contains(e->position().toPoint()))
        toggleShape();
}

// ---- main -----------------------------------------------------------------
int main(int argc, char **argv)
{
    if (argc > 1 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v"))) {
        printf("qtwm %s\n", QTWM_VERSION);
        return 0;
    }
    if (const char *path = getenv("QTWM_LOG")) {
        gLog = fopen(path, "a");
        if (gLog)
            qInstallMessageHandler(qtMessageToLog);
    }
    gLaunchEnv = QProcessEnvironment::systemEnvironment();
    wmlog("launch environment: GTK_THEME=%s QT_QPA_PLATFORMTHEME=%s", qgetenv("GTK_THEME").constData(),
          qgetenv("QT_QPA_PLATFORMTHEME").constData());
    // qtwm draws its own frames and menus, so it doesn't load a platform theme (the GTK one would initialize
    // GTK inside qtwm for nothing). Apps still get the session's QT_QPA_PLATFORMTHEME from gLaunchEnv.
    qunsetenv("QT_QPA_PLATFORMTHEME");
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");  // keep Qt and X11 in the same pixel space

    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    // Menus in the frame palette. Fusion keeps them looking the same whatever Qt theme the session
    // sets for apps (qtwm-session points Qt at the GTK theme in dark mode).
    app.setStyle("Fusion");
    app.setStyleSheet("QMenu { background: #141b24; color: #22c4f0; border: 1px solid #22c4f0; padding: 3px; }"
                      "QMenu::item { padding: 4px 18px 4px 14px; }"
                      "QMenu::item:selected { background: #22c4f0; color: #141b24; }"
                      "QMenu::item:disabled { color: #4a687a; }"
                      "QMenu::separator { height: 1px; background: #1d5a73; margin: 3px 6px; }");

    auto *x11 = app.nativeInterface<QNativeInterface::QX11Application>();
    if (!x11) {
        fprintf(stderr, "qtwm: not running on the xcb platform\n");
        return 1;
    }
    C = x11->connection();
    ROOT = xcb_setup_roots_iterator(xcb_get_setup(C)).data->root;

    // Become the WM: add SubstructureRedirect to the mask Qt already holds on the root.
    auto *ra = xcb_get_window_attributes_reply(C, xcb_get_window_attributes(C, ROOT), nullptr);
    uint32_t mask = (ra ? ra->your_event_mask : 0) | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    free(ra);
    if (auto *err = xcb_request_check(C, xcb_change_window_attributes_checked(C, ROOT, XCB_CW_EVENT_MASK, &mask))) {
        fprintf(stderr, "qtwm: another window manager is already running\n");
        free(err);
        return 1;
    }
    // Desktop clicks (root menu). Only one client may select ButtonPress on a window, so this
    // is separate: failing it costs the root menu, not the WM.
    uint32_t withButtons = mask | XCB_EVENT_MASK_BUTTON_PRESS;
    bool rootButtons = true;
    if (auto *err = xcb_request_check(C, xcb_change_window_attributes_checked(C, ROOT, XCB_CW_EVENT_MASK, &withButtons))) {
        rootButtons = false;
        free(err);
    }

    internAll();
    {
        auto *scr = xcb_setup_roots_iterator(xcb_get_setup(C)).data;
        wmlog("---- qtwm " QTWM_VERSION " start pid=%d DISPLAY=%s root=0x%x %dx%d", int(getpid()), getenv("DISPLAY"), ROOT,
              scr->width_in_pixels, scr->height_in_pixels);
        for (QScreen *s : QGuiApplication::screens())
            wmlog("screen %s geometry=%s dpr=%.2f%s", s->name().toUtf8().constData(), rectStr(s->geometry()),
                  s->devicePixelRatio(), s == QGuiApplication::primaryScreen() ? " (primary)" : "");
        if (!rootButtons)
            wmlog("root: another program already takes desktop clicks; root menu disabled");
    }
    WM wm;
    wm.publishEwmh();
    applyWallpaper();
    // Repaint the wallpaper when monitors come, go or change size (debounced: RandR changes arrive in bursts).
    auto *wallTimer = new QTimer(&app);
    wallTimer->setSingleShot(true);
    wallTimer->setInterval(300);
    QObject::connect(wallTimer, &QTimer::timeout, [] { applyWallpaper(); });
    auto watchScreen = [wallTimer](QScreen *s) {
        QObject::connect(s, &QScreen::geometryChanged, wallTimer, qOverload<>(&QTimer::start));
    };
    for (QScreen *s : QGuiApplication::screens())
        watchScreen(s);
    QObject::connect(&app, &QGuiApplication::screenAdded, [=](QScreen *s) { watchScreen(s); wallTimer->start(); });
    QObject::connect(&app, &QGuiApplication::screenRemoved, wallTimer, qOverload<>(&QTimer::start));
    wm.grabKeys();
    app.installNativeEventFilter(&wm);

    // Adopt windows that were already mapped before we started.
    if (auto *tree = xcb_query_tree_reply(C, xcb_query_tree(C, ROOT), nullptr)) {
        xcb_window_t *kids = xcb_query_tree_children(tree);
        int n = xcb_query_tree_children_length(tree);
        for (int i = 0; i < n; ++i) {
            auto *a = xcb_get_window_attributes_reply(C, xcb_get_window_attributes(C, kids[i]), nullptr);
            bool adopt = a && !a->override_redirect && a->map_state == XCB_MAP_STATE_VIEWABLE;
            free(a);
            if (adopt)
                wm.manage(kids[i], true);
        }
        free(tree);
    }
    xcb_flush(C);

    return app.exec();
}
