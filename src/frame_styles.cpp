// qtwm frame styles and palettes. See frame_styles.h.
#include "frame_styles.h"

#include <QFontMetrics>
#include <QLineF>
#include <QPolygon>
#include <QPolygonF>
#include <QtMath>

#include <algorithm>
#include <cmath>

// ---- shared -----------------------------------------------------------------
QMargins FrameStyle::extents() const
{
    const QSize c(400, 300);
    QSize fs = frameSizeFor(c);
    QRect cr = clientRect(fs);
    return {cr.left(), cr.top(), fs.width() - cr.right() - 1, fs.height() - cr.bottom() - 1};
}

FrameButton FrameStyle::buttonAt(QSize frame, QPoint p) const
{
    for (const ButtonRect &b : buttons(frame))
        if (b.rect.contains(p))
            return b.kind;
    return FrameButton::None;
}

static QFont titleFont(const QFont &base)
{
    QFont f = base;
    f.setBold(true);
    f.setPointSize(9);
    return f;
}

// Resize zones for rectangular frames: the side and bottom bands, with longer zones near the bottom
// corners. The title bar moves the window; the top edge doesn't resize.
static int edgeHitTest(QSize s, QPoint p, int left, int top, int right, int bottom, int grip)
{
    const int w = s.width(), h = s.height();
    const bool l = p.x() < left, r = p.x() >= w - right, b = p.y() >= h - bottom;
    if ((b && p.x() >= w - grip) || (r && p.y() >= h - grip))
        return FrameDirs::BottomRight;
    if ((b && p.x() < grip) || (l && p.y() >= h - grip))
        return FrameDirs::BottomLeft;
    if (b)
        return FrameDirs::Bottom;
    if (r && p.y() >= top)
        return FrameDirs::Right;
    if (l && p.y() >= top)
        return FrameDirs::Left;
    return FrameDirs::Move;
}

// The polygon moved d px inward along each edge, corners mitered. For clockwise polygons (screen
// coordinates); good while d is small next to the shortest edge.
static QPolygon insetPolygon(const QPolygon &poly, double d)
{
    const int n = poly.size();
    auto shifted = [d](QPointF a, QPointF b) {
        QPointF v = b - a;
        double len = std::hypot(v.x(), v.y());
        QPointF off(-v.y() / len * d, v.x() / len * d);
        return QLineF(a + off, b + off);
    };
    QPolygon out;
    for (int i = 0; i < n; ++i) {
        QLineF in = shifted(poly[(i + n - 1) % n], poly[i]);
        QLineF next = shifted(poly[i], poly[(i + 1) % n]);
        QPointF x;
        if (in.intersects(next, &x) == QLineF::NoIntersection)
            x = in.p2();
        out << x.toPoint();
    }
    return out;
}

// A button's symbol, centered in r: minimize is a down triangle, maximize a window square (two
// overlapping squares when the window is already maximized), close an X.
static void drawGlyph(QPainter &p, FrameButton kind, const QRect &r, const QColor &c, bool maximized, int size = 4)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    const QPoint m(r.left() + r.width() / 2, r.top() + r.height() / 2);
    const int k = size;
    switch (kind) {
    case FrameButton::Close:
        p.setPen(QPen(c, 2, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(m + QPoint(-k, -k), m + QPoint(k, k));
        p.drawLine(m + QPoint(k, -k), m + QPoint(-k, k));
        break;
    case FrameButton::Minimize:
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPolygon(QPolygonF() << QPointF(m.x() - k - 0.5, m.y() - k * 0.6) << QPointF(m.x() + k + 0.5, m.y() - k * 0.6)
                                  << QPointF(m.x(), m.y() + k * 0.8));
        break;
    case FrameButton::Maximize:
        p.setBrush(Qt::NoBrush);
        if (maximized) {
            p.setPen(QPen(c, 1));
            p.drawRect(m.x() - k + 2, m.y() - k, 2 * k - 2, 2 * k - 2);        // back window
            p.fillRect(m.x() - k, m.y() - k + 2, 2 * k - 1, 2 * k - 1, p.background());
            p.setPen(QPen(c, 1));
            p.drawRect(m.x() - k, m.y() - k + 2, 2 * k - 2, 2 * k - 2);        // front window
            p.fillRect(m.x() - k, m.y() - k + 2, 2 * k - 1, 2, c);            // its title bar
        } else {
            p.setPen(QPen(c, 1));
            p.drawRect(m.x() - k, m.y() - k, 2 * k, 2 * k);
            p.fillRect(m.x() - k, m.y() - k, 2 * k + 1, 2, c);                // title bar
        }
        break;
    case FrameButton::None:
        break;
    }
    p.restore();
}

// Glyph drawn on a filled accent block (in the fill color); hovered: a fill-colored square behind
// it and the glyph in the line color.
static void drawOnBlock(QPainter &p, const ButtonRect &b, const FrameLook &look, int glyph = 4)
{
    QColor fg = look.c.bg;
    if (b.kind == FrameButton::Maximize && !look.canMaximize)
        fg = look.c.dim;
    QPainter::RenderHints hints = p.renderHints();
    if (b.kind == look.hover) {
        p.fillRect(b.rect, look.c.bg);
        fg = look.c.line;
    }
    p.setBackground(b.kind == look.hover ? look.c.bg : look.c.line);
    drawGlyph(p, b.kind, b.rect, fg, look.maximized, glyph);
    p.setRenderHints(hints);
}

// Outlined square button; hovered: filled with the line color, glyph in the fill color.
static void drawBoxed(QPainter &p, const ButtonRect &b, const FrameLook &look)
{
    const bool hov = b.kind == look.hover;
    const bool off = b.kind == FrameButton::Maximize && !look.canMaximize;
    const QColor line = off ? look.c.dim : look.c.line;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    if (hov)
        p.fillRect(b.rect, line);
    p.setPen(QPen(line, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(b.rect.adjusted(0, 0, -1, -1));
    p.setBackground(hov ? line : look.c.bg);
    drawGlyph(p, b.kind, b.rect.adjusted(0, 0, -1, -1), hov ? look.c.bg : line, look.maximized, 4);
    p.restore();
}

// Round button; hovered: filled.
static void drawRound(QPainter &p, const ButtonRect &b, const FrameLook &look)
{
    const bool hov = b.kind == look.hover;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(look.c.line, 1.2));
    p.setBrush(hov ? look.c.line : look.c.bg);
    p.drawEllipse(QRectF(b.rect).adjusted(0.5, 0.5, -0.5, -0.5));
    p.setBackground(hov ? look.c.line : look.c.bg);
    drawGlyph(p, b.kind, b.rect.adjusted(0, 0, -1, -1), hov ? look.c.bg : look.c.line, look.maximized, 3);
    p.restore();
}

static void drawTitle(QPainter &p, const FrameLook &look, const QRect &r, Qt::Alignment align)
{
    p.setFont(titleFont(look.font));
    p.setPen(look.c.line);
    p.drawText(r, align | Qt::AlignVCenter, p.fontMetrics().elidedText(look.title, Qt::ElideRight, std::max(0, r.width())));
}

// ---- HUD (chamfer) ----------------------------------------------------------
// Rectangular frame with a title bar: 45-degree corner cuts, a shallow dip in the top edge, a filled
// top-right block holding the close X, a filled tab beside it holding minimize and maximize, and a
// detached accent triangle bottom-left.
class HudStyle : public FrameStyle
{
public:
    static constexpr int BORDER  = 8;   // side + bottom frame width
    static constexpr int TITLE   = 26;  // title bar height (client sits below it)
    static constexpr int TL_CH   = 12;  // top-left corner cut
    static constexpr int TR_CH   = 14;  // top-right corner cut
    static constexpr int BOT_CH  = 10;  // bottom corner cuts
    static constexpr int TR_BAND = 22;  // width of the filled top-right block holding the close X
    static constexpr int NOTCH   = 3;   // depth of the dip in the top edge
    static constexpr int GRIP    = 18;  // length of the corner resize zones along the edges
    static constexpr int TAB_W   = 46;  // minimize/maximize tab: length along the top edge
    static constexpr int TAB_H   = 16;  //                         height
    static constexpr int TAB_GAP = 5;   //                         gap to the close block

    const char *id() const override { return "hud"; }
    const char *name() const override { return "HUD"; }

    QRect clientRect(QSize s) const override { return {BORDER, TITLE, s.width() - 2 * BORDER, s.height() - TITLE - BORDER}; }
    QSize frameSizeFor(QSize c) const override { return {c.width() + 2 * BORDER, c.height() + TITLE + BORDER}; }

    QRegion mask(QSize s) const override
    {
        QPolygon tri;  // detached accent triangle in the bottom-left corner
        tri << QPoint(0, s.height()) << QPoint(0, s.height() - 5) << QPoint(5, s.height());
        return QRegion(outline(s, 0)).united(QRegion(tri));
    }

    std::vector<ButtonRect> buttons(QSize s) const override
    {
        const int x0 = tabLeft(s);
        return {{FrameButton::Minimize, QRect(x0 + 14, 1, 14, 14)},
                {FrameButton::Maximize, QRect(x0 + 32, 1, 14, 14)},
                {FrameButton::Close, QRect(s.width() - 19, 6, 14, 14)}};  // over the X in the filled block
    }

    int hitTest(QSize s, QPoint p) const override { return edgeHitTest(s, p, BORDER, TITLE, BORDER, BORDER, GRIP); }

    void paint(QPainter &p, const FrameLook &look) const override
    {
        const QSize s = look.size;
        const int w = s.width() - 1, h = s.height() - 1;
        const QColor &bg = look.c.bg, &line = look.c.line, &dim = look.c.dim;
        p.fillRect(QRect(QPoint(0, 0), s), bg);
        p.setRenderHint(QPainter::Antialiasing, false);

        // Inner dim line, broken into segments along the top and bottom.
        p.setPen(QPen(dim, 1));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(outline(s, 5));
        p.fillRect(QRect(int(w * 0.28), 0, int(w * 0.30), 12), bg);      // top gap (through the notch)
        p.fillRect(QRect(int(w * 0.16), h - 9, int(w * 0.24), 6), bg);   // bottom gap
        p.setPen(QPen(dim, 2));                                            // heavier top-left run
        p.drawLine(TL_CH + 6, 6, int(w * 0.25), 6);

        // Bright outer stroke, 2 px.
        p.setPen(QPen(line, 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPolygon(outline(s, 1));

        // Thick accent along the top-left cut: down the left edge and along the top.
        p.setPen(QPen(line, 4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPolyline(QPolygon() << QPoint(2, int(h * 0.45)) << QPoint(2, TL_CH + 1)
                                  << QPoint(TL_CH + 1, 2) << QPoint(TL_CH + 34, 2));

        // Filled top-right block for close, and the tab beside it for minimize and maximize.
        p.setPen(Qt::NoPen);
        p.setBrush(line);
        p.drawPolygon(QPolygon() << QPoint(w - TR_CH - TR_BAND, 0) << QPoint(w - TR_CH, 0)
                                 << QPoint(w, TR_CH) << QPoint(w, TR_CH + TR_BAND));
        const int x0 = tabLeft(s);
        p.drawPolygon(QPolygon() << QPoint(x0, 0) << QPoint(x0 + TAB_W, 0)
                                 << QPoint(x0 + TAB_W + TAB_H, TAB_H) << QPoint(x0 + TAB_H, TAB_H));
        for (const ButtonRect &b : buttons(s)) {
            if (b.kind != FrameButton::Close) {
                drawOnBlock(p, b, look);
            } else if (b.kind == look.hover) {
                drawOnBlock(p, {b.kind, b.rect.adjusted(1, 0, 1, 0)}, look);
            } else {  // the close X sits a px right of its hit box's center
                p.setPen(QPen(bg, 2, Qt::SolidLine, Qt::FlatCap));
                const QPoint xc(w - 11, 13);
                p.drawLine(xc + QPoint(-4, -4), xc + QPoint(4, 4));
                p.drawLine(xc + QPoint(4, -4), xc + QPoint(-4, 4));
            }
        }

        // Detached accent triangle in the bottom-left corner.
        p.setPen(Qt::NoPen);
        p.setBrush(line);
        p.drawPolygon(QPolygon() << QPoint(0, h + 1) << QPoint(0, h - 4) << QPoint(5, h + 1));

        // Title, left of the tab.
        int tx = TL_CH + 10;
        drawTitle(p, look, QRect(tx, 5, x0 - 8 - tx, TITLE - 6), Qt::AlignLeft);
    }

private:
    // Left end of the minimize/maximize tab: it sits left of the close block, its right end parallel
    // to the block's 45-degree left edge.
    static int tabLeft(QSize s) { return s.width() - 1 - TR_CH - TR_BAND - TAB_GAP - TAB_W; }

    // Outline inset by d px: four 45-degree corner cuts and a shallow dip in the top edge.
    // k nudges the cut so an inset line stays parallel to the outer one.
    static QPolygon outline(QSize s, int d)
    {
        int w = s.width() - 1, h = s.height() - 1, k = int(d * 0.414);
        int n1 = int(s.width() * 0.44), n2 = int(s.width() * 0.53);
        QPolygon p;
        p << QPoint(TL_CH + k, d)
          << QPoint(n1, d) << QPoint(n1 + NOTCH, d + NOTCH) << QPoint(n2 - NOTCH, d + NOTCH) << QPoint(n2, d)
          << QPoint(w - TR_CH - k, d) << QPoint(w - d, TR_CH + k)
          << QPoint(w - d, h - BOT_CH - k) << QPoint(w - BOT_CH - k, h - d)
          << QPoint(BOT_CH + k, h - d) << QPoint(d, h - BOT_CH - k)
          << QPoint(d, TL_CH + k);
        return p;
    }
};

// ---- porthole ---------------------------------------------------------------
// Circular frame; the client is the square inscribed in the circle. Title in the top band, round
// minimize and close buttons in the bottom band, rivets around the rim. Resizes about its center from
// the right side of the rim. No maximize: maximizing hands the window to a rectangular style.
class PortholeStyle : public FrameStyle
{
public:
    static constexpr int RIM   = 8;    // gap between client corners and the circle edge
    static constexpr int MIN_D = 220;  // minimum diameter
    static constexpr int BTN   = 15;   // button diameter

    const char *id() const override { return "porthole"; }
    const char *name() const override { return "Porthole"; }
    bool squareAspect() const override { return true; }
    bool canMaximize() const override { return false; }  // a screen-filling porthole isn't useful
    QSize minFrameSize() const override { return {MIN_D, MIN_D}; }

    QRect clientRect(QSize s) const override
    {
        int side = sideForDiameter(s.width());
        return {(s.width() - side) / 2, (s.height() - side) / 2, side, side};
    }

    QSize frameSizeFor(QSize c) const override
    {
        int d = diameterForSide(std::max(c.width(), c.height()));
        return {d, d};
    }

    QRegion mask(QSize s) const override { return QRegion(QRect(QPoint(0, 0), s), QRegion::Ellipse); }

    std::vector<ButtonRect> buttons(QSize s) const override
    {
        QRect cr = clientRect(s);
        int band = s.height() - cr.bottom();
        int y = cr.bottom() + band / 2 - BTN / 2 - 2;
        return {{FrameButton::Minimize, QRect(s.width() / 2 - BTN - 3, y, BTN, BTN)},
                {FrameButton::Close, QRect(s.width() / 2 + 3, y, BTN, BTN)}};
    }

    int hitTest(QSize s, QPoint p) const override { return p.x() > clientRect(s).right() ? BottomRight : Move; }

    void paint(QPainter &p, const FrameLook &look) const override
    {
        const QSize s = look.size;
        const QColor &line = look.c.line;
        p.fillRect(QRect(QPoint(0, 0), s), look.c.bg);
        p.setRenderHint(QPainter::Antialiasing, true);  // inside the mask, so smoothing is safe
        const QPointF c(s.width() / 2.0, s.height() / 2.0);
        const double r = s.width() / 2.0;

        p.setPen(QPen(line, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, r - 2, r - 2);  // double ring
        p.drawEllipse(c, r - 5, r - 5);

        // Rivets around the rim, skipping the four diagonals where the client's corners sit, the title
        // at the top and the buttons at the bottom.
        const QRect cr = clientRect(s);
        p.setBrush(line);
        p.setPen(Qt::NoPen);
        const double half = cr.width() / 2.0;
        for (int i = 0; i < 24; ++i) {
            double rad = qDegreesToRadians(i * 15.0);
            double cs = std::cos(rad), sn = std::sin(rad);
            double edge = half / std::max(std::abs(cs), std::abs(sn));  // client edge along this ray
            double gap = (r - 6) - edge;
            if (gap < 10 || (i >= 5 && i <= 7) || i == 18)
                continue;
            double rr = edge + gap / 2.0;
            p.drawEllipse(QPointF(c.x() + rr * cs, c.y() + rr * sn), 1.8, 1.8);
        }

        int tw = cr.width() - 20;
        p.setFont(titleFont(look.font));
        p.setPen(line);
        p.drawText(QRect(cr.left() + 10, 0, tw, cr.top()).adjusted(0, int(cr.top() * 0.35), 0, 0),
                   Qt::AlignHCenter | Qt::AlignTop, p.fontMetrics().elidedText(look.title, Qt::ElideRight, tw));

        for (const ButtonRect &b : buttons(s))
            drawRound(p, b, look);
    }

private:
    static int sideForDiameter(int d) { return std::max(1, int(std::floor((d / 2.0 - RIM) * M_SQRT2))); }
    static int diameterForSide(int s) { return std::max(MIN_D, 2 * (int(std::ceil(s / M_SQRT2)) + RIM) + 1); }
};

// ---- bulkhead ---------------------------------------------------------------
// Rectangular frame with 45-degree bevels on all four corners and a double line: a bright outer
// stroke and a dim inner one, joined under the title bar. Square outlined buttons at the right of
// the title bar.
class BulkheadStyle : public FrameStyle
{
public:
    static constexpr int BORDER = 7;   // side + bottom frame width
    static constexpr int TITLE  = 27;  // title bar height
    static constexpr int BEVEL  = 10;  // corner cut
    static constexpr int GRIP   = 18;
    static constexpr int BTN    = 16;  // button size
    static constexpr int GAP    = 4;   // between buttons

    const char *id() const override { return "bulkhead"; }
    const char *name() const override { return "Bulkhead"; }

    QRect clientRect(QSize s) const override { return {BORDER, TITLE, s.width() - 2 * BORDER, s.height() - TITLE - BORDER}; }
    QSize frameSizeFor(QSize c) const override { return {c.width() + 2 * BORDER, c.height() + TITLE + BORDER}; }
    QRegion mask(QSize s) const override { return QRegion(outline(s)); }

    std::vector<ButtonRect> buttons(QSize s) const override
    {
        const int y = (TITLE - BTN) / 2 + 1, right = s.width() - BEVEL - 4;
        return {{FrameButton::Minimize, QRect(right - 3 * BTN - 2 * GAP, y, BTN, BTN)},
                {FrameButton::Maximize, QRect(right - 2 * BTN - GAP, y, BTN, BTN)},
                {FrameButton::Close, QRect(right - BTN, y, BTN, BTN)}};
    }

    int hitTest(QSize s, QPoint p) const override { return edgeHitTest(s, p, BORDER, TITLE, BORDER, BORDER, GRIP); }

    void paint(QPainter &p, const FrameLook &look) const override
    {
        const QSize s = look.size;
        const int w = s.width() - 1, h = s.height() - 1;
        p.fillRect(QRect(QPoint(0, 0), s), look.c.bg);
        p.setRenderHint(QPainter::Antialiasing, false);
        const QPolygon out = outline(s);

        // Dim inner line, and the bar under the title joining it across.
        p.setPen(QPen(look.c.dim, 1));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(insetPolygon(out, 4.5));
        p.drawLine(4, TITLE - 2, w - 4, TITLE - 2);

        // Bright outer stroke.
        p.setPen(QPen(look.c.line, 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPolygon(insetPolygon(out, 1));

        // Filled bevel plates in the two top corners.
        p.setPen(Qt::NoPen);
        p.setBrush(look.c.line);
        p.drawPolygon(QPolygon() << QPoint(0, BEVEL) << QPoint(BEVEL, 0) << QPoint(BEVEL + 5, 0) << QPoint(0, BEVEL + 5));
        p.drawPolygon(QPolygon() << QPoint(w - BEVEL - 5, 0) << QPoint(w - BEVEL, 0) << QPoint(w, BEVEL) << QPoint(w, BEVEL + 5));
        // Short rails on the lower sides, in the style of door hinges.
        p.fillRect(QRect(0, h - BEVEL - 26, 3, 18), look.c.line);
        p.fillRect(QRect(w - 2, h - BEVEL - 26, 3, 18), look.c.line);

        const auto bs = buttons(s);
        for (const ButtonRect &b : bs)
            drawBoxed(p, b, look);
        const int tx = BEVEL + 8;
        drawTitle(p, look, QRect(tx, 4, bs.front().rect.left() - 10 - tx, TITLE - 7), Qt::AlignLeft);
    }

private:
    static QPolygon outline(QSize s)
    {
        const int w = s.width() - 1, h = s.height() - 1, b = BEVEL;
        return QPolygon() << QPoint(b, 0) << QPoint(w - b, 0) << QPoint(w, b) << QPoint(w, h - b)
                          << QPoint(w - b, h) << QPoint(b, h) << QPoint(0, h - b) << QPoint(0, b);
    }
};

// ---- tactical ---------------------------------------------------------------
// The sci-fi panel frame: a double-line outline that steps in at the top-left, the lower left and the
// bottom, with solid tabs on the edges. The top-right tab holds the buttons. Tabs and steps keep a
// fixed size and stay anchored to their corner; only the straight runs between them stretch.
class TacticalStyle : public FrameStyle
{
public:
    static constexpr int C      = 12;  // corner cut
    static constexpr int S      = 6;   // depth of each step
    static constexpr int STEP_T = 84;  // top step: distance from the left edge
    static constexpr int STEP_B = 120; // bottom step: distance from the left edge
    static constexpr int STEP_L = 90;  // left step: distance up from the bottom
    static constexpr int TAB    = 20;  // top-right tab height
    static constexpr int TAB_W  = 86;  // top-right tab length along the top edge
    static constexpr int TITLE  = 27;
    static constexpr int SIDE   = 8;   // frame width outside the steps
    static constexpr int GRIP   = 20;

    const char *id() const override { return "tactical"; }
    const char *name() const override { return "Tactical"; }
    QSize minFrameSize() const override { return {STEP_B + 140, TITLE + STEP_L + 40}; }

    QRect clientRect(QSize s) const override
    {
        return {S + SIDE, TITLE, s.width() - 2 * SIDE - S, s.height() - TITLE - SIDE - S};
    }
    QSize frameSizeFor(QSize c) const override { return {c.width() + 2 * SIDE + S, c.height() + TITLE + SIDE + S}; }
    QRegion mask(QSize s) const override { return QRegion(outline(s)); }

    std::vector<ButtonRect> buttons(QSize s) const override
    {
        const int w = s.width() - 1, y = (TAB - 14) / 2;
        return {{FrameButton::Minimize, QRect(w - C - 51, y, 14, 14)},
                {FrameButton::Maximize, QRect(w - C - 31, y, 14, 14)},
                {FrameButton::Close, QRect(w - C - 11, y, 14, 14)}};
    }

    int hitTest(QSize s, QPoint p) const override
    {
        return edgeHitTest(s, p, S + SIDE, TITLE, SIDE, SIDE + S, GRIP);
    }

    void paint(QPainter &p, const FrameLook &look) const override
    {
        const QSize s = look.size;
        const int w = s.width() - 1, h = s.height() - 1;
        const QColor &line = look.c.line;
        p.fillRect(QRect(QPoint(0, 0), s), look.c.bg);
        p.setRenderHint(QPainter::Antialiasing, false);
        const QPolygon out = outline(s);

        // Two bright lines, like the reference panel: 2 px outside, 1 px inside.
        p.setPen(QPen(line, 1));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(insetPolygon(out, 5));
        p.setPen(QPen(line, 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.drawPolygon(insetPolygon(out, 1));

        p.setPen(Qt::NoPen);
        p.setBrush(line);
        // Top-right tab, slanted on its left end, following the corner cut on its right.
        const int x0 = w - C - TAB_W;
        p.drawPolygon(QPolygon() << QPoint(x0, 0) << QPoint(w - C, 0) << QPoint(w, C) << QPoint(w, TAB)
                                 << QPoint(x0 + TAB, TAB));
        // Heavy run along the lowered top-left section, up to the step.
        p.drawPolygon(QPolygon() << QPoint(C + 2, S) << QPoint(STEP_T - 10, S) << QPoint(STEP_T - 13, S + 3)
                                 << QPoint(C + 2 + 3, S + 3));
        // Right-edge tab, anchored to the bottom-right corner.
        const int r1 = h - C - 30, r0 = r1 - 56;
        if (r0 > TAB + 20)
            p.drawPolygon(QPolygon() << QPoint(w, r0) << QPoint(w, r1) << QPoint(w - 5, r1 - 5) << QPoint(w - 5, r0 + 5));
        // Bottom bar, anchored to the bottom-right corner, sitting on the lower bottom edge.
        const int b1 = w - C - 36, b0 = b1 - 110;
        if (b0 > STEP_B + 20)
            p.drawPolygon(QPolygon() << QPoint(b0, h) << QPoint(b1, h) << QPoint(b1 - 5, h - 5) << QPoint(b0 + 5, h - 5));
        // Short bar on the upper left edge, just above the left step.
        const int ly = leftStep(h);
        if (ly - 30 > TITLE)
            p.drawPolygon(QPolygon() << QPoint(0, ly - 30) << QPoint(3, ly - 27) << QPoint(3, ly - 3) << QPoint(0, ly));

        for (const ButtonRect &b : buttons(s))
            drawOnBlock(p, b, look);
        const int tx = STEP_T + S + 8;
        drawTitle(p, look, QRect(tx, 3, x0 - 6 - tx, TITLE - 6), Qt::AlignLeft);
    }

private:
    // Clockwise: top-left cut, lowered top-left run, step up, top edge, top-right cut, right edge,
    // bottom-right cut, bottom edge to the step, step up, raised bottom-left run, bottom-left cut,
    // inset lower-left edge, step out, upper-left edge.
    static int leftStep(int h) { return std::max(h - STEP_L, S + C + 8); }

    // On a small window the steps slide toward the middle so the outline never crosses itself.
    static QPolygon outline(QSize s)
    {
        const int w = s.width() - 1, h = s.height() - 1;
        const int tx = std::min(STEP_T, (w - C) / 2 - S);       // top step
        const int bx = std::min(STEP_B, w - C - S - 8);          // bottom step
        const int ly = leftStep(h);                               // left step
        return QPolygon() << QPoint(0, S + C) << QPoint(C, S) << QPoint(tx, S) << QPoint(tx + S, 0)
                          << QPoint(w - C, 0) << QPoint(w, C) << QPoint(w, h - C) << QPoint(w - C, h)
                          << QPoint(bx + S, h) << QPoint(bx, h - S) << QPoint(S + C, h - S)
                          << QPoint(S, h - S - C) << QPoint(S, std::max(ly + S, h - S - C)) << QPoint(0, ly);
    }
};

// ---- registries ---------------------------------------------------------------
const std::vector<const FrameStyle *> &frameStyles()
{
    static const HudStyle hud;
    static const PortholeStyle porthole;
    static const BulkheadStyle bulkhead;
    static const TacticalStyle tactical;
    static const std::vector<const FrameStyle *> all{&hud, &porthole, &bulkhead, &tactical};
    return all;
}

const FrameStyle *frameStyle(const QString &id)
{
    for (const FrameStyle *s : frameStyles())
        if (id.compare(QLatin1String(s->id()), Qt::CaseInsensitive) == 0)
            return s;
    return nullptr;
}

const std::vector<Palette> &framePalettes()
{
    //                     id       name          active: bg, line, dim                                  inactive: bg, line, dim
    static const std::vector<Palette> all{
        {"cyan",  "Cyan",      {QColor(0x14, 0x1b, 0x24), QColor(0x22, 0xc4, 0xf0), QColor(0x1d, 0x5a, 0x73)},
                               {QColor(0x17, 0x1b, 0x21), QColor(0x4a, 0x68, 0x7a), QColor(0x2a, 0x36, 0x40)}},
        {"amber", "Amber",     {QColor(0x1e, 0x19, 0x10), QColor(0xf0, 0xb0, 0x20), QColor(0x73, 0x56, 0x1d)},
                               {QColor(0x1d, 0x1b, 0x17), QColor(0x7a, 0x67, 0x40), QColor(0x40, 0x39, 0x2a)}},
        {"green", "CRT green", {QColor(0x0b, 0x16, 0x0e), QColor(0x33, 0xff, 0x66), QColor(0x1a, 0x7a, 0x33)},
                               {QColor(0x12, 0x17, 0x13), QColor(0x3f, 0x7a, 0x4f), QColor(0x2a, 0x40, 0x30)}},
        {"light", "Light",     {QColor(0xff, 0xff, 0xff), QColor(0x00, 0x00, 0x00), QColor(0x80, 0x80, 0x80)},
                               {QColor(0xf0, 0xf0, 0xf0), QColor(0x80, 0x80, 0x80), QColor(0xc4, 0xc4, 0xc4)}},
    };
    return all;
}

const Palette *framePalette(const QString &id)
{
    for (const Palette &p : framePalettes())
        if (id.compare(QLatin1String(p.id), Qt::CaseInsensitive) == 0)
            return &p;
    return nullptr;
}
