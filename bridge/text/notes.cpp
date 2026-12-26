#include "notes.h"

#include <algorithm>

namespace tdxtext
{
void Notes::setDiagnostics(const QString &owner, const QList<Diagnostic> &list)
{
    if (list.isEmpty()) {
        m_diagnostics.remove(owner);
    } else {
        m_diagnostics.insert(owner, list);
    }
    Q_EMIT changed();
}

QList<Diagnostic> Notes::diagnostics() const
{
    QList<Diagnostic> all;
    for (const QList<Diagnostic> &list : m_diagnostics) {
        all += list;
    }
    std::stable_sort(all.begin(), all.end(), [](const Diagnostic &a, const Diagnostic &b) { return a.severity < b.severity; });
    return all;
}

QList<Diagnostic> Notes::diagnosticsAt(Position at) const
{
    QList<Diagnostic> found = diagnostics();
    found.removeIf([at](const Diagnostic &one) {
        const Position end = one.range.from == one.range.to ? Position{one.range.to.line, one.range.to.column + 1} : one.range.to;
        return at < one.range.from || at > end;
    });
    return found;
}

void Notes::setColors(const QList<Range> &ranges, const QStringList &names)
{
    m_colors.all = ranges;
    m_names = names;
    Q_EMIT changed();
}

QList<Range> Notes::colorsIn(qsizetype line) const
{
    const auto &all = m_colors.all;
    auto one = std::lower_bound(all.cbegin(), all.cend(), line, [](const Range &range, qsizetype wanted) { return range.to.line < wanted; });
    QList<Range> out;
    for (; one != all.cend() && one->from.line <= line; ++one) {
        out.append(*one);
    }
    return out;
}

void Notes::setHints(const QList<InlineHint> &hints)
{
    m_hints = hints;
    Q_EMIT changed();
}

QList<InlineHint> Notes::hintsIn(qsizetype line) const
{
    auto one = std::lower_bound(m_hints.cbegin(), m_hints.cend(), line, [](const InlineHint &hint, qsizetype wanted) { return hint.place.from.line < wanted; });
    QList<InlineHint> out;
    for (; one != m_hints.cend() && one->place.from.line == line; ++one) {
        out.append(*one);
    }
    return out;
}

void Notes::setMarks(Mark mark, const QList<qsizetype> &lines)
{
    QList<qsizetype> sorted = lines;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    m_marks.insert(mark, sorted);
    Q_EMIT changed();
}

QList<qsizetype> Notes::marks(Mark mark) const { return m_marks.value(mark); }

bool Notes::hasMark(Mark mark, qsizetype line) const
{
    const auto found = m_marks.constFind(mark);
    return found != m_marks.cend() && std::binary_search(found->cbegin(), found->cend(), line);
}

void Notes::toggleMark(Mark mark, qsizetype line)
{
    QList<qsizetype> lines = marks(mark);
    if (lines.removeAll(line) == 0) {
        lines << line;
    }
    setMarks(mark, lines);
}

bool Notes::hasMarks() const
{
    return !m_diagnostics.isEmpty() || std::any_of(m_marks.cbegin(), m_marks.cend(), [](const QList<qsizetype> &lines) { return !lines.isEmpty(); });
}

void Notes::setChanges(const QList<Range> &changes)
{
    m_changes.all = changes;
    Q_EMIT changed();
}

void Notes::setTracking(bool on)
{
    m_tracking = on;
    setChanges({});
}

void Notes::track(Position from, Position to, Position end, const QString &text)
{
    if (from == to && text.isEmpty()) {
        return;
    }
    // Lines that begin behind this one are new; what follows stays as it was.
    const bool whole = from.column == 0 && from == to && text.endsWith(QLatin1Char('\n'));
    const bool behind = from == to && text.startsWith(QLatin1Char('\n'));
    const ChangeKind kind = whole || behind ? ChangeKind::Added : ChangeKind::Changed;
    Range made{{behind ? from.line + 1 : from.line, 0}, {whole ? end.line - 1 : end.line, 0}, int(kind)};
    QList<Range> kept;
    for (const Range &old : std::as_const(m_changes.all)) {
        if (old.value == int(ChangeKind::Added) && old.from <= made.from && made.to <= old.to) {
            return; // what is new stays new
        }
        if (old.to.line + (old.value == made.value) < made.from.line || made.to.line + (old.value == made.value) < old.from.line) {
            kept.append(old);
            continue;
        }
        made = {qMin(old.from, made.from), qMax(old.to, made.to), old.value == made.value ? old.value : int(ChangeKind::Changed)};
    }
    kept.append(made);
    std::sort(kept.begin(), kept.end(), [](const Range &a, const Range &b) { return a.from < b.from; });
    m_changes.all = kept;
}

void Notes::edited(Position from, Position to, Position end, const QString &text)
{
    for (auto list = m_diagnostics.begin(); list != m_diagnostics.end(); ++list) {
        for (Diagnostic &one : *list) {
            one.range.follow(from, to, end);
        }
        list->removeIf([](const Diagnostic &one) { return one.range.isGone(); });
    }
    m_diagnostics.removeIf([](const auto &list) { return list.value().isEmpty(); });
    m_colors.edited(from, to, end, true);
    for (InlineHint &hint : m_hints) {
        hint.place.follow(from, to, end);
    }
    for (QList<qsizetype> &lines : m_marks) {
        QList<qsizetype> now;
        for (const qsizetype line : std::as_const(lines)) {
            const Position start{line, 0};
            const bool gone = text.isEmpty() && from <= start && Position{line + 1, 0} <= to; // the whole line
            // Pressing Return at the beginning of a line pushes it down.
            const qsizetype place = moved(start, from, to, end, false).line;
            if (!gone && (now.isEmpty() || now.last() != place)) {
                now << place;
            }
        }
        lines = now;
    }
    m_changes.edited(from, to, end, false);
    for (Range &change : m_changes.all) { // whole lines
        change.from.column = change.to.column = 0;
    }
    if (m_tracking) {
        track(from, to, end, text);
    }
}

void Notes::clear()
{
    m_diagnostics.clear();
    m_colors.all.clear();
    m_hints.clear();
    m_marks.clear();
    m_changes.all.clear();
    Q_EMIT changed();
}

void Notes::saved()
{
    if (m_tracking && !m_changes.all.isEmpty()) {
        setChanges({});
    }
}
} // namespace tdxtext
