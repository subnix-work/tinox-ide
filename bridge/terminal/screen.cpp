#include "screen.h"

#include "boxes.h"

#include <QClipboard>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QStyleHints>

#include <cmath>

namespace tdxterm
{
namespace
{
VTermModifier modifiers(Qt::KeyboardModifiers m)
{
    return VTermModifier((m & Qt::ShiftModifier ? VTERM_MOD_SHIFT : 0) | (m & Qt::AltModifier ? VTERM_MOD_ALT : 0) | (m & Qt::ControlModifier ? VTERM_MOD_CTRL : 0));
}

/// What Ctrl makes of a key, -1 for nothing
int control(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        return key - Qt::Key_A + 1;
    }
    switch (key) {
    case Qt::Key_Space: case Qt::Key_At: case Qt::Key_2: return 0;
    case Qt::Key_BracketLeft: case Qt::Key_3: return 0x1b;
    case Qt::Key_Backslash: case Qt::Key_4: return 0x1c;
    case Qt::Key_BracketRight: case Qt::Key_5: return 0x1d;
    case Qt::Key_AsciiCircum: case Qt::Key_6: return 0x1e;
    case Qt::Key_Underscore: case Qt::Key_Slash: case Qt::Key_Minus: case Qt::Key_7: return 0x1f;
    case Qt::Key_8: return 0x7f;
    default: return -1;
    }
}

VTermKey special(int key)
{
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) {
        return VTermKey(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
    }
    switch (key) {
    case Qt::Key_Up: return VTERM_KEY_UP;
    case Qt::Key_Down: return VTERM_KEY_DOWN;
    case Qt::Key_Left: return VTERM_KEY_LEFT;
    case Qt::Key_Right: return VTERM_KEY_RIGHT;
    case Qt::Key_Insert: return VTERM_KEY_INS;
    case Qt::Key_Delete: return VTERM_KEY_DEL;
    case Qt::Key_Home: return VTERM_KEY_HOME;
    case Qt::Key_End: return VTERM_KEY_END;
    case Qt::Key_PageUp: return VTERM_KEY_PAGEUP;
    case Qt::Key_PageDown: return VTERM_KEY_PAGEDOWN;
    default: return VTERM_KEY_NONE;
    }
}

int reportedButton(Qt::MouseButton button)
{
    return button == Qt::LeftButton ? 1 : button == Qt::MiddleButton ? 2 : button == Qt::RightButton ? 3 : 0;
}

/// The lines, with the textures of those that have been drawn
class Ground : public QSGNode
{
public:
    QSGRectangleNode *back = nullptr;
    struct Shown {
        std::shared_ptr<Screen::Row> row;
        std::unique_ptr<QSGTexture> texture;
        QSGImageNode *node = nullptr;
    };
    std::vector<Shown> shown;
};
} // namespace

QByteArray colorAnswer(const QColor &c)
{
    return QStringLiteral("rgb:%1%1/%2%2/%3%3").arg(c.red(), 2, 16, QLatin1Char('0')).arg(c.green(), 2, 16, QLatin1Char('0')).arg(c.blue(), 2, 16, QLatin1Char('0')).toLatin1();
}

Screen::Screen(QQuickItem *parent) : QQuickItem(parent)
{
    setFlags(ItemHasContents | ItemAcceptsInputMethod);
    setClip(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton | Qt::RightButton);
    setAcceptHoverEvents(true);
    setCursor(Qt::IBeamCursor);
}

Screen::~Screen() = default;

// ---- which terminal, and how it looks

void Screen::setSession(Session *session)
{
    if (session == m_session) {
        return;
    }
    if (m_session) {
        m_session->disconnect(this);
        if (hasActiveFocus()) {
            m_session->focus(false);
        }
    }
    m_session = session;
    m_rows.clear(); // the numbers of characters from several code points belong to the terminal
    m_link = {};
    m_selecting = false;
    m_reported = {};
    m_drag.stop();
    m_preedit.clear();
    if (session) {
        connect(session, &Session::changed, this, &Screen::changedText);
        answerColors();
        measure();
        if (hasActiveFocus()) {
            session->focus(true);
        }
    }
    restartBlinking();
    changedText();
}

void Screen::changedText()
{
    polish();
}

void Screen::setFamily(const QString &family)
{
    if (family != m_family) {
        m_family = family;
        refont();
    }
}

void Screen::setPixelSize(int size)
{
    if (size != m_pixelSize && size > 0) {
        m_pixelSize = size;
        refont();
    }
}

void Screen::setCursorShape(const QString &shape)
{
    m_shape = shape;
    restartBlinking();
    Q_EMIT lookChanged();
}

void Screen::setCursorBlinks(bool blinks)
{
    m_blinks = blinks;
    restartBlinking();
    Q_EMIT lookChanged();
}

void Screen::setColors(const QVariantMap &colors)
{
    m_colors = colors;
    const auto get = [&](const char *name, const QColor &otherwise) {
        const QColor c = colors.value(QLatin1String(name)).value<QColor>();
        return c.isValid() ? c : otherwise;
    };
    m_foreground = get("foreground", Qt::white);
    m_background = get("background", Qt::black);
    m_cursorColor = get("cursor", m_foreground);
    m_selection = get("selection", Qt::darkGray);
    const QVariantList first = colors.value(QStringLiteral("palette")).toList();
    for (int i = 0; i < 256; ++i) {
        if (i < 16) {
            m_palette[size_t(i)] = first.value(i).value<QColor>();
        } else if (i < 232) {
            const auto step = [](int n) { return n == 0 ? 0 : 55 + 40 * n; };
            m_palette[size_t(i)] = QColor(step((i - 16) / 36), step((i - 16) / 6 % 6), step((i - 16) % 6));
        } else {
            m_palette[size_t(i)] = QColor(8 + 10 * (i - 232), 8 + 10 * (i - 232), 8 + 10 * (i - 232));
        }
    }
    answerColors();
    Q_EMIT colored(m_foreground, m_background);
    relook();
}

void Screen::answerColors()
{
    if (m_session && m_foreground.isValid()) {
        m_session->foregroundAnswer = colorAnswer(m_foreground);
        m_session->backgroundAnswer = colorAnswer(m_background);
    }
}

/// Everything has to be drawn again.
void Screen::relook()
{
    m_rows.clear();
    polish();
    Q_EMIT lookChanged();
}

void Screen::refont()
{
    m_ratio = window() ? window()->effectiveDevicePixelRatio() : 1;
    for (size_t i = 0; i < m_fonts.size(); ++i) {
        QFont font(m_family);
        font.setStyleHint(QFont::Monospace);
        font.setFixedPitch(true);
        font.setPixelSize(qMax(4, qRound(m_pixelSize * m_ratio)));
        font.setBold(i & 1);
        font.setItalic(i & 2);
        font.setKerning(false);
        m_fonts[i] = font;
        m_raw[i] = QRawFont::fromFont(font);
    }
    const QRawFont &raw = m_raw[0];
    const QList<quint32> letter = raw.glyphIndexesForString(QStringLiteral("M"));
    const QList<QPointF> advance = raw.advancesForGlyphIndexes(letter);
    const double width = advance.isEmpty() || letter.constFirst() == 0 ? QFontMetricsF(m_fonts[0]).horizontalAdvance(QLatin1Char('M')) : advance.constFirst().x();
    m_ascent = int(std::ceil(raw.ascent()));
    m_cell = QSize(qMax(1, qRound(width)), qMax(1, m_ascent + int(std::ceil(raw.descent()))));
    m_stroke = qMax(1, qRound(raw.lineThickness()));
    measure();
    relook();
}

/// As many columns and rows as fit
void Screen::measure()
{
    if (!isComponentComplete() || width() <= 0 || height() <= 0) {
        return;
    }
    const int columns = int((width() * m_ratio + 0.01) / m_cell.width()), rows = int((height() * m_ratio + 0.01) / m_cell.height());
    if (columns < 2 || rows < 1) {
        return;
    }
    Q_EMIT fits(columns, rows);
    if (m_session) {
        m_session->resize(columns, rows);
    }
}

void Screen::componentComplete()
{
    QQuickItem::componentComplete();
    refont();
}

void Screen::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size()) {
        measure();
    }
    polish();
}

void Screen::itemChange(ItemChange change, const ItemChangeData &data)
{
    if ((change == ItemDevicePixelRatioHasChanged || (change == ItemSceneChange && data.window)) && isComponentComplete()) {
        refont();
    }
    QQuickItem::itemChange(change, data);
}

void Screen::setOffset(int offset)
{
    if (m_session) {
        m_session->scrollTo(offset);
    }
}

QString Screen::line() const
{
    if (!m_session) {
        return {};
    }
    const qint64 number = m_session->screenTop() + m_session->cursor().y();
    return m_session->textBetween({number, 0}, {number, m_session->columns()});
}

// ---- cursor

int Screen::shape() const
{
    const int chosen = m_session ? m_session->cursorShape() : 0;
    if (chosen != 0) {
        return chosen;
    }
    return m_shape == QLatin1String("underline") ? 2 : m_shape == QLatin1String("bar") ? 3 : 1;
}

bool Screen::blinks() const
{
    return m_session && hasActiveFocus() && (m_session->cursorShape() != 0 ? m_session->cursorBlinks() : m_blinks);
}

/// The cursor is there at once after every key.
void Screen::restartBlinking()
{
    const int time = QGuiApplication::styleHints()->cursorFlashTime() / 2;
    m_dark = false;
    if (blinks() && time > 0) {
        m_blink.start(time, this);
    } else {
        m_blink.stop();
    }
    polish();
}

void Screen::timerEvent(QTimerEvent *event)
{
    if (event->timerId() == m_blink.timerId()) {
        m_dark = !m_dark && blinks();
        polish();
    } else if (event->timerId() == m_drag.timerId()) {
        // Selecting beyond the edge moves the view.
        const double beyond = m_pointer.y() < 0 ? -m_pointer.y() : m_pointer.y() > height() ? height() - m_pointer.y() : 0;
        if (m_selecting && beyond != 0) {
            const int lines = 1 + int(std::abs(beyond) / 20);
            scrollLines(beyond > 0 ? lines : -lines);
            extend(m_pointer);
        }
    } else {
        QQuickItem::timerEvent(event);
    }
}

void Screen::focusInEvent(QFocusEvent *event)
{
    QQuickItem::focusInEvent(event);
    if (m_session) {
        m_session->focus(true);
    }
    restartBlinking();
}

void Screen::focusOutEvent(QFocusEvent *event)
{
    QQuickItem::focusOutEvent(event);
    if (m_session) {
        m_session->focus(false);
    }
    m_preedit.clear();
    m_link = {};
    restartBlinking();
}

// ---- keys

void Screen::typed(const QByteArray &bytes)
{
    m_session->scrollTo(0);
    m_session->write(bytes);
    restartBlinking();
}

bool Screen::wants(const QKeyEvent *event) const
{
    const Qt::KeyboardModifiers held = event->modifiers();
    const bool shift = held & Qt::ShiftModifier, alt = held & Qt::AltModifier, ctrl = held & Qt::ControlModifier;
    const int key = event->key();
    if (!m_session || !m_session->alive() || (held & Qt::MetaModifier) || (ctrl && alt)) {
        return false;
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35) {
        return m_session->alternate() && key <= Qt::Key_F12;
    }
    if (ctrl && shift) {
        return key == Qt::Key_Up || key == Qt::Key_Down;
    }
    if (ctrl) {
        const bool turns = key == Qt::Key_PageUp || key == Qt::Key_PageDown; // tabs, nearly everywhere
        return key == Qt::Key_Backspace || (special(key) != VTERM_KEY_NONE && !turns) || control(key) >= 0;
    }
    return true;
}

void Screen::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers held = event->modifiers();
    if (event->key() == Qt::Key_Control) {
        hover(m_pointer, held | Qt::ControlModifier);
    }
    if (!m_session || !m_session->alive()) {
        event->ignore(); // the window may do something with it
        return;
    }
    const bool shift = held & Qt::ShiftModifier, alt = held & Qt::AltModifier, ctrl = held & Qt::ControlModifier;
    const QByteArray escape = alt ? QByteArrayLiteral("\x1b") : QByteArray();
    const int key = event->key();
    event->accept();
    if (shift && !alt && !m_session->alternate()) {
        const int page = qMax(1, rows() - 1);
        const int by = !ctrl && key == Qt::Key_PageUp ? page : !ctrl && key == Qt::Key_PageDown ? -page : !ctrl && key == Qt::Key_Home ? above() : !ctrl && key == Qt::Key_End ? -above() : ctrl && key == Qt::Key_Up ? 1 : ctrl && key == Qt::Key_Down ? -1 : 0;
        if (by != 0 || key == Qt::Key_Home || key == Qt::Key_End) {
            scrollLines(by);
            return;
        }
    }
    // With modifiers libvterm would send sequences for these that hardly any program knows.
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        m_session->scrollTo(0);
        m_session->key(VTERM_KEY_ENTER, alt ? VTERM_MOD_ALT : VTERM_MOD_NONE);
        restartBlinking();
        return;
    case Qt::Key_Tab: typed(escape + '\t'); return;
    case Qt::Key_Backtab: typed(escape + "\x1b[Z"); return;
    case Qt::Key_Backspace: typed(escape + (ctrl ? '\x08' : '\x7f')); return;
    case Qt::Key_Escape: typed(escape + '\x1b'); return;
    default: break;
    }
    if (const VTermKey one = special(key); one != VTERM_KEY_NONE) {
        m_session->scrollTo(0);
        m_session->key(one, modifiers(held));
        restartBlinking();
        return;
    }
    if (ctrl) {
        if (const int code = control(key); code >= 0) {
            typed(escape + char(code));
            return;
        }
    }
    const QString text = event->text();
    if (!text.isEmpty() && (text.at(0).isPrint() || text.at(0).isSurrogate())) {
        typed(escape + text.toUtf8());
        return;
    }
    event->ignore();
}

void Screen::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Control) {
        hover(m_pointer, event->modifiers() & ~Qt::ControlModifier);
    }
    QQuickItem::keyReleaseEvent(event);
}

void Screen::inputMethodEvent(QInputMethodEvent *event)
{
    m_preedit = event->preeditString();
    if (m_session && m_session->alive() && !event->commitString().isEmpty()) {
        typed(event->commitString().toUtf8());
    }
    event->accept();
    polish();
}

QVariant Screen::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled: return m_session && m_session->alive();
    case Qt::ImHints: return int(Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase | Qt::ImhSensitiveData);
    case Qt::ImCursorRectangle:
        if (m_session) {
            const QPoint at = m_session->cursor();
            return QRectF(at.x() * cell().width(), (at.y() + m_session->offset()) * cell().height(), cell().width(), cell().height());
        }
        return {};
    default: return QQuickItem::inputMethodQuery(query);
    }
}

// ---- pointer

/// Whether the program wants to know about the pointer; Shift takes it back.
bool Screen::reports(Qt::KeyboardModifiers held) const { return m_session && m_session->mouseMode() != 0 && !(held & Qt::ShiftModifier) && m_session->offset() == 0; }

QPoint Screen::cellAt(QPointF point) const
{
    return QPoint(qBound(0, int(std::floor(point.x() / cell().width())), columns() - 1), qBound(0, int(std::floor(point.y() / cell().height())), rows() - 1));
}

/// The cell, or the gap between two that is nearest
Place Screen::placeAt(QPointF point, bool between) const
{
    const QPoint at = cellAt(point);
    const int column = between ? qBound(0, qRound(point.x() / cell().width()), columns()) : at.x();
    return {m_session->viewTop() + at.y(), column};
}

void Screen::extend(QPointF point)
{
    m_session->select(m_anchor, placeAt(point, m_unit == Session::Characters), m_unit);
}

void Screen::hover(QPointF point, Qt::KeyboardModifiers held)
{
    Session::Link link;
    if (m_session && (held & Qt::ControlModifier) && contains(point)) {
        link = m_session->linkAt(placeAt(point, false));
    }
    if (link.from != m_link.from || link.to != m_link.to) {
        m_link = link;
        polish();
    }
    setCursor(!link.url.isEmpty() ? Qt::PointingHandCursor : reports(held) ? Qt::ArrowCursor : Qt::IBeamCursor);
}

void Screen::mousePressEvent(QMouseEvent *event)
{
    forceActiveFocus(Qt::MouseFocusReason);
    event->accept();
    m_pointer = event->position();
    if (!m_session) {
        return;
    }
    if (event->button() == Qt::LeftButton && (event->modifiers() & Qt::ControlModifier)) {
        if (const Session::Link link = m_session->linkAt(placeAt(m_pointer, false)); !link.url.isEmpty()) {
            Q_EMIT linkChosen(link.url);
            return;
        }
    }
    if (reports(event->modifiers())) {
        const QPoint at = cellAt(m_pointer);
        m_reported |= event->button();
        m_session->mouseMove(at.y(), at.x(), modifiers(event->modifiers()));
        m_session->mouseButton(reportedButton(event->button()), true, modifiers(event->modifiers()));
        return;
    }
    if (event->button() == Qt::RightButton) {
        Q_EMIT menuWanted(m_pointer.x(), m_pointer.y());
    } else if (event->button() == Qt::MiddleButton) {
        if (QGuiApplication::clipboard()->supportsSelection()) {
            Q_EMIT pasteWanted();
        }
    } else {
        const QStyleHints *hints = QGuiApplication::styleHints();
        const bool again = m_clicks > 0 && m_lastClick.elapsed() < hints->mouseDoubleClickInterval() && (m_pointer - m_clicked).manhattanLength() < hints->startDragDistance();
        m_clicks = again ? m_clicks % 3 + 1 : 1;
        m_lastClick.start();
        m_clicked = m_pointer;
        m_unit = m_clicks == 1 ? Session::Characters : m_clicks == 2 ? Session::Words : Session::Lines;
        if (m_clicks == 1 && (event->modifiers() & Qt::ShiftModifier) && m_session->hasSelection()) {
            // Goes on from the end that is farther away
            const Place here = placeAt(m_pointer, true);
            m_anchor = here < m_session->selectionStart() ? m_session->selectionEnd() : m_session->selectionStart();
            extend(m_pointer);
        } else {
            m_anchor = placeAt(m_pointer, m_unit == Session::Characters);
            m_session->clearSelection();
            if (m_unit != Session::Characters) {
                extend(m_pointer);
            }
        }
        m_selecting = true;
        setKeepMouseGrab(true);
        m_drag.start(50, this);
    }
}

void Screen::mouseMoveEvent(QMouseEvent *event)
{
    m_pointer = event->position();
    if (!m_session) {
        return;
    }
    if (m_reported) {
        const QPoint at = cellAt(m_pointer);
        m_session->mouseMove(at.y(), at.x(), modifiers(event->modifiers()));
    } else if (m_selecting && (m_unit != Session::Characters || m_session->hasSelection() || (m_pointer - m_clicked).manhattanLength() >= 3)) {
        extend(m_pointer);
    }
}

void Screen::mouseReleaseEvent(QMouseEvent *event)
{
    m_pointer = event->position();
    if (!m_session) {
        return;
    }
    if (m_reported & event->button()) {
        m_reported &= ~Qt::MouseButtons(event->button());
        const QPoint at = cellAt(m_pointer);
        m_session->mouseMove(at.y(), at.x(), modifiers(event->modifiers()));
        m_session->mouseButton(reportedButton(event->button()), false, modifiers(event->modifiers()));
    } else if (event->button() == Qt::LeftButton) {
        mouseUngrabEvent();
        QClipboard *clipboard = QGuiApplication::clipboard();
        if (m_session->hasSelection() && clipboard->supportsSelection()) {
            clipboard->setText(m_session->selectedText(), QClipboard::Selection);
        }
    }
}

void Screen::mouseUngrabEvent()
{
    m_selecting = false;
    m_drag.stop();
    setKeepMouseGrab(false);
}

void Screen::hoverMoveEvent(QHoverEvent *event)
{
    m_pointer = event->position();
    hover(m_pointer, event->modifiers());
    if (m_session && m_session->mouseMode() == VTERM_PROP_MOUSE_MOVE && reports(event->modifiers())) {
        const QPoint at = cellAt(m_pointer);
        m_session->mouseMove(at.y(), at.x(), modifiers(event->modifiers()));
    }
}

void Screen::hoverLeaveEvent(QHoverEvent *)
{
    m_pointer = QPointF(-1, -1);
    hover(m_pointer, Qt::NoModifier);
}

void Screen::wheelEvent(QWheelEvent *event)
{
    event->accept();
    if (!m_session) {
        return;
    }
    // In lines: a notch of a wheel is three, a touchpad moves with the finger.
    const bool fine = event->phase() != Qt::NoScrollPhase && !event->pixelDelta().isNull(); // wheels have some, too
    const auto lines = [&](int pixels, int angle, double size) { return fine ? pixels / size : angle / 40.0; };
    m_wheel += lines(event->pixelDelta().y(), event->angleDelta().y(), cell().height());
    m_sideways += lines(event->pixelDelta().x(), event->angleDelta().x(), cell().height());
    const Qt::KeyboardModifiers held = event->modifiers();
    if (held & Qt::ControlModifier) {
        const int steps = int(m_wheel / 3);
        if (steps != 0) {
            m_wheel -= steps * 3;
            Q_EMIT zoomWanted(steps);
        }
        return;
    }
    const int down = int(m_wheel), side = int(m_sideways);
    m_wheel -= down;
    m_sideways -= side;
    if (reports(held)) {
        // One report for every notch, as programs expect
        const QPoint at = cellAt(event->position());
        m_session->mouseMove(at.y(), at.x(), modifiers(held));
        const auto turn = [&](int button, int count) {
            for (int i = 0; i < count; ++i) {
                m_session->mouseButton(button, true, modifiers(held));
            }
        };
        turn(down > 0 ? 4 : 5, (std::abs(down) + 2) / 3);
        turn(side > 0 ? 6 : 7, (std::abs(side) + 2) / 3);
    } else if (m_session->alternate()) {
        for (int i = 0; i < std::abs(down); ++i) {
            m_session->key(down > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
        }
    } else if (down != 0) {
        scrollLines(down);
        if (m_selecting) {
            extend(m_pointer);
        }
    }
}

// ---- drawing

QColor Screen::color(Color c, bool foreground) const
{
    if (c == 0) {
        return foreground != (m_session && m_session->reversed()) ? m_foreground : m_background;
    }
    return c >> 24 == 0xff ? QColor::fromRgb(c) : m_palette[c & 0xff];
}

void Screen::updatePolish()
{
    if (m_session) {
        const qint64 top = m_session->viewTop();
        const Place from = m_session->selectionStart(), to = m_session->selectionEnd();
        const int columns = m_session->columns();
        const auto part = [columns](qint64 number, Place from, Place to, int &first, int &last) {
            if (number >= from.line && number <= to.line) {
                first = number == from.line ? from.column : 0;
                last = number == to.line ? to.column : columns;
                if (first >= last) {
                    first = last = 0;
                }
            }
        };
        const QPoint cursor = m_session->cursor();
        std::vector<std::shared_ptr<Row>> rows;
        rows.reserve(size_t(m_session->rows()));
        for (int i = 0; i < m_session->rows(); ++i) {
            Look look;
            look.columns = columns;
            look.reversed = m_session->reversed();
            const qint64 number = top + i;
            look.cells = m_session->line(number).cells;
            if (int(look.cells.size()) > columns) {
                look.cells.resize(size_t(columns)); // old lines while a program has the whole screen
            }
            if (m_session->hasSelection()) {
                part(number, from, to, look.selectedFrom, look.selectedTo);
            }
            if (!m_link.url.isEmpty()) {
                part(number, m_link.from, m_link.to, look.linkFrom, look.linkTo);
            }
            if (number == m_session->screenTop() + cursor.y() && m_session->alive()) {
                if (m_session->cursorVisible() && !m_dark) {
                    look.cursor = qBound(0, cursor.x(), columns - 1);
                    look.cursorShape = hasActiveFocus() ? shape() : 4;
                }
                if (!m_preedit.isEmpty()) {
                    look.cursor = qBound(0, cursor.x(), columns - 1);
                    look.preedit = m_preedit;
                }
            }
            // The same line, here or, after scrolling, somewhere else, need not be drawn again.
            std::shared_ptr<Row> row;
            for (const int way : {0, 1, -1, 2, 3}) {
                const size_t at = size_t(i + way);
                if (i + way >= 0 && at < m_rows.size() && m_rows[at]->look == look) {
                    row = m_rows[at];
                    break;
                }
            }
            if (!row) {
                row = std::make_shared<Row>();
                row->image = draw(look);
                row->look = std::move(look);
            }
            rows.push_back(std::move(row));
        }
        m_rows = std::move(rows);
    } else {
        m_rows.clear();
    }
    const QPointF origin = mapToScene({0, 0}) * m_ratio;
    m_shift = (QPointF(std::round(origin.x()), std::round(origin.y())) - origin) / m_ratio;
    update();
    updateInputMethod(Qt::ImCursorRectangle | Qt::ImEnabled);
    Q_EMIT viewChanged();
}

QImage Screen::draw(const Look &look) const
{
    const int w = m_cell.width(), h = m_cell.height();
    QImage image(m_session->columns() * w, h, QImage::Format_RGB32);
    const QColor back = color(0, false);
    image.fill(back);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    int count = int(look.cells.size());
    const quint16 wide = count > 0 ? look.cells[0].attributes : 0;
    int columns = m_session->columns();
    if (wide & DoubleWidth) {
        // The line is drawn as usual under a glass that enlarges it.
        const bool tall = wide & (UpperHalf | LowerHalf);
        painter.translate(0, wide & LowerHalf ? -h : 0);
        painter.scale(2, tall ? 2 : 1);
        columns = (columns + 1) / 2;
        count = qMin(count, columns);
    }
    const auto colors = [&](const Cell &cell, int column) {
        QColor fg = color(cell.fg, true), bg = color(cell.bg, false);
        if (cell.attributes & Reverse) {
            std::swap(fg, bg);
        }
        if (column >= look.selectedFrom && column < look.selectedTo) {
            bg = m_selection;
            if (cell.attributes & Reverse || cell.bg != 0) {
                fg = m_foreground;
            }
        }
        if (cell.attributes & Conceal) {
            fg = bg;
        }
        return std::pair(fg, bg);
    };
    const auto at = [&](int column) { return column < count ? look.cells[size_t(column)] : Cell{}; };
    const int last = qMax(count, look.selectedTo);
    for (int column = 0; column < last;) {
        const QColor bg = colors(at(column), column).second;
        int end = column + 1;
        while (end < last && colors(at(end), end).second == bg) {
            ++end;
        }
        if (bg != back) {
            painter.fillRect(column * w, 0, (end - column) * w, h, bg);
        }
        column = end;
    }
    // Letters that look the same go in one run.
    QList<quint32> glyphs;
    QList<QPointF> places;
    int style = -1;
    QColor pen;
    const auto flush = [&] {
        if (!glyphs.isEmpty()) {
            QGlyphRun run;
            run.setRawFont(m_raw[size_t(style)]);
            run.setGlyphIndexes(glyphs);
            run.setPositions(places);
            painter.setPen(pen);
            painter.drawGlyphRun({0, 0}, run);
            glyphs.clear();
            places.clear();
        }
    };
    for (int column = 0; column < count; ++column) {
        const Cell &cell = look.cells[size_t(column)];
        const QColor fg = colors(cell, column).first;
        const QRect where(column * w, 0, w * qMax(1, int(cell.width)), h);
        const int wanted = (cell.attributes & Bold ? 1 : 0) | (cell.attributes & Italic ? 2 : 0);
        if (cell.ch != 0 && cell.ch != ' ' && cell.width != 0) {
            quint32 glyph = 0;
            if (cell.ch < 0x10000 && cell.width == 1 && !(cell.ch >= 0x2500 && cell.ch < 0x25a0)) {
                const QChar letter = QChar(char16_t(cell.ch));
                int found = 1;
                if (!m_raw[size_t(wanted)].glyphIndexesForChars(&letter, 1, &glyph, &found) || found != 1) {
                    glyph = 0;
                }
            }
            if (glyph != 0) {
                if (wanted != style || fg != pen) {
                    flush();
                    style = wanted;
                    pen = fg;
                }
                glyphs.append(glyph);
                places.append(QPointF(where.x(), m_ascent));
            } else {
                drawCell(painter, cell, where, fg);
            }
        }
        const int underline = cell.attributes & UnderlineMask;
        const bool link = column >= look.linkFrom && column < look.linkTo;
        const int low = qMin(h - m_stroke, m_ascent + m_stroke);
        if (underline == Underline || underline == DoubleUnderline || link) {
            painter.fillRect(where.x(), low, w, m_stroke, fg);
        }
        if (underline == DoubleUnderline) {
            painter.fillRect(where.x(), qMin(h - m_stroke, low + 2 * m_stroke), w, m_stroke, fg);
        } else if (underline == CurlyUnderline) {
            QPainterPath wave;
            const double middle = qMin(double(h - 1.5 * m_stroke), low + m_stroke * 0.5), high = 1.2 * m_stroke;
            wave.moveTo(where.x(), middle);
            wave.quadTo(where.x() + w * 0.25, middle - 2 * high, where.x() + w * 0.5, middle);
            wave.quadTo(where.x() + w * 0.75, middle + 2 * high, where.x() + w, middle);
            painter.strokePath(wave, QPen(fg, m_stroke));
        }
        if (cell.attributes & Strike) {
            painter.fillRect(where.x(), m_ascent * 2 / 3, w, m_stroke, fg);
        }
    }
    flush();
    if (look.cursor >= 0) {
        int column = look.cursor;
        if (column > 0 && at(column).width == 0) {
            --column;
        }
        const Cell cell = at(column);
        const QRect where(column * w, 0, w * qMax(1, int(cell.width)), h);
        const int thick = qMax(1, qRound(m_ratio * 2));
        if (!look.preedit.isEmpty()) {
            const int length = qMin(image.width(), int(std::ceil(QFontMetricsF(m_fonts[0]).horizontalAdvance(look.preedit))));
            const QRect all(qMin(where.x(), image.width() - length), 0, length, h);
            painter.fillRect(all, m_selection);
            painter.setPen(m_foreground);
            painter.setFont(m_fonts[0]);
            painter.drawText(QPointF(all.x(), m_ascent), look.preedit);
            painter.fillRect(all.x(), h - m_stroke, length, m_stroke, m_foreground);
        } else if (look.cursorShape == 1) {
            painter.fillRect(where, m_cursorColor);
            if (cell.ch != 0 && !(cell.attributes & Conceal)) {
                drawCell(painter, cell, where, m_background);
            }
        } else if (look.cursorShape == 2) {
            painter.fillRect(where.x(), h - thick, where.width(), thick, m_cursorColor);
        } else if (look.cursorShape == 3) {
            painter.fillRect(where.x(), 0, thick, h, m_cursorColor);
        } else if (look.cursorShape == 4) {
            const int line = qMax(1, qRound(m_ratio));
            painter.setPen(QPen(m_cursorColor, line, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(QRectF(where).adjusted(line / 2.0, line / 2.0, -line / 2.0, -line / 2.0));
        }
    }
    return image;
}

/// A character that needs more than a glyph of the font: another font, several code points, lines.
void Screen::drawCell(QPainter &painter, const Cell &cell, const QRect &where, const QColor &color) const
{
    if (cell.ch >= 0x2500 && cell.ch < 0x25a0 && drawBox(painter, cell.ch, where, color)) {
        return;
    }
    const QFont &font = m_fonts[size_t((cell.attributes & Bold ? 1 : 0) | (cell.attributes & Italic ? 2 : 0))];
    const QString text = m_session->text(cell);
    painter.save();
    painter.setClipRect(where, Qt::IntersectClip);
    painter.setFont(font);
    painter.setPen(color);
    const double width = QFontMetricsF(font, painter.device()).horizontalAdvance(text);
    if (width > where.width() + 0.5) { // smaller rather than cut off
        const double by = where.width() / width;
        painter.translate(where.x(), m_ascent * (1 + by) / 2);
        painter.scale(by, by);
        painter.drawText(QPointF(0, 0), text);
    } else {
        painter.drawText(QPointF(where.x() + (where.width() - width) / 2, m_ascent), text);
    }
    painter.restore();
}

/// Lines and blocks meet without gaps only when they are drawn to the size of the cell.
bool Screen::drawBox(QPainter &painter, quint32 ch, const QRect &r, const QColor &color) const
{
    const int w = r.width(), h = r.height(), x = r.x();
    const auto fill = [&](int left, int top, int right, int bottom) { painter.fillRect(x + left, top, right - left, bottom - top, color); };
    const auto eighth = [](int size, int n) { return qRound(size * n / 8.0); };
    if (ch >= 0x2580) {
        if (ch == 0x2580) {
            fill(0, 0, w, eighth(h, 4));
        } else if (ch <= 0x2588) {
            fill(0, h - eighth(h, int(ch) - 0x2580), w, h);
        } else if (ch <= 0x258f) {
            fill(0, 0, qMax(1, eighth(w, 0x2590 - int(ch))), h);
        } else if (ch == 0x2590) {
            fill(eighth(w, 4), 0, w, h);
        } else if (ch <= 0x2593) {
            QColor shade = color;
            shade.setAlphaF(0.25f * float(ch - 0x2590));
            painter.fillRect(r, shade);
        } else if (ch == 0x2594) {
            fill(0, 0, w, qMax(1, eighth(h, 1)));
        } else if (ch == 0x2595) {
            fill(w - qMax(1, eighth(w, 1)), 0, w, h);
        } else {
            // Quarters: upper left 1, upper right 2, lower left 4, lower right 8
            static const int quarters[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
            const int set = quarters[ch - 0x2596], middle = w / 2, half = h / 2;
            for (int i = 0; i < 4; ++i) {
                if (set & 1 << i) {
                    fill(i & 1 ? middle : 0, i & 2 ? half : 0, i & 1 ? w : middle, i & 2 ? h : half);
                }
            }
        }
        return true;
    }
    const int light = m_stroke, heavy = 2 * light + (light == 1 ? 1 : 0);
    if (ch >= 0x256d && ch <= 0x2570) { // round corners
        const double left = (w - light) / 2 + light / 2.0, top = (h - light) / 2 + light / 2.0, radius = qMin(w, h) / 2.0;
        const int across = ch == 0x256d || ch == 0x2570 ? 1 : -1, down = ch == 0x256d || ch == 0x256e ? 1 : -1;
        QPainterPath path;
        path.moveTo(x + left, down > 0 ? h : 0);
        path.lineTo(x + left, top + down * radius);
        path.quadTo(x + left, top, x + left + across * radius, top);
        path.lineTo(x + (across > 0 ? w : 0), top);
        painter.strokePath(path, QPen(color, light, Qt::SolidLine, Qt::FlatCap));
        return true;
    }
    const char *arms = kBoxes[ch - 0x2500];
    const int up = arms[0] - '0', right = arms[1] - '0', down = arms[2] - '0', left = arms[3] - '0';
    if (up + right + down + left == 0) {
        return false;
    }
    // A double line is two light ones with a gap as wide as they are.
    const auto thick = [&](int weight) { return weight == 3 ? 3 * light : weight == 2 ? heavy : weight == 1 ? light : 0; };
    const int vertical = qMax(thick(up), thick(down)), horizontal = qMax(thick(left), thick(right));
    const auto begin = [](int size, int thickness) { return (size - thickness) / 2; };
    const bool doubled = up == 3 || down == 3 || left == 3 || right == 3;
    if (!doubled) {
        const int vx = begin(w, vertical), hy = begin(h, horizontal);
        if (up) { fill(begin(w, thick(up)), 0, begin(w, thick(up)) + thick(up), hy + horizontal + (horizontal ? 0 : (h + 1) / 2 - hy)); }
        if (down) { fill(begin(w, thick(down)), horizontal ? hy : h / 2, begin(w, thick(down)) + thick(down), h); }
        if (left) { fill(0, begin(h, thick(left)), vertical ? vx + vertical : (w + 1) / 2, begin(h, thick(left)) + thick(left)); }
        if (right) { fill(vertical ? vx : w / 2, begin(h, thick(right)), w, begin(h, thick(right)) + thick(right)); }
        return true;
    }
    // Both lines of a double one end at the nearer or the farther line across, so that corners stay open inside.
    const int vx = begin(w, vertical), hy = begin(h, horizontal), vr = vx + vertical, hb = hy + horizontal;
    const auto stroke = [&](bool upright, bool before, int weight, bool sideA, bool sideB, int across) {
        // before: the arm towards the beginning; sideA, sideB: whether there are arms on the left or upper, right or lower side
        const int size = upright ? h : w, from = upright ? hy : vx, to = upright ? hb : vr;
        const int start = upright ? begin(w, thick(weight)) : begin(h, thick(weight));
        const auto line = [&](int offset, bool arm) {
            // Inside a double line across, where an arm leaves on this side, stop at its nearer line.
            const bool stop = across == 3 && arm;
            const bool open = across == 0;
            const int a = before ? 0 : open ? size / 2 : stop ? to - light : from;
            const int b = before ? (open ? (size + 1) / 2 : stop ? from + light : to) : size;
            upright ? fill(start + offset, a, start + offset + light, b) : fill(a, start + offset, b, start + offset + light);
        };
        if (weight == 3) {
            line(0, sideA);
            line(2 * light, sideB);
        } else {
            line(0, sideA || sideB);
        }
    };
    const int acrossH = qMax(left, right), acrossV = qMax(up, down);
    if (up) { stroke(true, true, up, left, right, acrossH); }
    if (down) { stroke(true, false, down, left, right, acrossH); }
    if (left) { stroke(false, true, left, up, down, acrossV); }
    if (right) { stroke(false, false, right, up, down, acrossV); }
    return true;
}

QSGNode *Screen::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    auto *ground = static_cast<Ground *>(old);
    if (!ground) {
        ground = new Ground;
        ground->back = window()->createRectangleNode();
        ground->appendChildNode(ground->back);
    }
    ground->back->setRect(boundingRect());
    ground->back->setColor(color(0, false));
    std::vector<Ground::Shown> before = std::move(ground->shown);
    ground->shown.clear();
    ground->shown.resize(m_rows.size());
    // First whatever is there already, wherever it was
    for (size_t i = 0; i < m_rows.size(); ++i) {
        for (const int way : {0, 1, -1, 2, 3}) {
            const size_t at = size_t(int(i) + way);
            if (int(i) + way >= 0 && at < before.size() && before[at].node && before[at].row == m_rows[i]) {
                ground->shown[i] = std::move(before[at]);
                before[at] = {};
                break;
            }
        }
    }
    size_t spare = 0;
    for (size_t i = 0; i < m_rows.size(); ++i) {
        Ground::Shown &shown = ground->shown[i];
        if (!shown.node) {
            while (spare < before.size() && !before[spare].node) {
                ++spare;
            }
            if (spare < before.size()) {
                shown.node = std::exchange(before[spare].node, nullptr);
            } else {
                shown.node = window()->createImageNode();
                shown.node->setFiltering(QSGTexture::Nearest);
            }
            shown.row = m_rows[i];
            std::unique_ptr<QSGTexture> texture(window()->createTextureFromImage(shown.row->image, QQuickWindow::TextureIsOpaque));
            shown.node->setTexture(texture.get());
            if (!shown.node->parent()) {
                ground->appendChildNode(shown.node); // only now: the software renderer looks at the texture at once
            }
            shown.texture = std::move(texture);
        }
        const QSizeF size = QSizeF(shown.row->image.size()) / m_ratio;
        shown.node->setRect(QRectF(m_shift + QPointF(0, double(i) * m_cell.height() / m_ratio), size));
    }
    for (Ground::Shown &left : before) {
        if (left.node) {
            ground->removeChildNode(left.node);
            delete left.node;
        }
    }
    return ground;
}
} // namespace tdxterm
