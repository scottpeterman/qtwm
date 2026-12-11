// qtwm - minimal reparenting X11 window manager. https://github.com/scottpeterman/qtwm
// Raw XCB does the window-manager work (redirect, reparent, focus, ICCCM/EWMH);
// Qt widgets are the frames, so all decoration is QPainter + a shaped mask.
//
// Frame styles:
//   Chamfer  - HUD-style rectangular frame with a title bar (default)
//   Porthole - circular frame; client is the square inscribed in the circle
//   (double-click the frame to switch between those two)
//   Bare     - 1 px border only, for apps that draw their own title bar (CSD / Motif no-decor)
//   Fullscreen / maximized are states on top of any of these.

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
constexpr int GRIP    = 18;  // HUD frame: bottom-right resize grip length
constexpr int RIM     = 8;   // porthole: gap between client corners and the circle edge
constexpr int MIN_D   = 220; // porthole: minimum diameter
constexpr int MIN_W   = 120; // smallest client width/height a drag-resize will produce
constexpr int MIN_H   = 60;

// ---- xcb globals ----------------------------------------------------------
static xcb_connection_t *C = nullptr;
static xcb_window_t ROOT = 0;

static struct Atoms {
    xcb_atom_t WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, UTF8_STRING, MOTIF_WM_HINTS;
    xcb_atom_t NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_CLIENT_LIST, NET_ACTIVE_WINDOW;
    xcb_atom_t NET_CLOSE_WINDOW, NET_WM_MOVERESIZE, NET_WM_NAME, NET_FRAME_EXTENTS;
    xcb_atom_t NET_WM_STATE, NET_WM_STATE_FULLSCREEN, NET_WM_STATE_MAXIMIZED_VERT, NET_WM_STATE_MAXIMIZED_HORZ;
    xcb_atom_t NET_WM_WINDOW_TYPE, T_DESKTOP, T_DOCK, T_SPLASH, T_DIALOG, T_NOTIFICATION, T_TOOLTIP,
        T_MENU, T_POPUP_MENU, T_DROPDOWN_MENU, T_COMBO, T_DND, T_NORMAL, T_UTILITY;
} A;

static xcb_atom_t internAtom(const char *name)
{
    auto *r = xcb_intern_atom_reply(C, xcb_intern_atom(C, 0, strlen(name), name), nullptr);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static void internAll()
{
    A.WM_PROTOCOLS = internAtom("WM_PROTOCOLS");
    A.WM_DELETE_WINDOW = internAtom("WM_DELETE_WINDOW");
    A.WM_TAKE_FOCUS = internAtom("WM_TAKE_FOCUS");
    A.UTF8_STRING = internAtom("UTF8_STRING");
    A.MOTIF_WM_HINTS = internAtom("_MOTIF_WM_HINTS");
    A.NET_SUPPORTED = internAtom("_NET_SUPPORTED");
    A.NET_SUPPORTING_WM_CHECK = internAtom("_NET_SUPPORTING_WM_CHECK");
    A.NET_CLIENT_LIST = internAtom("_NET_CLIENT_LIST");
    A.NET_ACTIVE_WINDOW = internAtom("_NET_ACTIVE_WINDOW");
    A.NET_CLOSE_WINDOW = internAtom("_NET_CLOSE_WINDOW");
    A.NET_WM_MOVERESIZE = internAtom("_NET_WM_MOVERESIZE");
    A.NET_WM_NAME = internAtom("_NET_WM_NAME");
    A.NET_FRAME_EXTENTS = internAtom("_NET_FRAME_EXTENTS");
    A.NET_WM_STATE = internAtom("_NET_WM_STATE");
    A.NET_WM_STATE_FULLSCREEN = internAtom("_NET_WM_STATE_FULLSCREEN");
    A.NET_WM_STATE_MAXIMIZED_VERT = internAtom("_NET_WM_STATE_MAXIMIZED_VERT");
    A.NET_WM_STATE_MAXIMIZED_HORZ = internAtom("_NET_WM_STATE_MAXIMIZED_HORZ");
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

static QRect screenRect()
{
    return QGuiApplication::primaryScreen()->geometry();
}

// Shrink a frame size so the whole frame fits on the screen (the client shrinks with it).
// Porthole frames keep their square aspect.
static QSize fitToScreen(QSize fs, bool square)
{
    QRect sr = screenRect();
    if (square) {
        int d = std::min({fs.width(), sr.width(), sr.height()});
        return {d, d};
    }
    return {std::min(fs.width(), sr.width()), std::min(fs.height(), sr.height())};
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

class WM;

// ---- frame ----------------------------------------------------------------
class Frame : public QWidget
{
public:
    enum Shape { Chamfer, Porthole };
    // _NET_WM_MOVERESIZE directions; our own grip uses BottomRight.
    enum Dir { TopLeft = 0, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left, Move = 8 };

    Frame(WM *wm, xcb_window_t client, bool bare)
        : QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint | Qt::X11BypassWindowManagerHint | Qt::WindowDoesNotAcceptFocus),
          wm(wm), client(client), bare(bare)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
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
    void startDrag(int dir, QPoint globalStart);  // used by _NET_WM_MOVERESIZE

    WM *wm;
    xcb_window_t client;
    xcb_window_t transientFor = XCB_NONE;
    QString title;
    bool active = false;
    bool bare = false;
    bool fullscreen = false;
    bool maximized = false;
    bool acceptsInput = true;  // WM_HINTS input field
    bool takeFocus = false;    // WM_TAKE_FOCUS in WM_PROTOCOLS
    QRect fsRestore, maxRestore;
    Shape shape = Chamfer;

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

    bool inGrip(QPoint p) const
    {
        if (!decorated())
            return false;
        if (shape == Chamfer)
            return (p.x() >= width() - GRIP && p.y() >= height() - BORDER) ||
                   (p.y() >= height() - GRIP && p.x() >= width() - BORDER);
        return p.x() > clientRect().right();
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
    Frame *active = nullptr;
    xcb_window_t checkWindow = XCB_NONE;

    void publishEwmh()
    {
        // _NET_SUPPORTING_WM_CHECK: a child of root that names us; apps use it to detect an EWMH WM.
        checkWindow = xcb_generate_id(C);
        xcb_create_window(C, XCB_COPY_FROM_PARENT, checkWindow, ROOT, -10, -10, 1, 1, 0,
                          XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        setProp32(ROOT, A.NET_SUPPORTING_WM_CHECK, XCB_ATOM_WINDOW, {checkWindow});
        setProp32(checkWindow, A.NET_SUPPORTING_WM_CHECK, XCB_ATOM_WINDOW, {checkWindow});
        xcb_change_property(C, XCB_PROP_MODE_REPLACE, checkWindow, A.NET_WM_NAME, A.UTF8_STRING, 8, 4, "qtwm");

        setProp32(ROOT, A.NET_SUPPORTED, XCB_ATOM_ATOM,
                  {A.NET_SUPPORTED, A.NET_SUPPORTING_WM_CHECK, A.NET_CLIENT_LIST, A.NET_ACTIVE_WINDOW,
                   A.NET_CLOSE_WINDOW, A.NET_WM_MOVERESIZE, A.NET_WM_NAME, A.NET_FRAME_EXTENTS,
                   A.NET_WM_STATE, A.NET_WM_STATE_FULLSCREEN, A.NET_WM_STATE_MAXIMIZED_VERT,
                   A.NET_WM_STATE_MAXIMIZED_HORZ, A.NET_WM_WINDOW_TYPE, A.T_DESKTOP, A.T_DOCK, A.T_SPLASH,
                   A.T_DIALOG, A.T_NOTIFICATION, A.T_TOOLTIP, A.T_MENU, A.T_POPUP_MENU, A.T_DROPDOWN_MENU,
                   A.T_COMBO, A.T_DND, A.T_NORMAL, A.T_UTILITY});
        setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {XCB_NONE});
        updateClientList();
        xcb_flush(C);
    }

    void updateClientList()
    {
        std::vector<uint32_t> ids;
        for (auto it = frames.cbegin(); it != frames.cend(); ++it)
            ids.push_back(it.key());
        setProp32(ROOT, A.NET_CLIENT_LIST, XCB_ATOM_WINDOW, ids);
    }

    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override
    {
        if (type != "xcb_generic_event_t")
            return false;
        auto *ev = static_cast<xcb_generic_event_t *>(message);
        switch (ev->response_type & ~0x80) {
        case XCB_MAP_REQUEST:
            manage(reinterpret_cast<xcb_map_request_event_t *>(ev)->window);
            return true;
        case XCB_CONFIGURE_REQUEST:
            configureRequest(reinterpret_cast<xcb_configure_request_event_t *>(ev));
            return true;
        case XCB_UNMAP_NOTIFY: {
            auto *e = reinterpret_cast<xcb_unmap_notify_event_t *>(ev);
            if (e->event == e->window && frames.contains(e->window)) {
                unmanage(e->window, false);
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
            return false;
        }
        case XCB_PROPERTY_NOTIFY:
            return propertyNotify(reinterpret_cast<xcb_property_notify_event_t *>(ev));
        case XCB_CLIENT_MESSAGE:
            return clientMessage(reinterpret_cast<xcb_client_message_event_t *>(ev));
        case XCB_BUTTON_PRESS: {
            // Passive grab on a client: click-to-focus, then replay the click to the client.
            auto *e = reinterpret_cast<xcb_button_press_event_t *>(ev);
            if (Frame *f = frames.value(e->event)) {
                focus(f);
                xcb_allow_events(C, XCB_ALLOW_REPLAY_POINTER, e->time);
                xcb_flush(C);
                return true;
            }
            return false;
        }
        default:
            return false;
        }
    }

    bool propertyNotify(xcb_property_notify_event_t *e)
    {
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
                if (!f->fullscreen && !f->maximized)
                    f->setGeometry(QRect(at - off, fs));
                f->applyMask();
                placeClient(f);
                f->update();
            }
        } else if (e->atom == XCB_ATOM_WM_HINTS || e->atom == A.WM_PROTOCOLS) {
            readFocusHints(f);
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
                  f ? "" : " (unmanaged window, ignored)");
        if (gLog && f && e->type == A.NET_WM_STATE)
            wmlog("  state action=%u %s %s", e->data.data32[0], atomName(e->data.data32[1]).constData(),
                  atomName(e->data.data32[2]).constData());
        if (!f)
            return false;
        const uint32_t *d = e->data.data32;
        if (e->type == A.NET_WM_STATE) {
            // data: action (0 remove, 1 add, 2 toggle), prop1, prop2
            auto apply = [&](bool cur) { return d[0] == 2 ? !cur : d[0] == 1; };
            bool wantMaxV = d[1] == A.NET_WM_STATE_MAXIMIZED_VERT || d[2] == A.NET_WM_STATE_MAXIMIZED_VERT;
            bool wantMaxH = d[1] == A.NET_WM_STATE_MAXIMIZED_HORZ || d[2] == A.NET_WM_STATE_MAXIMIZED_HORZ;
            if (d[1] == A.NET_WM_STATE_FULLSCREEN || d[2] == A.NET_WM_STATE_FULLSCREEN)
                setFullscreen(f, apply(f->fullscreen));
            if (wantMaxV || wantMaxH)  // qtwm maximizes both ways or not at all
                setMaximized(f, apply(f->maximized));
            return true;
        }
        if (e->type == A.NET_ACTIVE_WINDOW) {
            focus(f);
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
        return false;
    }

    void readFocusHints(Frame *f)
    {
        // WM_HINTS: {flags, input, ...}; flags bit 0 = input field valid.
        auto h = readProp32(f->client, XCB_ATOM_WM_HINTS, XCB_ATOM_WM_HINTS, 9);
        f->acceptsInput = !(h.size() >= 2 && (h[0] & 1) && h[1] == 0);
        f->takeFocus = contains(readProp32(f->client, A.WM_PROTOCOLS, XCB_ATOM_ATOM, 32), A.WM_TAKE_FOCUS);
    }

    // adopting = window was already mapped at startup (e.g. after a WM restart): its current
    // position is the client's, so shift back to put the frame where the old frame was.
    void manage(xcb_window_t w, bool adopting = false)
    {
        auto *a = xcb_get_window_attributes_reply(C, xcb_get_window_attributes(C, w), nullptr);
        if (!a)
            return;
        bool skip = a->override_redirect;
        free(a);
        if (skip || frames.contains(w) || QWidget::find(WId(w)) || w == checkWindow) {
            wmlog("map 0x%x passthrough (override=%d managed=%d own=%d)", w, int(skip), int(frames.contains(w)),
                  int(QWidget::find(WId(w)) != nullptr || w == checkWindow));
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
        QSize want = f->frameSizeFor(cw, ch);
        f->resize(fitToScreen(want, false));
        if (f->size() != want)
            wmlog("  fit 0x%x: frame %dx%d does not fit screen, shrunk to %dx%d", w, want.width(), want.height(),
                  f->width(), f->height());
        QPoint off = f->clientRect().topLeft();

        QRect sr = screenRect();
        Frame *parent = frames.value(f->transientFor);
        QPoint pos;
        if (adopting) {
            pos = QPoint(x, y) - off;
        } else if (parent) {  // dialogs open centered over the window they belong to
            QRect r(QPoint(0, 0), f->size());
            r.moveCenter(parent->geometry().center());
            pos = r.topLeft();
        } else if (contains(types, A.T_DIALOG) && x <= 0 && y <= 0) {
            QRect r(QPoint(0, 0), f->size());
            r.moveCenter(sr.center());
            pos = r.topLeft();
        } else if (x <= 0 && y <= 0) {  // client didn't ask for a position: cascade
            static int n = 0;
            pos = QPoint(40 + (n % 10) * 30, 40 + (n % 10) * 30);
            ++n;
        } else {
            pos = QPoint(x, y);
        }
        pos.setX(std::clamp(pos.x(), sr.left(), std::max(sr.left(), sr.right() - f->width())));
        pos.setY(std::clamp(pos.y(), sr.top(), std::max(sr.top(), sr.bottom() - f->height())));
        f->move(pos);
        wmlog("manage 0x%x class=%s title=\"%s\" req=%s bare=%d transient=0x%x%s types=%s focus(input=%d take=%d) -> frame %s client-offset %d,%d%s",
              w, wmClass(w).constData(), f->title.toUtf8().constData(), rectStr(QRect(x, y, cw, ch)), int(f->bare),
              f->transientFor, parent ? "" : (f->transientFor ? "(parent not managed)" : ""), atomList(types).constData(),
              int(f->acceptsInput), int(f->takeFocus), rectStr(f->geometry()), off.x(), off.y(),
              adopting ? " [adopted]" : "");
        if (!sr.intersects(f->geometry()))
            wmlog("  WARNING frame %s is outside screen %s", rectStr(f->geometry()), rectStr(sr));
        auto fid = xcb_window_t(f->winId());

        uint32_t noBorder = 0;
        xcb_configure_window(C, w, XCB_CONFIG_WINDOW_BORDER_WIDTH, &noBorder);
        xcb_change_save_set(C, XCB_SET_MODE_INSERT, w);  // client survives if we crash
        xcb_reparent_window(C, w, fid, int16_t(off.x()), int16_t(off.y()));
        // Select after reparenting so the reparent's own UnmapNotify (for already-mapped
        // windows at startup) is never delivered to us.
        uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(C, w, XCB_CW_EVENT_MASK, &mask);
        xcb_grab_button(C, 0, w, XCB_EVENT_MASK_BUTTON_PRESS, XCB_GRAB_MODE_SYNC, XCB_GRAB_MODE_ASYNC,
                        XCB_NONE, XCB_NONE, XCB_BUTTON_INDEX_ANY, XCB_MOD_MASK_ANY);

        frames.insert(w, f);
        updateClientList();
        f->show();
        xcb_map_window(C, w);

        // Honor states the client asked for before mapping (games, mpv --fs, restored browsers).
        auto st = readProp32(w, A.NET_WM_STATE, XCB_ATOM_ATOM, 16);
        if (contains(st, A.NET_WM_STATE_MAXIMIZED_VERT) || contains(st, A.NET_WM_STATE_MAXIMIZED_HORZ))
            setMaximized(f, true);
        if (contains(st, A.NET_WM_STATE_FULLSCREEN))
            setFullscreen(f, true);

        placeClient(f);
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
            r.moveCenter(screenRect().center());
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
        wmlog("unmanage 0x%x (%s) title=\"%s\"", w, destroyed ? "destroyed" : "unmapped", f->title.toUtf8().constData());
        if (!destroyed) {
            uint32_t none = 0;
            xcb_change_window_attributes(C, w, XCB_CW_EVENT_MASK, &none);
            xcb_ungrab_button(C, XCB_BUTTON_INDEX_ANY, w, XCB_MOD_MASK_ANY);
            QPoint at = f->pos() + f->clientRect().topLeft();
            xcb_reparent_window(C, w, ROOT, int16_t(at.x()), int16_t(at.y()));
            xcb_change_save_set(C, XCB_SET_MODE_DELETE, w);
        }
        if (active == f) {
            active = nullptr;
            setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {XCB_NONE});
        }
        xcb_window_t parent = f->transientFor;
        f->hide();
        f->deleteLater();
        updateClientList();
        xcb_flush(C);
        if (!active && !frames.isEmpty()) {
            Frame *next = frames.value(parent);  // closing a dialog returns focus to its parent
            focus(next ? next : frames.begin().value());
        }
    }

    void configureRequest(xcb_configure_request_event_t *e)
    {
        if (Frame *f = frames.value(e->window)) {
            wmlog("configure-request 0x%x mask=0x%x %dx%d+%d+%d%s", e->window, e->value_mask, e->width, e->height,
                  e->x, e->y, (f->fullscreen || f->maximized) ? " (ignored: fullscreen/maximized)" : "");
            if (f->fullscreen || f->maximized) {  // geometry is ours while in these states
                sendConfigureNotify(f);
                return;
            }
            QRect cr = f->clientRect();
            QPoint off = cr.topLeft();
            int cw = (e->value_mask & XCB_CONFIG_WINDOW_WIDTH) ? e->width : cr.width();
            int ch = (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT) ? e->height : cr.height();
            QSize fs = fitToScreen(f->frameSizeFor(cw, ch), f->decorated() && f->shape == Frame::Porthole);
            int nx = (e->value_mask & XCB_CONFIG_WINDOW_X) ? e->x - off.x() : f->x();
            int ny = (e->value_mask & XCB_CONFIG_WINDOW_Y) ? e->y - off.y() : f->y();
            f->setGeometry(nx, ny, fs.width(), fs.height());
            placeClient(f);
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

    void setFullscreen(Frame *f, bool on)
    {
        if (on == f->fullscreen)
            return;
        wmlog("fullscreen 0x%x %s screen=%s", f->client, on ? "on" : "off", rectStr(screenRect()));
        if (on) {
            f->fsRestore = f->geometry();
            f->fullscreen = true;
            f->setGeometry(screenRect());
        } else {
            f->fullscreen = false;
            f->setGeometry(f->maximized ? screenRect() : f->fsRestore);
        }
        f->applyMask();
        placeClient(f);
        f->raise();
        updateNetState(f);
        f->update();
    }

    void setMaximized(Frame *f, bool on)
    {
        if (on == f->maximized)
            return;
        wmlog("maximize 0x%x %s screen=%s", f->client, on ? "on" : "off", rectStr(screenRect()));
        if (on) {
            f->maxRestore = f->geometry();
            f->shape = Frame::Chamfer;  // a screen-filling porthole isn't useful
            f->maximized = true;
            if (!f->fullscreen)
                f->setGeometry(screenRect());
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

    void updateNetState(Frame *f)
    {
        std::vector<uint32_t> st;
        if (f->fullscreen)
            st.push_back(A.NET_WM_STATE_FULLSCREEN);
        if (f->maximized) {
            st.push_back(A.NET_WM_STATE_MAXIMIZED_VERT);
            st.push_back(A.NET_WM_STATE_MAXIMIZED_HORZ);
        }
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

    void focus(Frame *f)
    {
        if (active && active != f) {
            active->active = false;
            active->update();
        }
        active = f;
        f->active = true;
        f->update();
        f->raise();
        // Keep a window's dialogs above it.
        for (Frame *t : std::as_const(frames))
            if (t->transientFor == f->client)
                t->raise();

        wmlog("focus 0x%x \"%s\"", f->client, f->title.toUtf8().constData());
        if (f->acceptsInput)
            xcb_set_input_focus(C, XCB_INPUT_FOCUS_POINTER_ROOT, f->client, XCB_CURRENT_TIME);
        if (f->takeFocus) {
            xcb_client_message_event_t cm{};
            cm.response_type = XCB_CLIENT_MESSAGE;
            cm.format = 32;
            cm.window = f->client;
            cm.type = A.WM_PROTOCOLS;
            cm.data.data32[0] = A.WM_TAKE_FOCUS;
            cm.data.data32[1] = XCB_CURRENT_TIME;
            xcb_send_event(C, 0, f->client, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&cm));
        }
        setProp32(ROOT, A.NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, {f->client});
        xcb_flush(C);
    }

    void close(Frame *f)
    {
        if (contains(readProp32(f->client, A.WM_PROTOCOLS, XCB_ATOM_ATOM, 32), A.WM_DELETE_WINDOW)) {
            xcb_client_message_event_t cm{};
            cm.response_type = XCB_CLIENT_MESSAGE;
            cm.format = 32;
            cm.window = f->client;
            cm.type = A.WM_PROTOCOLS;
            cm.data.data32[0] = A.WM_DELETE_WINDOW;
            cm.data.data32[1] = XCB_CURRENT_TIME;
            xcb_send_event(C, 0, f->client, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char *>(&cm));
        } else {
            xcb_kill_client(C, f->client);
        }
        xcb_flush(C);
    }
};

// ---- frame shape toggle ---------------------------------------------------
void Frame::toggleShape()
{
    if (!decorated() || maximized)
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
    dragging = true;
    dragDir = dir;
    dragStart = globalStart;
    startGeom = geometry();
    grabMouse();
    grabbed = true;
}

void Frame::mousePressEvent(QMouseEvent *e)
{
    wm->focus(this);
    if (e->button() != Qt::LeftButton || fullscreen)
        return;
    QPoint lp = e->position().toPoint();
    if (closeRect().contains(lp)) {
        wm->close(this);
        return;
    }
    if (maximized)
        return;
    dragging = true;
    dragDir = inGrip(lp) ? BottomRight : Move;
    dragStart = e->globalPosition().toPoint();
    startGeom = geometry();
}

void Frame::mouseMoveEvent(QMouseEvent *e)
{
    if (!dragging)
        return;
    QPoint d = e->globalPosition().toPoint() - dragStart;
    if (dragDir == Move) {
        move(startGeom.topLeft() + d);
        return;
    }
    if (decorated() && shape == Porthole) {
        int dd = std::max(MIN_D, startGeom.width() + 2 * d.x());  // grow about the center
        QRect g(0, 0, dd, dd);
        g.moveCenter(startGeom.center());
        setGeometry(g);
    } else {
        QRect g = startGeom;
        QSize minFrame = frameSizeFor(MIN_W, MIN_H);
        if (dragDir == TopLeft || dragDir == Left || dragDir == BottomLeft)
            g.setLeft(std::min(g.left() + d.x(), g.right() - minFrame.width()));
        if (dragDir == TopRight || dragDir == Right || dragDir == BottomRight)
            g.setRight(std::max(g.right() + d.x(), g.left() + minFrame.width()));
        if (dragDir == TopLeft || dragDir == Top || dragDir == TopRight)
            g.setTop(std::min(g.top() + d.y(), g.bottom() - minFrame.height()));
        if (dragDir == BottomLeft || dragDir == Bottom || dragDir == BottomRight)
            g.setBottom(std::max(g.bottom() + d.y(), g.top() + minFrame.height()));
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
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");  // keep Qt and X11 in the same pixel space

    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);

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

    internAll();
    {
        auto *scr = xcb_setup_roots_iterator(xcb_get_setup(C)).data;
        wmlog("---- qtwm " QTWM_VERSION " start pid=%d DISPLAY=%s root=0x%x %dx%d", int(getpid()), getenv("DISPLAY"), ROOT,
              scr->width_in_pixels, scr->height_in_pixels);
        for (QScreen *s : QGuiApplication::screens())
            wmlog("screen %s geometry=%s dpr=%.2f%s", s->name().toUtf8().constData(), rectStr(s->geometry()),
                  s->devicePixelRatio(), s == QGuiApplication::primaryScreen() ? " (primary)" : "");
    }
    WM wm;
    wm.publishEwmh();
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
