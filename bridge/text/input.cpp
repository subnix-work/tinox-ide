// Keyboard, input methods and mouse.
#include "view.h"

#include <QClipboard>
#include <QCursor>
#include <QGuiApplication>
#include <QInputMethod>
#include <QStyleHints>

namespace tdxtext
{
void TextView::keyPressEvent(QKeyEvent *event)
{
    event->accept();
    if (!m_document) {
        event->ignore();
    } else if (assistKey(event)) {
    } else if (event->matches(QKeySequence::Undo)) {
        undo();
    } else if (event->matches(QKeySequence::Redo) || (event->key() == Qt::Key_Y && event->modifiers() == Qt::ControlModifier)) {
        redo();
    } else if (event->matches(QKeySequence::Cut)) {
        cut();
    } else if (event->matches(QKeySequence::Copy)) {
        copy();
    } else if (event->matches(QKeySequence::Paste)) {
        paste();
    } else if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
    } else if (event->key() == Qt::Key_Escape && !m_more.isEmpty()) {
        setCarets({carets().first()});
    } else if (commandKey(event)) {
    } else if (event->key() == Qt::Key_Menu) {
        Q_EMIT menu(m_cursorRectangle.x(), m_cursorRectangle.bottom());
    } else if (!moveKey(event) && !editKey(event)) {
        const QString text = event->text();
        const auto held = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        if (!text.isEmpty() && !held && (text.at(0).isPrint() || text.at(0).isSurrogate())) {
            type(text);
        } else {
            event->ignore();
        }
    }
}

void TextView::inputMethodEvent(QInputMethodEvent *event)
{
    if (!m_document || m_readOnly) {
        event->ignore();
        return;
    }
    m_preedit.clear();
    if (event->replacementLength() > 0) {
        const Position from = buffer().clamp({m_cursor.line, m_cursor.column + event->replacementStart()});
        edit(from, buffer().clamp({m_cursor.line, from.column + event->replacementLength()}), oneKindOfLineEnd(event->commitString()));
    } else if (!event->commitString().isEmpty()) {
        insertText(oneKindOfLineEnd(event->commitString()), true);
    }
    if (!event->preeditString().isEmpty()) {
        insertText({}, false); // it takes the place of what is selected
    }
    m_preedit = event->preeditString();
    m_preeditCursor = int(m_preedit.size());
    m_preeditFormats.clear();
    for (const QInputMethodEvent::Attribute &attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor) {
            m_preeditCursor = qBound(0, attribute.start, int(m_preedit.size()));
        } else if (attribute.type == QInputMethodEvent::TextFormat && attribute.length > 0) {
            m_preeditFormats.append({attribute.start, attribute.length, qvariant_cast<QTextFormat>(attribute.value).toCharFormat()});
        }
    }
    m_laid.remove(m_cursor.line);
    reveal();
    event->accept();
}

QVariant TextView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (!m_document) {
        return query == Qt::ImEnabled ? QVariant(false) : QVariant();
    }
    switch (query) {
    case Qt::ImEnabled: return !m_readOnly;
    case Qt::ImHints: return int(Qt::ImhMultiLine | Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
    case Qt::ImCursorRectangle: return m_cursorRectangle;
    case Qt::ImFont: return m_font;
    case Qt::ImCursorPosition: return int(m_cursor.column);
    case Qt::ImAnchorPosition: return int(m_anchor.line == m_cursor.line ? m_anchor.column : m_cursor.column);
    case Qt::ImSurroundingText: return buffer().line(m_cursor.line).left(longest);
    case Qt::ImCurrentSelection: return selectedWords();
    default: return QQuickItem::inputMethodQuery(query);
    }
}

void TextView::focusInEvent(QFocusEvent *event)
{
    QQuickPaintedItem::focusInEvent(event);
    update();
}

void TextView::focusOutEvent(QFocusEvent *event)
{
    if (!m_preedit.isEmpty()) {
        QGuiApplication::inputMethod()->commit();
    }
    closeList();
    hideTip();
    QQuickPaintedItem::focusOutEvent(event);
    update();
}

// ---- mouse

void TextView::mousePressEvent(QMouseEvent *event)
{
    forceActiveFocus(Qt::MouseFocusReason);
    if (!m_document) {
        return;
    }
    if (!m_preedit.isEmpty()) {
        QGuiApplication::inputMethod()->commit();
    }
    m_mouse = event->position();
    m_rest.stop();
    closeList();
    hideTip();
    const Position place = at(m_mouse);
    if (event->button() == Qt::RightButton) {
        if (m_cursor == m_anchor || place < first() || place > last()) {
            moveTo(place, false);
        }
        Q_EMIT menu(m_mouse.x(), m_mouse.y());
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        moveTo(place, false);
        paste(true);
        return;
    }
    qreal top = 0;
    const qsizetype line = lineAt(m_mouse.y(), &top);
    if (m_mouse.x() < marksWidth()) {
        Q_EMIT markClicked(int(line));
        return;
    }
    const bool number = m_mouse.x() < margin() - 8 - (m_folding ? m_row * 0.6 : 0);
    if ((m_folding && !number && m_mouse.x() < margin() - 4) || (next(line) != line + 1 && foldBox(line, top).contains(m_mouse))) {
        fold(int(line) + 1);
        return;
    }
    const auto held = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    if (!number && (held == (Qt::ControlModifier | Qt::AltModifier) || held == Qt::AltModifier)) {
        toggleCaret(place);
        return;
    }
    if (!number && held == Qt::ControlModifier) {
        Q_EMIT followed(int(place.line), int(place.column));
        return;
    }
    m_dragging = true;
    m_drag.start();
    const bool third = m_clicks.isValid() && m_clicks.elapsed() < QGuiApplication::styleHints()->mouseDoubleClickInterval() && (m_mouse - m_clickedAt).manhattanLength() < 6;
    m_clicks.invalidate();
    if (third || number) { // the third click, or one on the line numbers
        m_unit = Unit::Line;
        m_from = {place.line, 0};
        m_to = place.line + 1 < buffer().lineCount() ? Position{place.line + 1, 0} : buffer().end();
        grow(place);
        return;
    }
    if (held == (Qt::ShiftModifier | Qt::AltModifier)) {
        m_unit = Unit::Block;
        m_from = place;
        m_blockX = m_mouse.x() - textLeft();
        moveTo(place, false);
        return;
    }
    m_unit = Unit::Character;
    moveTo(place, event->modifiers() & Qt::ShiftModifier);
}

void TextView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!m_document || event->button() != Qt::LeftButton) {
        return;
    }
    m_clicks.start();
    m_clickedAt = event->position();
    m_dragging = true;
    m_unit = Unit::Word;
    word(at(event->position()), m_from, m_to);
    grow(at(event->position()));
}

void TextView::mouseMoveEvent(QMouseEvent *event)
{
    m_mouse = event->position();
    if (m_dragging && m_document) {
        grow(at(m_mouse));
    }
}

void TextView::mouseReleaseEvent(QMouseEvent *)
{
    m_drag.stop();
    if (m_dragging && m_document && (m_cursor != m_anchor || !m_more.isEmpty()) && QGuiApplication::clipboard()->supportsSelection()) {
        QGuiApplication::clipboard()->setText(selectedText(), QClipboard::Selection);
    }
    m_dragging = false;
}

void TextView::hoverMoveEvent(QHoverEvent *event)
{
    if ((event->position() - m_pointer).manhattanLength() < 3) {
        return;
    }
    m_pointer = event->position();
    setCursor(m_pointer.x() < margin() - 2 ? Qt::ArrowCursor : Qt::IBeamCursor);
    // The way into the tip is no reason to close it.
    if (m_tip && m_tip->isVisible() && QRectF(m_tip->position(), m_tip->size()).adjusted(-m_row, -m_row * 1.5, m_row, m_row * 1.5).contains(m_pointer)) {
        return;
    }
    if (m_tipKind == Tip::Hover) {
        if (!m_byMouse) {
            return; // asked for with the keyboard: stays until the cursor moves
        }
        hideTip();
    }
    ++m_hover;
    m_rest.start();
}

void TextView::hoverLeaveEvent(QHoverEvent *)
{
    m_rest.stop();
    if (m_tipKind == Tip::Hover && m_byMouse) {
        hideTip();
    }
}

/// The mouse has come to rest.
void TextView::rest()
{
    if (!m_document || m_dragging || isCompleting() || m_tipKind != Tip::None) {
        return;
    }
    qreal top = 0;
    const qsizetype line = lineAt(m_pointer.y(), &top);
    const Laid &found = laid(line);
    if (m_pointer.y() > top + height(line)) {
        return; // below the text
    }
    if (m_pointer.x() < marksWidth()) { // everything about this line
        QList<Diagnostic> here = m_document->notes().diagnostics();
        here.removeIf([line](const Diagnostic &one) { return one.range.from.line != line; });
        if (!here.isEmpty()) {
            m_byMouse = true;
            m_tipAt = {line, 0};
            showTip(problems(here), Tip::Hover);
        }
        return;
    }
    const QTextLine row = found.layout->lineAt(qBound(0, int((m_pointer.y() - top) / m_row), found.rows - 1));
    const qreal x = m_pointer.x() - textLeft();
    if (!row.isValid() || m_pointer.x() < margin() || x > row.naturalTextWidth() + m_digit) {
        return;
    }
    const qsizetype column = unshown(line, row.xToCursor(x, QTextLine::CursorOnCharacter));
    hoverAt(buffer().clamp({line, column}), true);
}

void TextView::wheelEvent(QWheelEvent *event)
{
    const QPointF turned = event->angleDelta();
    if (event->modifiers() & Qt::ControlModifier) {
        // A touchpad sends many small steps.
        m_zoomed += turned.y();
        const int steps = int(m_zoomed / 120);
        m_zoomed -= steps * 120;
        if (steps != 0) {
            Q_EMIT zoom(steps);
        }
        return;
    }
    m_zoomed = 0;
    // Wayland tells pixels for wheels, too, but only few; phases come from fingers only.
    QPointF pixels = event->phase() == Qt::NoScrollPhase || event->pixelDelta().isNull() ? turned / 120 * 3 * m_row : QPointF(event->pixelDelta());
    if (event->modifiers() & Qt::ShiftModifier && pixels.x() == 0) {
        pixels = pixels.transposed();
    }
    m_left = m_wrap ? 0 : m_left - pixels.x();
    scrollBy(-pixels.y());
}
} // namespace tdxtext
