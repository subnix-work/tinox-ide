// Changing the text at one or several cursors.
#include "view.h"
#include "structure.h"

#include <QClipboard>
#include <QSet>
#include <QGuiApplication>

#include <algorithm>
#include <utility>

namespace tdxtext
{
namespace
{
constexpr qsizetype reach = 20000; // lines to look for an opening bracket in
const QString openers = QStringLiteral("([{");
const QString closers = QStringLiteral(")]}");
const QString quotes = QStringLiteral("\"'`");

bool isWord(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }
} // namespace

QString oneKindOfLineEnd(QString text) { return text.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n')); }

/// Replaces one piece of text and leaves one cursor, behind it.
bool TextView::edit(Position from, Position to, const QString &text)
{
    if (!m_document || m_readOnly || (from == to && text.isEmpty())) {
        return false;
    }
    m_document->begin(carets());
    const Position end = m_document->replace(from, to, text);
    m_document->end(end);
    moveTo(end, false);
    return true;
}

void TextView::apply(QList<Change> changes, bool typing)
{
    const Carets before = carets();
    // From the last one to the first, so that the places of those to come stay valid.
    QList<qsizetype> order(changes.size());
    for (qsizetype i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&changes](qsizetype a, qsizetype b) { return changes.at(a).from < changes.at(b).from; });
    for (qsizetype i = 1; i < order.size(); ++i) { // two words to delete may share letters
        Change &change = changes[order.at(i)];
        change.from = qMax(change.from, changes.at(order.at(i - 1)).to);
        change.to = qMax(change.to, change.from);
    }
    Carets after(changes.size());
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(before, typing);
    for (qsizetype i = order.size() - 1; i >= 0; --i) {
        const Change &change = changes.at(order.at(i));
        const Position end = m_document->replace(change.from, change.to, change.text);
        for (qsizetype n = i + 1; n < order.size(); ++n) {
            Caret &caret = after[order.at(n)];
            caret.cursor = moved(caret.cursor, change.from, change.to, end, false);
            caret.anchor = moved(caret.anchor, change.from, change.to, end, false);
        }
        const QStringView text(change.text);
        Caret &caret = after[order.at(i)];
        caret.cursor = tdxtext::after(change.from, text.chopped(change.wraps ? 1 : change.tail));
        caret.anchor = change.wraps ? tdxtext::after(change.from, text.left(1)) : caret.cursor;
    }
    m_document->end(after);
    m_editing = mine;
    setCarets(after);
}

void TextView::eachCaret(const std::function<Change(const Caret &)> &change, bool typing)
{
    if (!m_document || m_readOnly) {
        return;
    }
    QList<Change> changes;
    const Carets all = carets();
    for (const Caret &caret : all) {
        changes.append(change(caret));
    }
    if (std::any_of(changes.cbegin(), changes.cend(), [](const Change &one) { return one.from != one.to || !one.text.isEmpty(); })) {
        apply(changes, typing && std::all_of(all.cbegin(), all.cend(), [](const Caret &caret) { return caret.empty(); }));
    }
}

void TextView::insertText(const QString &text, bool typing)
{
    eachCaret([&text](const Caret &caret) { return Change{caret.first(), caret.last(), text}; }, typing);
}

void TextView::undo()
{
    if (canUndo() && !m_readOnly) {
        const bool mine = std::exchange(m_editing, true);
        const Carets carets = m_document->undo();
        m_editing = mine;
        setCarets(carets);
    }
}

void TextView::redo()
{
    if (canRedo() && !m_readOnly) {
        const bool mine = std::exchange(m_editing, true);
        const Carets carets = m_document->redo();
        m_editing = mine;
        setCarets(carets);
    }
}

// ---- clipboard

/// What the cursors have selected, from top to bottom, one line each.
QString TextView::selectedText() const
{
    Carets all = carets();
    std::sort(all.begin(), all.end(), [](const Caret &a, const Caret &b) { return a.first() < b.first(); });
    QStringList parts;
    for (const Caret &caret : std::as_const(all)) {
        if (!caret.empty()) {
            parts << buffer().text(caret.first(), caret.last());
        }
    }
    return parts.join(QLatin1Char('\n'));
}

void TextView::copy()
{
    if (m_document && selectedCount() > 0) {
        QGuiApplication::clipboard()->setText(selectedText());
    }
}

void TextView::cut()
{
    if (m_document && selectedCount() > 0) {
        copy();
        insertText({}, false);
    }
}

void TextView::paste() { paste(false); }

void TextView::paste(bool primary)
{
    if (!m_document) {
        return;
    }
    const QString text = oneKindOfLineEnd(QGuiApplication::clipboard()->text(primary ? QClipboard::Selection : QClipboard::Clipboard));
    const QStringList lines = text.split(QLatin1Char('\n'));
    if (m_more.isEmpty() || lines.size() != m_more.size() + 1) {
        insertText(text, false);
        return;
    }
    // One line for each cursor, as they were copied.
    Carets sorted = carets();
    std::sort(sorted.begin(), sorted.end(), [](const Caret &a, const Caret &b) { return a.first() < b.first(); });
    eachCaret([&](const Caret &caret) { return Change{caret.first(), caret.last(), lines.at(sorted.indexOf(caret))}; });
}

// ---- typing

void TextView::type(const QString &text)
{
    if (text.size() != 1) {
        insertText(text, true);
        return;
    }
    eachCaret([this, c = text.at(0)](const Caret &caret) { return typed(caret, c); }, true);
    if (!m_readOnly) {
        suggest();
    }
}

TextView::Change TextView::typed(const Caret &caret, QChar c)
{
    const Change plain{caret.first(), caret.last(), c};
    const Language &language = m_document->language();
    const QString &line = buffer().line(caret.cursor.line);
    const qsizetype column = caret.cursor.column;
    const QChar next = column < line.size() ? line.at(column) : QChar();
    if (m_closeBrackets) {
        const qsizetype kind = openers.indexOf(c);
        const bool quote = quotes.contains(c) && !language.isPlain();
        if (!caret.empty() && (kind >= 0 || quote)) {
            return {caret.first(), caret.last(), c + buffer().text(caret.first(), caret.last()) + (quote ? c : closers.at(kind)), 0, true};
        }
        if (caret.empty() && next == c && (closers.contains(c) || quote)) {
            return {caret.cursor, {caret.cursor.line, column + 1}, c}; // it is there already
        }
        const bool free = next.isNull() || next.isSpace() || closers.contains(next) || next == QLatin1Char(',') || next == QLatin1Char(';');
        if (caret.empty() && free && kind >= 0) {
            return {caret.cursor, caret.cursor, QString(c) + closers.at(kind), 1};
        }
        if (caret.empty() && free && quote && (column == 0 || (!isWord(line.at(column - 1)) && line.at(column - 1) != c && line.at(column - 1) != QLatin1Char('\\')))) {
            return {caret.cursor, caret.cursor, QString(2, c), 1};
        }
    }
    // A closing bracket at the beginning of a line goes below the line with the opening one.
    if (caret.empty() && !language.isPlain() && closers.contains(c) && blanks(line) >= column && !m_document->stateAt(caret.cursor.line)) {
        if (const auto open = openerOf(*m_document, caret.cursor, c, reach); open && open->line != caret.cursor.line) {
            const QString &above = buffer().line(open->line);
            const QString indentation = above.left(blanks(above));
            if (line.left(column) != indentation) {
                return {{caret.cursor.line, 0}, caret.cursor, indentation + c};
            }
        }
    }
    return plain;
}

/// The new line begins as this one does, and further in after an opening bracket.
TextView::Change TextView::newLine(const Caret &caret)
{
    const Position from = caret.first();
    const QString left = buffer().line(from.line).left(from.column);
    const QString indentation = left.left(blanks(left));
    Change change{from, caret.last(), QLatin1Char('\n') + indentation};
    const Language &language = m_document->language();
    if (language.isPlain() || left.size() > longest) {
        return change;
    }
    const QStringView words = QStringView(left).mid(indentation.size());
    if (language.isComment(language.read(left, m_document->stateAt(from.line), nullptr))) {
        if (language.blockComment().first == QLatin1String("/*")) { // the stars go on
            change.text += words.startsWith(QLatin1String("/*")) ? QStringLiteral(" * ") : words.startsWith(QLatin1Char('*')) ? QStringLiteral("* ") : QString();
        }
        return change;
    }
    const qsizetype open = openIn(*m_document, from.line, from.column);
    if (open < 0 && !language.indentsAfter(left)) {
        return change;
    }
    change.text += m_useSpaces ? QString(m_tabWidth, QLatin1Char(' ')) : QStringLiteral("\t");
    const Position to = caret.last();
    const QStringView right = QStringView(buffer().line(to.line)).mid(to.column);
    if (open >= 0 && right.trimmed().startsWith(closers.at(openers.indexOf(left.at(open))))) {
        const QString last = QLatin1Char('\n') + indentation;
        change.to.column += blanks(right);
        change.text += last;
        change.tail = last.size();
    }
    return change;
}

TextView::Change TextView::tab(const Caret &caret) const
{
    if (!m_useSpaces) {
        return {caret.first(), caret.last(), QStringLiteral("\t")};
    }
    const Position place = caret.first();
    int column = 0;
    const QString line = buffer().line(place.line).left(place.column);
    for (const QChar c : line) {
        column += c == QLatin1Char('\t') ? m_tabWidth - column % m_tabWidth : 1;
    }
    return {place, caret.last(), QString(m_tabWidth - column % m_tabWidth, QLatin1Char(' '))};
}

TextView::Change TextView::backspace(const Caret &caret, bool word) const
{
    if (!caret.empty()) {
        return {caret.first(), caret.last(), {}};
    }
    Change change{word ? stepWord(caret.cursor, false) : step(caret.cursor, false), caret.cursor, {}};
    const QString &line = buffer().line(caret.cursor.line);
    const qsizetype column = caret.cursor.column;
    if (m_closeBrackets && !word && column > 0 && column < line.size()) { // both of an empty pair
        const qsizetype kind = openers.indexOf(line.at(column - 1));
        if ((kind >= 0 && line.at(column) == closers.at(kind)) || (quotes.contains(line.at(column)) && line.at(column - 1) == line.at(column))) {
            ++change.to.column;
        }
    }
    return change;
}

bool TextView::editKey(QKeyEvent *event)
{
    const bool control = event->modifiers() & Qt::ControlModifier;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    switch (event->key()) {
    case Qt::Key_Backspace:
        eachCaret([&](const Caret &caret) { return backspace(caret, control); }, !control);
        return true;
    case Qt::Key_Delete:
        if (shift && selectedCount() > 0) {
            cut();
        } else {
            eachCaret([&](const Caret &caret) { return Change{caret.first(), !caret.empty() ? caret.last() : control ? stepWord(caret.cursor, true) : step(caret.cursor, true), {}}; });
        }
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (control) {
            return false;
        }
        eachCaret([this](const Caret &caret) { return newLine(caret); }, true);
        return true;
    case Qt::Key_Tab: {
        if (control) {
            return false;
        }
        const Carets all = carets();
        if (std::any_of(all.cbegin(), all.cend(), [](const Caret &caret) { return caret.cursor.line != caret.anchor.line; })) {
            indent(true);
        } else {
            eachCaret([this](const Caret &caret) { return tab(caret); }, true);
        }
        return true;
    }
    case Qt::Key_Backtab:
        if (control) {
            return false;
        }
        indent(false);
        return true;
    case Qt::Key_Insert:
        if (shift) {
            paste();
        } else if (control) {
            copy();
        }
        return shift || control;
    default:
        return false;
    }
}

// ---- commands for whole lines

/// The lines with cursors or selections, from top to bottom. One whose beginning only ends a selection is not meant.
QList<TextView::Lines> TextView::touched() const
{
    QList<Lines> all;
    for (const Caret &caret : carets()) {
        const Position to = caret.last();
        all.append({caret.first().line, to.line > caret.first().line && to.column == 0 ? to.line - 1 : to.line});
    }
    std::sort(all.begin(), all.end(), [](const Lines &a, const Lines &b) { return a.first < b.first; });
    QList<Lines> out;
    for (const Lines &lines : std::as_const(all)) {
        if (!out.isEmpty() && lines.first <= out.last().last + 1) {
            out.last().last = qMax(out.last().last, lines.last);
        } else {
            out.append(lines);
        }
    }
    return out;
}

void TextView::around(const std::function<void(const std::function<void(Position, Position, const QString &)> &)> &work)
{
    Carets now = carets();
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(now);
    work([&](Position from, Position to, const QString &text) {
        const bool behind = from == to && from.column == buffer().line(from.line).size(); // what is added to a line
        const Position end = m_document->replace(from, to, text);
        for (Caret &caret : now) {
            for (Position *place : {&caret.cursor, &caret.anchor}) {
                *place = moved(*place, from, to, end, behind || place->column == 0); // the beginning of a line stays one
            }
        }
    });
    m_document->end(now);
    m_editing = mine;
    setCarets(now);
}

void TextView::indent(bool more)
{
    const QString unit = m_useSpaces ? QString(m_tabWidth, QLatin1Char(' ')) : QStringLiteral("\t");
    const QList<Lines> all = touched();
    around([&](const auto &replace) {
        for (const Lines &lines : all) {
            for (qsizetype i = lines.first; i <= lines.last; ++i) {
                const QString line = buffer().line(i);
                if (more) {
                    replace({i, 0}, {i, 0}, line.isEmpty() ? QString() : unit);
                    continue;
                }
                qsizetype gone = 0;
                while (gone < line.size() && gone < m_tabWidth && line.at(gone) == QLatin1Char(' ')) {
                    ++gone;
                }
                replace({i, 0}, {i, gone == 0 && line.startsWith(QLatin1Char('\t')) ? 1 : gone}, {});
            }
        }
    });
}

/// Turns lines into comments, or back if they all are.
void TextView::comment()
{
    const QString mark = m_document->language().lineComment();
    const auto [open, close] = m_document->language().blockComment();
    if (mark.isEmpty() && open.isEmpty()) {
        return;
    }
    const QString before = mark.isEmpty() ? open : mark;
    QList<qsizetype> lines;
    qsizetype column = -1;
    bool all = true;
    for (const Lines &some : touched()) {
        for (qsizetype i = some.first; i <= some.last; ++i) {
            const QString &line = buffer().line(i);
            const qsizetype start = blanks(line);
            if (start == line.size()) {
                continue;
            }
            lines << i;
            column = column < 0 ? start : qMin(column, start);
            all = all && QStringView(line).mid(start).startsWith(before) && (!mark.isEmpty() || QStringView(line).trimmed().endsWith(close));
        }
    }
    around([&](const auto &replace) {
        for (const qsizetype i : std::as_const(lines)) {
            const QString line = buffer().line(i);
            qsizetype end = line.size();
            if (!all) {
                if (mark.isEmpty()) {
                    replace({i, end}, {i, end}, QLatin1Char(' ') + close);
                }
                replace({i, column}, {i, column}, before + QLatin1Char(' '));
                continue;
            }
            const qsizetype start = blanks(line);
            if (mark.isEmpty()) {
                const qsizetype last = line.lastIndexOf(close);
                replace({i, last > 0 && line.at(last - 1) == QLatin1Char(' ') && last - 1 >= start + before.size() ? last - 1 : last}, {i, last + close.size()}, {});
                end = buffer().line(i).size();
            }
            const qsizetype text = start + before.size();
            replace({i, start}, {i, text < end && line.at(text) == QLatin1Char(' ') ? text + 1 : text}, {});
        }
    });
}

void TextView::moveLines(bool up)
{
    const QList<Lines> all = touched();
    if (up ? all.first().first == 0 : all.last().last == buffer().lineCount() - 1) {
        return;
    }
    Carets now = carets();
    const Carets before = now;
    for (Caret &caret : now) {
        for (Position *place : {&caret.cursor, &caret.anchor}) {
            place->line += up ? -1 : 1;
        }
    }
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(before);
    for (const Lines &lines : all) { // the line next to them goes to their other side
        const qsizetype other = up ? lines.first - 1 : lines.last + 1;
        const QString text = buffer().line(other);
        if (up) {
            const Position end{lines.last, buffer().line(lines.last).size()};
            m_document->replace(end, end, QLatin1Char('\n') + text);
            m_document->replace({other, 0}, {other + 1, 0}, {});
        } else {
            m_document->replace({lines.last, buffer().line(lines.last).size()}, {other, text.size()}, {});
            m_document->replace({lines.first, 0}, {lines.first, 0}, text + QLatin1Char('\n'));
        }
    }
    for (Caret &caret : now) { // a selection may have ended at the very end
        caret = {buffer().clamp(caret.cursor), buffer().clamp(caret.anchor)};
    }
    m_document->end(now);
    m_editing = mine;
    setCarets(now);
}

void TextView::duplicate()
{
    const QList<Lines> all = touched();
    Carets now = carets();
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(now);
    for (qsizetype i = all.size() - 1; i >= 0; --i) {
        const Position from{all.at(i).first, 0};
        const QString text = buffer().text(from, {all.at(i).last, buffer().line(all.at(i).last).size()}) + QLatin1Char('\n');
        const Position end = m_document->replace(from, from, text);
        for (Caret &caret : now) {
            caret = {moved(caret.cursor, from, from, end, false), moved(caret.anchor, from, from, end, false)};
        }
    }
    m_document->end(now);
    m_editing = mine;
    setCarets(now);
}

void TextView::deleteLines()
{
    const QList<Lines> all = touched();
    around([&](const auto &replace) {
        for (qsizetype i = all.size() - 1; i >= 0; --i) {
            const auto [first, last] = all.at(i);
            if (last + 1 < buffer().lineCount()) {
                replace({first, 0}, {last + 1, 0}, {});
            } else if (first > 0) {
                replace({first - 1, buffer().line(first - 1).size()}, buffer().end(), {});
            } else {
                replace({0, 0}, buffer().end(), {});
            }
        }
    });
    Carets now = carets();
    for (Caret &caret : now) {
        caret.anchor = caret.cursor;
    }
    setCarets(now);
}

void TextView::joinLines()
{
    const QList<Lines> all = touched();
    around([&](const auto &replace) {
        for (qsizetype i = all.size() - 1; i >= 0; --i) {
            const auto [first, last] = all.at(i);
            for (qsizetype line = qMin(qMax(last, first + 1), buffer().lineCount() - 1) - 1; line >= first; --line) {
                const QString &above = buffer().line(line);
                const QString &below = buffer().line(line + 1);
                qsizetype end = above.size();
                while (end > 0 && above.at(end - 1).isSpace()) {
                    --end;
                }
                const qsizetype start = blanks(below);
                const QString between = end > 0 && start < below.size() ? QStringLiteral(" ") : QString();
                replace({line, end}, {line + 1, start}, between);
            }
        }
    });
}

void TextView::changeCase(bool upper)
{
    Carets now = carets();
    for (Caret &caret : now) {
        if (caret.empty()) {
            Position from, to;
            word(caret.cursor, from, to);
            caret = {to, from};
        }
    }
    setCarets(now);
    now = carets();
    std::sort(now.begin(), now.end(), [](const Caret &a, const Caret &b) { return a.first() < b.first(); });
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(now);
    for (qsizetype i = now.size() - 1; i >= 0; --i) {
        const Position from = now.at(i).first();
        const Position to = now.at(i).last();
        const QString text = buffer().text(from, to);
        const QString other = upper ? text.toUpper() : text.toLower();
        const Position end = other == text ? to : m_document->replace(from, to, other);
        for (qsizetype n = i + 1; n < now.size(); ++n) { // "ß" becomes two letters
            now[n] = {moved(now.at(n).cursor, from, to, end, false), moved(now.at(n).anchor, from, to, end, false)};
        }
        now[i] = {end, from};
    }
    m_document->end(now);
    m_editing = mine;
    setCarets(now);
}

QList<Position> TextView::bookmarks() const
{
    QList<Position> out;
    for (const qsizetype line : m_document->notes().marks(Mark::Bookmark)) {
        // The cursor somewhere in such a line counts as being there.
        out << (line == m_cursor.line ? m_cursor : Position{line, 0});
    }
    return out;
}

void TextView::nextProblem(bool forward)
{
    QList<Position> places;
    for (const Diagnostic &one : m_document->notes().diagnostics()) {
        places << one.range.from;
    }
    if (!places.isEmpty()) {
        nextMark(places, forward);
        hoverAt(m_cursor, false);
    }
}

// ---- commands by name

bool TextView::run(const QString &command)
{
    static const QHash<QString, void (*)(TextView *)> commands{
        {QStringLiteral("undo"), [](TextView *view) { view->undo(); }},
        {QStringLiteral("redo"), [](TextView *view) { view->redo(); }},
        {QStringLiteral("cut"), [](TextView *view) { view->cut(); }},
        {QStringLiteral("copy"), [](TextView *view) { view->copy(); }},
        {QStringLiteral("paste"), [](TextView *view) { view->paste(); }},
        {QStringLiteral("selectAll"), [](TextView *view) { view->selectAll(); }},
        {QStringLiteral("indent"), [](TextView *view) { view->indent(true); }},
        {QStringLiteral("unindent"), [](TextView *view) { view->indent(false); }},
        {QStringLiteral("comment"), [](TextView *view) { view->comment(); }},
        {QStringLiteral("lineUp"), [](TextView *view) { view->moveLines(true); }},
        {QStringLiteral("lineDown"), [](TextView *view) { view->moveLines(false); }},
        {QStringLiteral("duplicate"), [](TextView *view) { view->duplicate(); }},
        {QStringLiteral("deleteLine"), [](TextView *view) { view->deleteLines(); }},
        {QStringLiteral("join"), [](TextView *view) { view->joinLines(); }},
        {QStringLiteral("upper"), [](TextView *view) { view->changeCase(true); }},
        {QStringLiteral("lower"), [](TextView *view) { view->changeCase(false); }},
        {QStringLiteral("caretAbove"), [](TextView *view) { view->addCaret(-1); }},
        {QStringLiteral("caretBelow"), [](TextView *view) { view->addCaret(1); }},
        {QStringLiteral("nextMatch"), [](TextView *view) { view->nextMatch(); }},
        {QStringLiteral("allMatches"), [](TextView *view) { view->allMatches(); }},
        {QStringLiteral("bracket"), [](TextView *view) {
            if (const auto pair = pairAt(*view->m_document, view->m_cursor, view->buffer().lineCount())) {
                const bool atOpen = view->m_cursor == pair->open || view->m_cursor == Position{pair->open.line, pair->open.column + 1};
                view->moveTo(atOpen ? pair->close : pair->open, false);
            }
        }},
        {QStringLiteral("fold"), [](TextView *view) { view->fold(int(view->foldNear(view->m_cursor.line)) + 1); }},
        {QStringLiteral("foldAll"), [](TextView *view) { view->foldAll(); }},
        {QStringLiteral("unfoldAll"), [](TextView *view) { view->unfoldAll(); }},
        {QStringLiteral("complete"), [](TextView *view) { view->askCompletion(QStringLiteral("user")); }},
        {QStringLiteral("hover"), [](TextView *view) { view->hoverAt(view->m_cursor, false); }},
        {QStringLiteral("bookmark"), [](TextView *view) { view->m_document->notes().toggleMark(Mark::Bookmark, view->m_cursor.line); }},
        {QStringLiteral("nextBookmark"), [](TextView *view) { view->nextMark(view->bookmarks(), true); }},
        {QStringLiteral("previousBookmark"), [](TextView *view) { view->nextMark(view->bookmarks(), false); }},
        {QStringLiteral("nextProblem"), [](TextView *view) { view->nextProblem(true); }},
        {QStringLiteral("previousProblem"), [](TextView *view) { view->nextProblem(false); }},
    };
    const auto found = commands.value(command);
    static const QSet<QString> harmless{QStringLiteral("copy"), QStringLiteral("selectAll"), QStringLiteral("caretAbove"), QStringLiteral("caretBelow"), QStringLiteral("nextMatch"), QStringLiteral("allMatches"), QStringLiteral("bracket"), QStringLiteral("fold"), QStringLiteral("foldAll"), QStringLiteral("unfoldAll"), QStringLiteral("bookmark"), QStringLiteral("nextBookmark"), QStringLiteral("previousBookmark"), QStringLiteral("nextProblem"), QStringLiteral("previousProblem"), QStringLiteral("hover")};
    if (found && m_document && (!m_readOnly || harmless.contains(command))) {
        found(this);
    }
    return found;
}

bool TextView::commandKey(QKeyEvent *event)
{
    struct Key { int key; Qt::KeyboardModifiers held; const char *command; };
    static const auto control = Qt::ControlModifier;
    static const auto shift = Qt::ShiftModifier;
    static const auto alt = Qt::AltModifier;
    static const Key keys[] = {
        {Qt::Key_Up, alt, "lineUp"}, {Qt::Key_Down, alt, "lineDown"},
        {Qt::Key_Up, control | shift, "lineUp"}, {Qt::Key_Down, control | shift, "lineDown"},
        {Qt::Key_Up, control | alt, "caretAbove"}, {Qt::Key_Down, control | alt, "caretBelow"},
        {Qt::Key_D, control, "nextMatch"}, {Qt::Key_D, control | shift, "duplicate"},
        {Qt::Key_L, control | shift, "allMatches"}, {Qt::Key_K, control | shift, "deleteLine"},
        {Qt::Key_J, control, "join"}, {Qt::Key_M, control, "bracket"}, {Qt::Key_Period, control, "fold"},
        {Qt::Key_B, control, "bookmark"}, {Qt::Key_F2, {}, "nextBookmark"}, {Qt::Key_F2, shift, "previousBookmark"},
        {Qt::Key_F8, {}, "nextProblem"}, {Qt::Key_F8, shift, "previousProblem"}, {Qt::Key_I, control, "hover"},
        // The key beside Return on a German keyboard, and the slash with and without Shift
        {Qt::Key_NumberSign, control, "comment"}, {Qt::Key_Slash, control, "comment"}, {Qt::Key_Slash, control | shift, "comment"},
    };
    const auto held = event->modifiers() & (control | shift | alt | Qt::MetaModifier);
    for (const Key &key : keys) {
        if (key.key == event->key() && key.held == held) {
            return run(QLatin1String(key.command));
        }
    }
    return false;
}

bool TextView::moveKey(QKeyEvent *event)
{
    const bool control = event->modifiers() & Qt::ControlModifier;
    const bool select = event->modifiers() & Qt::ShiftModifier;
    const int page = qMax(1, int(QQuickItem::height() / m_row) - 1);
    if (event->modifiers() & (Qt::AltModifier | Qt::MetaModifier)) {
        return false;
    }
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right: {
        const bool forward = event->key() == Qt::Key_Right;
        moveEach(select, [&](const Caret &caret, qreal &) {
            if (!select && !control && !caret.empty()) {
                return forward ? caret.last() : caret.first();
            }
            return control ? stepWord(caret.cursor, forward) : step(caret.cursor, forward);
        });
        return true;
    }
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const int rows = event->key() == Qt::Key_Down ? 1 : -1;
        if (control) {
            scrollBy(rows * m_row);
        } else {
            moveRows(rows, select);
        }
        return true;
    }
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        if (control) {
            return false; // changes the tab
        }
        moveRows(event->key() == Qt::Key_PageDown ? page : -page, select);
        return true;
    case Qt::Key_Home:
        moveEach(select, [&](const Caret &caret, qreal &) {
            const qsizetype text = blanks(buffer().line(caret.cursor.line));
            return control ? Position{0, 0} : Position{caret.cursor.line, caret.cursor.column == text ? 0 : text};
        });
        return true;
    case Qt::Key_End:
        moveEach(select, [&](const Caret &caret, qreal &) { return control ? buffer().end() : Position{caret.cursor.line, buffer().line(caret.cursor.line).size()}; });
        return true;
    default:
        return false;
    }
}
} // namespace tdxtext
