// qtwm frame styles and palettes. See frame_styles.h.
#include "frame_styles.h"

#include <QFontMetrics>
#include <QPolygon>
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

// ---- HUD (chamfer) ----------------------------------------------------------
// Rectangular frame with a title bar: 45-degree corner cuts, a shallow dip in the top edge, a filled
// top-right block holding the close X, and a detached accent triangle bottom-left.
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
        return {{FrameButton::Close, QRect(s.width() - 19, 6, 14, 14)}};  // over the X in the filled block
    }

    int hitTest(QSize s, QPoint p) const override
    {
        const int width = s.width(), height = s.height();
        const bool l = p.x() < BORDER, r = p.x() >= width - BORDER, b = p.y() >= height - BORDER;
        if ((b && p.x() >= width - GRIP) || (r && p.y() >= height - GRIP))
            return BottomRight;
        if ((b && p.x() < GRIP) || (l && p.y() >= height - GRIP))
            return BottomLeft;
        if (b)
            return Bottom;
        if (r && p.y() >= TITLE)
            return Right;
        if (l && p.y() >= TITLE)
            return Left;
        return Move;
    }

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

        // Filled top-right block with a close X in it, drawn in the fill color.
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
        p.setFont(titleFont(look.font));
        p.setPen(line);
        int tx = TL_CH + 10, tw = (w - TR_CH - TR_BAND - 10) - tx;
        p.drawText(QRect(tx, 5, tw, TITLE - 6), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(look.title, Qt::ElideRight, tw));
    }

private:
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
// Circular frame; the client is the square inscribed in the circle. Title in the top band, close button
// in the bottom band, rivets around the rim. Resizes about its center from the right side of the rim.
class PortholeStyle : public FrameStyle
{
public:
    static constexpr int RIM   = 8;    // gap between client corners and the circle edge
    static constexpr int MIN_D = 220;  // minimum diameter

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

    std::vector<ButtonRect> buttons(QSize s) const override { return {{FrameButton::Close, closeRect(s)}}; }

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

        // Rivets around the rim, skipping the four diagonals where the client's corners sit.
        const QRect cr = clientRect(s);
        p.setBrush(line);
        p.setPen(Qt::NoPen);
        const double half = cr.width() / 2.0;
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
        p.setPen(line);
        p.setBrush(Qt::NoBrush);
        p.setFont(titleFont(look.font));
        int tw = cr.width() - 20;
        p.drawText(QRect(cr.left() + 10, 0, tw, cr.top()).adjusted(0, int(cr.top() * 0.35), 0, 0),
                   Qt::AlignHCenter | Qt::AlignTop, p.fontMetrics().elidedText(look.title, Qt::ElideRight, tw));

        p.setRenderHint(QPainter::Antialiasing, false);
        QRect cb = closeRect(s);
        p.drawRect(cb.adjusted(0, 0, -1, -1));
        p.drawLine(cb.topLeft() + QPoint(3, 3), cb.bottomRight() - QPoint(4, 4));
        p.drawLine(QPoint(cb.right() - 4, cb.top() + 3), QPoint(cb.left() + 3, cb.bottom() - 4));
    }

private:
    static int sideForDiameter(int d) { return std::max(1, int(std::floor((d / 2.0 - RIM) * M_SQRT2))); }
    static int diameterForSide(int s) { return std::max(MIN_D, 2 * (int(std::ceil(s / M_SQRT2)) + RIM) + 1); }

    QRect closeRect(QSize s) const
    {
        QRect cr = clientRect(s);
        int band = s.height() - cr.bottom();
        return {s.width() / 2 - 7, cr.bottom() + band / 2 - 9, 14, 14};
    }
};

// ---- registries ---------------------------------------------------------------
const std::vector<const FrameStyle *> &frameStyles()
{
    static const HudStyle hud;
    static const PortholeStyle porthole;
    static const std::vector<const FrameStyle *> all{&hud, &porthole};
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
