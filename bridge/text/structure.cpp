#include "structure.h"

#include <QHash>

namespace tdxtext
{
namespace
{
constexpr qsizetype tooLong = 20000; // such a line is data, and reading it again and again takes time
constexpr qsizetype foldReach = 50000;
const QString openers = QStringLiteral("([{");
const QString closers = QStringLiteral(")]}");

struct Bracket { qsizetype column; QChar sign; };

QList<Bracket> brackets(Document &document, qsizetype number)
{
    QList<Bracket> out;
    const QString &line = document.buffer().line(number);
    if (line.size() > tooLong) {
        return out;
    }
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (openers.contains(c) || closers.contains(c)) {
            out.append({i, c});
        }
    }
    if (!out.isEmpty()) {
        const QList<Span> spans = document.spans(number);
        out.removeIf([&spans](const Bracket &bracket) {
            return std::any_of(spans.cbegin(), spans.cend(), [&bracket](const Span &span) {
                return (span.style == Style::Comment || span.style == Style::String) && bracket.column >= span.start && bracket.column < span.start + span.length;
            });
        });
    }
    return out;
}

/// The counterpart of a bracket, going from `at` (which itself does not count) in one direction.
std::optional<Position> counterpart(Document &document, Position at, QChar own, QChar other, bool forward, qsizetype reach)
{
    int depth = 1;
    const qsizetype count = document.buffer().lineCount();
    for (qsizetype i = 0; i <= reach; ++i) {
        const qsizetype line = forward ? at.line + i : at.line - i;
        if (line < 0 || line >= count) {
            break;
        }
        const QList<Bracket> found = brackets(document, line);
        for (qsizetype n = 0; n < found.size(); ++n) {
            const Bracket &bracket = found.at(forward ? n : found.size() - 1 - n);
            if (i == 0 && (forward ? bracket.column <= at.column : bracket.column >= at.column)) {
                continue;
            }
            depth += bracket.sign == own ? 1 : bracket.sign == other ? -1 : 0;
            if (depth == 0) {
                return Position{line, bracket.column};
            }
        }
    }
    return {};
}

/// How far a line is indented, or -1 if there is nothing in it.
qsizetype depthOf(const QString &line, int tabWidth)
{
    qsizetype depth = 0;
    for (const QChar c : line) {
        if (c == QLatin1Char('\t')) {
            depth += tabWidth - depth % tabWidth;
        } else if (c == QLatin1Char(' ')) {
            ++depth;
        } else {
            return depth;
        }
    }
    return -1;
}

qsizetype indentedEnd(const Buffer &text, qsizetype line, int tabWidth)
{
    const qsizetype depth = depthOf(text.line(line), tabWidth);
    qsizetype end = line;
    for (qsizetype i = line + 1; depth >= 0 && i < text.lineCount() && i <= line + foldReach; ++i) {
        const qsizetype other = depthOf(text.line(i), tabWidth);
        if (other >= 0 && other <= depth) {
            break;
        }
        end = other < 0 ? end : i;
    }
    return end;
}
} // namespace

qsizetype blanks(QStringView line)
{
    qsizetype count = 0;
    while (count < line.size() && (line.at(count) == QLatin1Char(' ') || line.at(count) == QLatin1Char('\t'))) {
        ++count;
    }
    return count;
}

std::optional<Pair> pairAt(Document &document, Position at, qsizetype reach)
{
    const QList<Bracket> found = brackets(document, at.line);
    for (const qsizetype column : {at.column, at.column - 1}) {
        for (const Bracket &bracket : found) {
            if (bracket.column != column) {
                continue;
            }
            const Position here{at.line, column};
            const qsizetype opens = openers.indexOf(bracket.sign);
            if (opens >= 0) {
                if (const auto close = counterpart(document, here, bracket.sign, closers.at(opens), true, reach)) {
                    return Pair{here, *close};
                }
            } else if (const auto open = counterpart(document, here, bracket.sign, openers.at(closers.indexOf(bracket.sign)), false, reach)) {
                return Pair{*open, here};
            }
        }
    }
    return {};
}

std::optional<Position> openerOf(Document &document, Position at, QChar close, qsizetype reach)
{
    const qsizetype kind = closers.indexOf(close);
    return kind < 0 ? std::nullopt : counterpart(document, at, close, openers.at(kind), false, reach);
}

qsizetype openIn(Document &document, qsizetype line, qsizetype column)
{
    QList<Bracket> open;
    const QList<Bracket> found = brackets(document, line);
    for (const Bracket &bracket : found) {
        if (bracket.column >= column) {
            break;
        }
        if (openers.contains(bracket.sign)) {
            open.append(bracket);
        } else if (!open.isEmpty()) {
            open.removeLast();
        }
    }
    return open.isEmpty() ? -1 : open.last().column;
}

bool canFold(Document &document, qsizetype line, int tabWidth)
{
    const Buffer &text = document.buffer();
    if (line + 1 >= text.lineCount()) {
        return false;
    }
    if (const qsizetype open = openIn(document, line, tooLong); open >= 0) {
        const QChar close = closers.at(openers.indexOf(text.line(line).at(open)));
        if (!QStringView(text.line(line + 1)).trimmed().startsWith(close)) {
            return true;
        }
    }
    const qsizetype depth = depthOf(text.line(line), tabWidth);
    for (qsizetype i = line + 1; depth >= 0 && i < text.lineCount() && i < line + 50; ++i) {
        if (const qsizetype other = depthOf(text.line(i), tabWidth); other >= 0) {
            return other > depth;
        }
    }
    return false;
}

qsizetype foldEnd(Document &document, qsizetype line, int tabWidth)
{
    const qsizetype open = openIn(document, line, tooLong);
    if (open >= 0) {
        const QChar sign = document.buffer().line(line).at(open);
        if (const auto close = counterpart(document, {line, open}, sign, closers.at(openers.indexOf(sign)), true, foldReach)) {
            return qMax(line, close->line - 1);
        }
    }
    return indentedEnd(document.buffer(), line, tabWidth);
}

QList<QPair<qsizetype, qsizetype>> folds(Document &document, int tabWidth)
{
    const Buffer &text = document.buffer();
    struct Open { QChar sign; qsizetype line; };
    QList<Open> open;
    QHash<qsizetype, qsizetype> ends;
    for (qsizetype i = 0; i < text.lineCount(); ++i) {
        const QList<Bracket> found = brackets(document, i);
        for (const Bracket &bracket : found) {
            if (openers.contains(bracket.sign)) {
                open.append({bracket.sign, i});
                continue;
            }
            const QChar wanted = openers.at(closers.indexOf(bracket.sign));
            const auto last = std::find_if(open.crbegin(), open.crend(), [wanted](const Open &one) { return one.sign == wanted; });
            if (last != open.crend()) {
                const qsizetype index = open.crend() - last - 1;
                if (i > open.at(index).line && !ends.contains(open.at(index).line)) { // the innermost one, which is closed first
                    ends.insert(open.at(index).line, i - 1);
                }
                open.resize(index);
            }
        }
    }
    QList<QPair<qsizetype, qsizetype>> out;
    for (qsizetype i = 0; i < text.lineCount(); ++i) {
        qsizetype end = ends.value(i, i);
        if (end <= i && canFold(document, i, tabWidth)) {
            end = indentedEnd(text, i, tabWidth);
        }
        if (end > i) {
            out.append({i, end});
        }
    }
    return out;
}
} // namespace tdxtext
