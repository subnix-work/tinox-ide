// The cursors: one main one, and any number of others that do the same.
#include "view.h"
#include "structure.h"

#include <QGuiApplication>
#include <QInputMethod>
#include <QTextBoundaryFinder>

#include <algorithm>

namespace tdxtext
{
namespace
{
constexpr qsizetype mostCarets = 5000;

int kind(QChar c) { return c.isSpace() ? 0 : c.isLetterOrNumber() || c == QLatin1Char('_') || c.isSurrogate() || c.isMark() ? 1 : 2; }
} // namespace

int TextView::cursorColumn() const
{
    if (!m_document) {
        return 1;
    }
    // As a person counts: a tab goes to the next stop, a character of two units is one.
    const QString &line = buffer().line(m_cursor.line);
    int column = 0;
    for (qsizetype i = 0; i < qMin(m_cursor.column, line.size()); ++i) {
        column += line.at(i) == QLatin1Char('\t') ? m_tabWidth - column % m_tabWidth : line.at(i).isLowSurrogate() ? 0 : 1;
    }
    return column + 1;
}

int TextView::selectedCount() const
{
    qsizetype count = 0;
    if (m_document) {
        for (const Caret &caret : carets()) {
            count += caret.empty() ? 0 : buffer().distance(caret.first(), caret.last());
        }
    }
    return int(count);
}

Carets TextView::more() const { return Carets(m_more.cbegin(), m_more.cend()); }

Carets TextView::carets() const { return Carets{{m_cursor, m_anchor}} + more(); }

/// Takes the cursors over without telling anyone.
void TextView::restore(Position cursor, Position anchor, const Carets &more)
{
    m_cursor = buffer().clamp(cursor);
    m_anchor = buffer().clamp(anchor);
    m_goal = -1;
    m_more.clear();
    for (const Caret &caret : more) {
        m_more.append(Extra{{buffer().clamp(caret.cursor), buffer().clamp(caret.anchor)}, -1});
    }
    unite();
}

void TextView::setCarets(const Carets &carets, bool showIt)
{
    if (!m_document || carets.isEmpty()) {
        return;
    }
    restore(carets.first().cursor, carets.first().anchor, carets.mid(1, mostCarets));
    if (showIt) {
        arrived();
    } else {
        settle();
        Q_EMIT cursorChanged();
    }
}

/// Cursors that have met become one.
void TextView::unite()
{
    if (m_more.isEmpty()) {
        return;
    }
    QList<Extra> kept;
    QList<Extra> sorted = m_more;
    std::sort(sorted.begin(), sorted.end(), [](const Extra &a, const Extra &b) { return a.first() < b.first(); });
    const auto meet = [](const Caret &a, const Caret &b) { return a.first() == b.first() || (a.first() < b.last() && b.first() < a.last()); };
    const Caret main{m_cursor, m_anchor};
    for (const Extra &extra : std::as_const(sorted)) {
        if (!meet(extra, main) && (kept.isEmpty() || !meet(extra, kept.last()))) {
            kept.append(extra);
        }
    }
    if (kept.size() == m_more.size()) {
        return; // in the order they were made
    }
    m_more = kept;
}

void TextView::arrived()
{
    for (qsizetype i = 0; i < m_more.size() && !m_hidden.isEmpty(); ++i) {
        show(m_more.at(i).cursor.line);
    }
    if (!m_editing) {
        assistMoved();
    }
    reveal();
    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle | Qt::ImCursorPosition | Qt::ImAnchorPosition | Qt::ImSurroundingText | Qt::ImCurrentSelection);
    Q_EMIT cursorChanged();
}

/// Moves the main cursor and gives up the others.
void TextView::moveTo(Position to, bool select, bool keepGoal)
{
    m_more.clear();
    m_cursor = buffer().clamp(to);
    if (!select) {
        m_anchor = m_cursor;
    }
    if (!keepGoal) {
        m_goal = -1;
    }
    arrived();
}

void TextView::moveEach(bool select, const std::function<Position(const Caret &, qreal &goal)> &to, bool keepGoal)
{
    const auto move = [&](Position &cursor, Position &anchor, qreal &goal) {
        cursor = buffer().clamp(to({cursor, anchor}, goal));
        anchor = select ? anchor : cursor;
        goal = keepGoal ? goal : -1;
    };
    move(m_cursor, m_anchor, m_goal);
    for (Extra &extra : m_more) {
        move(extra.cursor, extra.anchor, extra.goal);
    }
    unite();
    arrived();
}

/// Someone changes the text: whatever comes after stays with its text.
void TextView::follow(Position from, Position to, Position end)
{
    m_laid.clear();
    m_count.start();
    if (!m_folds.all.isEmpty()) {
        m_folds.edited(from, to, end, false);
        hide();
    }
    for (Range &field : m_fields) {
        const int number = field.value;
        field.follow(from, to, end, number == m_field);
        field.value = number;
    }
    if (to.line < m_top) {
        m_top += end.line - to.line;
    }
    if (m_editing) {
        return;
    }
    for (Position *place : {&m_cursor, &m_anchor}) {
        *place = moved(*place, from, to, end, false);
    }
    for (Extra &extra : m_more) {
        extra.cursor = moved(extra.cursor, from, to, end, false);
        extra.anchor = moved(extra.anchor, from, to, end, false);
    }
    unite();
}

void TextView::moveRows(int count, bool select)
{
    moveEach(select, [this, count](const Caret &caret, qreal &goal) { return rows(caret.cursor, count, goal); }, true);
}

/// The place some rows further down, or up; `goal` is where in the row the cursor would like to be.
Position TextView::rows(Position to, int rows, qreal &goal) const
{
    QTextLine row = laid(to.line).layout->lineForTextPosition(int(shown(to.line, to.column)));
    if (!row.isValid()) {
        return to;
    }
    if (goal < 0) {
        goal = row.cursorToX(int(shown(to.line, to.column)));
    }
    int number = row.lineNumber();
    for (; rows > 0; --rows) {
        if (number + 1 < laid(to.line).rows) {
            ++number;
        } else if (next(to.line) < buffer().lineCount()) {
            to.line = next(to.line);
            number = 0;
        } else {
            return {to.line, buffer().line(to.line).size()};
        }
    }
    for (; rows < 0; ++rows) {
        if (number > 0) {
            --number;
        } else if (to.line > 0) {
            to.line = previous(to.line);
            number = laid(to.line).rows - 1;
        } else {
            return {0, 0};
        }
    }
    row = laid(to.line).layout->lineAt(number);
    int column = row.xToCursor(goal);
    if (number + 1 < laid(to.line).rows && column == row.textStart() + row.textLength()) {
        --column; // belongs to the next row
    }
    to.column = unshown(to.line, column);
    return to;
}

Position TextView::step(Position from, bool forward) const
{
    const QString &line = buffer().line(from.line);
    if (forward) {
        if (from.column >= line.size()) {
            return from.line + 1 < buffer().lineCount() ? Position{from.line + 1, 0} : from;
        }
    } else if (from.column == 0) {
        return from.line > 0 ? Position{from.line - 1, buffer().line(from.line - 1).size()} : from;
    }
    // Only the surroundings: the line may be very long.
    const qsizetype start = qMax<qsizetype>(0, from.column - 64);
    const QString near = line.mid(start, 128);
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, near);
    finder.setPosition(from.column - start);
    const qsizetype next = forward ? finder.toNextBoundary() : finder.toPreviousBoundary();
    return {from.line, next < 0 ? from.column + (forward ? 1 : -1) : start + next};
}

Position TextView::stepWord(Position from, bool forward) const
{
    const QString &line = buffer().line(from.line);
    qsizetype column = from.column;
    if ((forward && column >= line.size()) || (!forward && column == 0)) {
        return step(from, forward);
    }
    if (forward) {
        for (const int what = kind(line.at(column)); column < line.size() && kind(line.at(column)) == what && what != 0;) {
            ++column;
        }
        while (column < line.size() && kind(line.at(column)) == 0) {
            ++column;
        }
    } else {
        while (column > 0 && kind(line.at(column - 1)) == 0) {
            --column;
        }
        if (column > 0) {
            for (const int what = kind(line.at(column - 1)); column > 0 && kind(line.at(column - 1)) == what;) {
                --column;
            }
        }
    }
    return {from.line, column};
}

void TextView::word(Position at, Position &from, Position &to) const
{
    const QString &line = buffer().line(at.line);
    from = to = at;
    if (line.isEmpty()) {
        return;
    }
    const int what = kind(line.at(qMin(at.column, line.size() - 1)));
    while (from.column > 0 && kind(line.at(from.column - 1)) == what) {
        --from.column;
    }
    while (to.column < line.size() && kind(line.at(to.column)) == what) {
        ++to.column;
    }
}

// Extends the selection with the mouse, by whole words or lines after a double or triple click.
void TextView::grow(Position to)
{
    if (m_unit == Unit::Block) {
        selectBlock(m_mouse);
        return;
    }
    Position from = to;
    if (m_unit == Unit::Word) {
        word(to, from, to);
    } else if (m_unit == Unit::Line) {
        from.column = 0;
        to = next(to.line) < buffer().lineCount() ? Position{next(to.line), 0} : buffer().end();
    }
    if (m_unit != Unit::Character) {
        m_anchor = from < m_from ? m_to : m_from;
        to = from < m_from ? from : qMax(to, m_to);
    }
    moveTo(to, true);
}

/// One cursor in each line between the place of the click and `to`, all from the one column to the other.
void TextView::selectBlock(QPointF to)
{
    qreal top = 0;
    const qsizetype end = lineAt(to.y(), &top);
    const qsizetype start = qMin(shownLine(m_from.line), buffer().lineCount() - 1);
    const qreal x = to.x() - textLeft();
    Carets block;
    for (qsizetype line = end; block.size() < mostCarets; line = end < start ? next(line) : previous(line)) {
        const QTextLine row = laid(line).layout->lineAt(0);
        const Caret caret{{line, row.isValid() ? unshown(line, row.xToCursor(x)) : 0}, {line, row.isValid() ? unshown(line, row.xToCursor(m_blockX)) : 0}};
        block.append(caret);
        if (line == start) {
            break;
        }
    }
    setCarets(block);
}

void TextView::select(Position from, Position to)
{
    m_more.clear();
    m_anchor = from;
    m_cursor = to;
    m_goal = -1;
    reveal(true);
    Q_EMIT cursorChanged();
}

void TextView::selectAll()
{
    if (m_document) {
        setCarets({{buffer().end(), {0, 0}}}, false); // the view stays where it is
    }
}

void TextView::goTo(int line)
{
    if (m_document) {
        const Position place = buffer().clamp({line - 1, 0});
        select(place, place);
    }
}

void TextView::toggleCaret(Position place)
{
    Carets all = carets();
    const auto there = std::find_if(all.cbegin(), all.cend(), [place](const Caret &caret) { return caret.first() <= place && place <= caret.last(); });
    if (there == all.cend()) {
        all.prepend({place, place});
    } else if (all.size() > 1) {
        all.erase(there);
    }
    setCarets(all);
}

void TextView::addCaret(int rows)
{
    Carets all = carets();
    // Beyond the outermost one, wherever the main one is.
    const auto [low, high] = std::minmax_element(all.cbegin(), all.cend(), [](const Caret &a, const Caret &b) { return a.cursor < b.cursor; });
    const Position from = rows < 0 ? low->cursor : high->cursor;
    qreal goal = m_goal;
    const Position to = this->rows(from, rows, goal);
    if (to.line == from.line) {
        return;
    }
    all.prepend({to, to});
    setCarets(all);
    m_goal = goal;
}

/// Selects the word at the cursor, or one more place with the text that is selected.
void TextView::nextMatch()
{
    if (m_cursor == m_anchor) {
        Position from, to;
        word(m_cursor, from, to);
        if (from != to && kind(buffer().line(from.line).at(from.column)) == 1) {
            Carets all = carets();
            all.first() = {to, from};
            setCarets(all);
        }
        return;
    }
    const QString wanted = selectedWords();
    if (wanted.isEmpty()) {
        return;
    }
    Carets all = carets();
    const Position from = last();
    const qsizetype count = buffer().lineCount();
    for (qsizetype i = 0; i <= count; ++i) {
        const qsizetype line = (from.line + i) % count;
        const QString &text = buffer().line(line);
        for (qsizetype at = text.indexOf(wanted, i == 0 ? from.column : 0); at >= 0; at = text.indexOf(wanted, at + wanted.size())) {
            const Caret found{{line, at + wanted.size()}, {line, at}};
            if (std::none_of(all.cbegin(), all.cend(), [&found](const Caret &caret) { return caret.first() < found.last() && found.first() < caret.last(); })) {
                all.prepend(found);
                setCarets(all);
                return;
            }
        }
    }
}

void TextView::allMatches()
{
    if (m_cursor == m_anchor) {
        nextMatch();
    }
    const QString wanted = selectedWords();
    if (wanted.isEmpty()) {
        return;
    }
    Carets all{{m_cursor, m_anchor}};
    for (qsizetype line = 0; line < buffer().lineCount(); ++line) {
        const QString &text = buffer().line(line);
        for (qsizetype at = text.indexOf(wanted); at >= 0 && all.size() < mostCarets; at = text.indexOf(wanted, at + wanted.size())) {
            if (Position{line, at} != first()) {
                all.append(Caret{{line, at + wanted.size()}, {line, at}});
            }
        }
    }
    setCarets(all, false);
}
} // namespace tdxtext
