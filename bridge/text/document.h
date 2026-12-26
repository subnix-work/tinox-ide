// A text with its history and colours; knows nothing about files or how it is shown.
#pragma once

#include "buffer.h"
#include "language.h"
#include "notes.h"
#include "ranges.h"

#include <QObject>

namespace tdxtext
{
/// A cursor and the other end of its selection.
struct Caret {
    Position cursor, anchor;
    Position first() const { return qMin(cursor, anchor); }
    Position last() const { return qMax(cursor, anchor); }
    bool empty() const { return cursor == anchor; }
    bool operator==(const Caret &) const = default;
};
using Carets = QList<Caret>; // the main one first

class Document : public QObject
{
    Q_OBJECT
public:
    explicit Document(QObject *parent = nullptr);

    const Buffer &buffer() const { return m_buffer; }
    /// Replaces everything and forgets the history.
    void reset(const Buffer &buffer);

    /// Changes between begin() and end() are undone together. `typing` lets a further one of its kind join in.
    void begin(const Carets &before, bool typing = false);
    void end(const Carets &after);
    void begin(Position cursor, bool typing = false) { begin(Carets{{cursor, cursor}}, typing); }
    void end(Position cursor) { end(Carets{{cursor, cursor}}); }
    /// Replaces the text between two places; returns the place after the new text.
    Position replace(Position from, Position to, const QString &text);

    bool canUndo() const { return m_done > 0; }
    bool canRedo() const { return m_done < m_history.size(); }
    /// Both return where the cursors belong.
    Carets undo();
    Carets redo();

    bool isModified() const { return m_done != m_clean; }
    /// The text as it is now, or was at `revision`, is what the file contains.
    void setClean(quint64 revision);
    /// It has no counterpart on the disk.
    void setDirty();
    /// Grows with every change.
    quint64 revision() const { return m_revision; }

    void setLanguage(std::shared_ptr<const Language> language);
    const Language &language() const { return *m_language; }
    QList<Span> spans(qsizetype line);
    /// What a line begins in.
    Language::State stateAt(qsizetype line);

    /// Diagnostics, marks and the like.
    Notes &notes() { return m_notes; }

    /// Where a view was; kept here while another document is shown.
    struct ViewState { Position cursor, anchor; Carets more; Ranges folds; qsizetype top = 0; double offset = 0; double left = 0; } view;

Q_SIGNALS:
    /// The text between two places was replaced by `text`, which now ends at `end`. Sent for every single
    /// edit, also when undoing; each one's places belong to the text after the one before.
    void edited(Position from, Position to, Position end, const QString &text);
    /// All edits of a group are done.
    void committed();
    void wasReset();
    void stateChanged();
    void languageChanged();

private:
    struct Edit { Position at; QString removed; QString inserted; };
    struct Group { QList<Edit> edits; Carets before; Carets after; quint64 revision; bool typing; };
    bool join(Group &last) const;
    Position apply(Position from, Position to, const QString &text, QString *removed);

    Buffer m_buffer;
    Notes m_notes{this};
    QList<Group> m_history;
    qsizetype m_done = 0;
    qsizetype m_clean = 0; // -1: no state in the history is
    int m_depth = 0;
    Group m_open;
    bool m_joins = false; // the last group may take further typing
    quint64 m_revision = 1;
    quint64 m_base = 1; // revision of the text before the first group
    std::shared_ptr<const Language> m_language;
    QList<Language::State> m_states; // state at the beginning of each line read so far
};
} // namespace tdxtext
