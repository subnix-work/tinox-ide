// What others know about a text: diagnostics, colours and hints of a language server, marks of a debugger or
// a version control system. Everything stays with its text when that is edited, and all views show it.
#pragma once

#include "language.h"
#include "ranges.h"

#include <QHash>
#include <QObject>
#include <QStringList>

namespace tdxtext
{
enum class Severity { Error = 1, Warning, Information, Hint }; // as language servers count
struct Diagnostic {
    Range range;
    Severity severity = Severity::Error;
    QString message;
    QString source;
    QString code;
};

/// A text that is shown at a place but not part of the document.
struct InlineHint {
    Range place; // empty
    QString text;
    /// It belongs to what follows, such as the name of a parameter; the cursor then stands behind it.
    bool before = false;
};

/// Signs beside a line. `Stop` is where a debugger has halted.
enum class Mark { Breakpoint, Stop, Bookmark };
enum class ChangeKind { Added = 1, Changed, Removed };

class Notes : public QObject
{
    Q_OBJECT
public:
    explicit Notes(QObject *parent) : QObject(parent) {}

    /// Replaces the diagnostics of one owner ("lsp", "build").
    void setDiagnostics(const QString &owner, const QList<Diagnostic> &list);
    QList<Diagnostic> diagnostics(const QString &owner) const { return m_diagnostics.value(owner); }
    QList<Diagnostic> diagnostics() const;
    QList<Diagnostic> diagnosticsAt(Position at) const;

    /// Colours that take precedence over those of the language; `value` is an index into `names`.
    /// Sorted, none overlapping. What names mean is up to the colours of the view.
    void setColors(const QList<Range> &ranges, const QStringList &names);
    QList<Range> colorsIn(qsizetype line) const;
    QString colorName(int value) const { return m_names.value(value); }

    /// Sorted by place.
    void setHints(const QList<InlineHint> &hints);
    QList<InlineHint> hintsIn(qsizetype line) const;

    void setMarks(Mark mark, const QList<qsizetype> &lines);
    QList<qsizetype> marks(Mark mark) const;
    bool hasMark(Mark mark, qsizetype line) const;
    void toggleMark(Mark mark, qsizetype line);
    bool hasMarks() const;

    /// Lines that differ from an older state; `range` covers whole lines, `value` is a ChangeKind.
    void setChanges(const QList<Range> &changes);
    const QList<Range> &changes() const { return m_changes.all; }
    /// Notes every edited line by itself until the text is saved.
    void setTracking(bool on);

    void edited(Position from, Position to, Position end, const QString &text);
    /// Another text, or the one that is in the file.
    void clear();
    void saved();

Q_SIGNALS:
    void changed();

private:
    void track(Position from, Position to, Position end, const QString &text);

    QHash<QString, QList<Diagnostic>> m_diagnostics;
    Ranges m_colors;
    QStringList m_names;
    QList<InlineHint> m_hints;
    QHash<Mark, QList<qsizetype>> m_marks;
    Ranges m_changes;
    bool m_tracking = false;
};
} // namespace tdxtext
