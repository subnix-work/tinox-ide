// The text of a document as lines. Copies are cheap snapshots: Qt shares the blocks of lines,
// and only a changed block is copied. A snapshot may be read on another thread.
#pragma once

#include <QList>
#include <QString>

#include <compare>

namespace tdxtext
{
/// A place in the text; `column` counts UTF-16 units.
struct Position {
    qsizetype line = 0;
    qsizetype column = 0;
    auto operator<=>(const Position &) const = default;
};

/// The place after a text that is inserted at `at`.
Position after(Position at, QStringView text);

/// Where a place is once the text between `from` and `to` was replaced by one that ends at `end`.
/// If something is inserted exactly there, the place goes behind it unless it `stays`.
Position moved(Position at, Position from, Position to, Position end, bool stays);

class Buffer
{
public:
    Buffer();
    /// Takes complete lines without their line ends; there is always at least one.
    explicit Buffer(QList<QString> lines);

    qsizetype lineCount() const { return m_count; }
    const QString &line(qsizetype index) const;
    Position end() const;
    /// The nearest valid place.
    Position clamp(Position at) const;
    /// Text between two places, lines joined with "\n".
    QString text(Position from, Position to) const;
    /// Number of UTF-16 units between two places, a line end counting as one.
    qsizetype distance(Position from, Position to) const;

    /// Inserts text ("\n" separates lines) and returns the place after it.
    Position insert(Position at, QStringView text);
    /// Removes and returns the text between two places.
    QString remove(Position from, Position to);

private:
    struct Place { qsizetype block; qsizetype index; };
    Place find(qsizetype line) const;
    void index(qsizetype from);
    void split(qsizetype block);

    QList<QList<QString>> m_blocks;
    QList<qsizetype> m_starts; // first line of each block
    qsizetype m_count = 0;
};
} // namespace tdxtext
