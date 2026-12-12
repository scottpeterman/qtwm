// qtwm frame styles and palettes.
//
// A FrameStyle is one frame shape: where the client sits, the frame size around a client, the window
// mask, the buttons, which drag a press starts, and the drawing. Styles know nothing about color; a
// Palette supplies it. Frame (main.cpp) holds a style pointer and asks it everything shape-specific.
#pragma once

#include <QColor>
#include <QFont>
#include <QMargins>
#include <QPainter>
#include <QPoint>
#include <QRect>
#include <QRegion>
#include <QSize>
#include <QString>
#include <vector>

// _NET_WM_MOVERESIZE directions; edge drags on our own frame use the same values.
struct FrameDirs
{
    enum Dir { TopLeft = 0, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left, Move = 8 };
};

// One state's colors. bg fills the frame; line is the bright stroke, the title and filled accent blocks;
// dim is the inner/secondary line. Glyphs on filled blocks (the close X) are drawn in bg.
struct FrameColors
{
    QColor bg, line, dim;
};

struct Palette
{
    const char *id;    // config value: [frames] palette=
    const char *name;  // menu text
    FrameColors active, inactive;
    const FrameColors &colors(bool isActive) const { return isActive ? active : inactive; }
};

enum class FrameButton { None, Close, Minimize, Maximize };

struct ButtonRect
{
    FrameButton kind;
    QRect rect;
};

// Everything a style needs to draw one frame.
struct FrameLook
{
    QSize size;
    bool active = false;
    bool maximized = false;
    bool canMaximize = true;  // false: the maximize button is drawn disabled (fixed-size window)
    QString title;
    QFont font;
    FrameColors c;
    FrameButton hover = FrameButton::None;
};

class FrameStyle : public FrameDirs
{
public:
    virtual ~FrameStyle() = default;
    virtual const char *id() const = 0;    // config value: [frames] style=
    virtual const char *name() const = 0;  // menu text

    virtual QRect clientRect(QSize frame) const = 0;    // where the client sits in a frame of this size
    virtual QSize frameSizeFor(QSize client) const = 0;  // frame size that holds a client of this size
    virtual QRegion mask(QSize frame) const = 0;
    virtual std::vector<ButtonRect> buttons(QSize frame) const = 0;
    virtual int hitTest(QSize frame, QPoint p) const = 0;  // a resize Dir, or Move
    virtual void paint(QPainter &p, const FrameLook &look) const = 0;

    // The client stays square and a resize grows the frame about its center (porthole).
    virtual bool squareAspect() const { return false; }
    // Maximize and snap fill the work area; a style that can't do that hands the window to a rectangular one.
    virtual bool canMaximize() const { return true; }
    // Smallest frame a drag-resize may produce, on top of the client minimum.
    virtual QSize minFrameSize() const { return {0, 0}; }

    // Decoration widths for _NET_FRAME_EXTENTS (exact for rectangular styles, nominal for others).
    QMargins extents() const;
    FrameButton buttonAt(QSize frame, QPoint p) const;
};

const std::vector<const FrameStyle *> &frameStyles();
const FrameStyle *frameStyle(const QString &id);  // nullptr if unknown
const std::vector<Palette> &framePalettes();
const Palette *framePalette(const QString &id);   // nullptr if unknown
