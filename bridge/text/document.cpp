#include "document.h"

#include <algorithm>

namespace tdxtext
{
namespace
{
constexpr qsizetype farAway = 200000; // lines to read at once for the colours; beyond, begin afresh
} // namespace

Document::Document(QObject *parent) : QObject(parent), m_language(Language::all().first()) {}

void Document::reset(const Buffer &buffer)
{
    m_buffer = buffer;
    m_history.clear();
    m_done = m_clean = 0;
    m_joins = false;
    m_base = ++m_revision;
    m_states.clear();
    m_notes.clear();
    Q_EMIT wasReset();
    Q_EMIT stateChanged();
}

Position Document::apply(Position from, Position to, const QString &text, QString *removed)
{
    const QString old = from == to ? QString() : m_buffer.remove(from, to);
    if (removed) {
        *removed = old;
    }
    const Position end = text.isEmpty() ? from : m_buffer.insert(from, text);
    if (m_states.size() > from.line + 1) {
        m_states.resize(from.line + 1);
    }
    m_notes.edited(from, to, end, text);
    Q_EMIT edited(from, to, end, text);
    return end;
}

void Document::begin(const Carets &before, bool typing)
{
    if (m_depth++ == 0) {
        m_open = Group{{}, before, before, 0, typing};
    }
}

Position Document::replace(Position from, Position to, const QString &text)
{
    Q_ASSERT(m_depth > 0);
    if (from == to && text.isEmpty()) {
        return from;
    }
    QString removed;
    const Position end = apply(from, to, text, &removed);
    m_open.edits.append({from, removed, text});
    return end;
}

/// Whether the open group continues the last one, which then takes it in.
bool Document::join(Group &last) const
{
    const qsizetype count = m_open.edits.size();
    if (!last.typing || last.edits.size() != count || last.after != m_open.before || (count > 1 && count != m_open.before.size())) {
        return false;
    }
    const auto typed = [](const Edit &edit) { return edit.removed.isEmpty() && !edit.inserted.contains(QLatin1Char('\n')); };
    const auto erased = [count](const Edit &edit) { return edit.inserted.isEmpty() && (count == 1 || !edit.removed.contains(QLatin1Char('\n'))); };
    const QString &old = last.edits.constFirst().inserted;
    const QString &now = m_open.edits.constFirst().inserted;
    if (std::all_of(m_open.edits.cbegin(), m_open.edits.cend(), typed) && !old.isEmpty() && !(old.back().isSpace() && !now.at(0).isSpace())) {
        // Several cursors that have not moved in between type on where they were.
        if (count == 1 && after(last.edits.constFirst().at, old) != m_open.edits.constFirst().at) {
            return false;
        }
        for (qsizetype i = 0; i < count; ++i) {
            last.edits[i].inserted += m_open.edits.at(i).inserted;
        }
        return true;
    }
    if (std::all_of(m_open.edits.cbegin(), m_open.edits.cend(), erased) && std::all_of(last.edits.cbegin(), last.edits.cend(), erased)) { // Backspace
        const Edit &edit = m_open.edits.constFirst();
        if (count == 1 && after(edit.at, edit.removed) != last.edits.constFirst().at) {
            return false;
        }
        for (qsizetype i = 0; i < count; ++i) {
            const QString &removed = m_open.edits.at(i).removed;
            last.edits[i].removed.prepend(removed);
            last.edits[i].at = count == 1 ? edit.at : Position{last.edits.at(i).at.line, last.edits.at(i).at.column - removed.size()};
        }
        return true;
    }
    return false;
}

void Document::end(const Carets &after)
{
    if (--m_depth > 0 || m_open.edits.isEmpty()) {
        return;
    }
    m_open.after = after;
    m_open.revision = ++m_revision;
    if (m_clean > m_done) {
        m_clean = -1;
    }
    m_history.resize(m_done);
    if (m_joins && m_open.typing && m_done > 0 && m_done != m_clean && join(m_history.last())) {
        m_history.last().after = after;
        m_history.last().revision = m_revision;
    } else {
        m_history.append(m_open);
        ++m_done;
    }
    m_joins = m_open.typing;
    Q_EMIT committed();
    Q_EMIT stateChanged();
}

Carets Document::undo()
{
    if (!canUndo() || m_depth > 0) {
        return {};
    }
    const Group &group = m_history.at(--m_done);
    for (auto edit = group.edits.crbegin(); edit != group.edits.crend(); ++edit) {
        apply(edit->at, after(edit->at, edit->inserted), edit->removed, nullptr);
    }
    m_joins = false;
    ++m_revision;
    const Carets carets = group.before;
    if (!isModified()) {
        m_notes.saved();
    }
    Q_EMIT committed();
    Q_EMIT stateChanged();
    return carets;
}

Carets Document::redo()
{
    if (!canRedo() || m_depth > 0) {
        return {};
    }
    const Group &group = m_history.at(m_done++);
    for (const Edit &edit : group.edits) {
        apply(edit.at, after(edit.at, edit.removed), edit.inserted, nullptr);
    }
    m_joins = false;
    ++m_revision;
    const Carets carets = group.after;
    if (!isModified()) {
        m_notes.saved();
    }
    Q_EMIT committed();
    Q_EMIT stateChanged();
    return carets;
}

void Document::setClean(quint64 revision)
{
    m_joins = false;
    m_clean = -1;
    if (revision == m_revision) {
        m_clean = m_done;
        m_notes.saved();
    } else if (revision == m_base) {
        m_clean = 0;
    } else {
        for (qsizetype i = 0; i < m_history.size(); ++i) {
            if (m_history.at(i).revision == revision) {
                m_clean = i + 1;
            }
        }
    }
    Q_EMIT stateChanged();
}

void Document::setDirty()
{
    m_joins = false;
    m_clean = -1;
    Q_EMIT stateChanged();
}

void Document::setLanguage(std::shared_ptr<const Language> language)
{
    m_language = std::move(language);
    m_states.clear();
    Q_EMIT languageChanged();
}

Language::State Document::stateAt(qsizetype line)
{
    if (m_states.isEmpty()) {
        m_states.append(0);
    }
    if (line - m_states.size() > farAway) {
        // Reading everything up to here would be noticeable; a comment that began long before is missed.
        Language::State state = 0;
        for (qsizetype i = qMax<qsizetype>(0, line - 1000); i < line; ++i) {
            state = m_language->read(m_buffer.line(i), state, nullptr);
        }
        return state;
    }
    while (m_states.size() <= line) {
        m_states.append(m_language->read(m_buffer.line(m_states.size() - 1), m_states.last(), nullptr));
    }
    return m_states.at(line);
}

QList<Span> Document::spans(qsizetype line)
{
    QList<Span> out;
    m_language->read(m_buffer.line(line), stateAt(line), &out);
    return out;
}
} // namespace tdxtext
