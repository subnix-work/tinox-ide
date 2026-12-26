#include "buffer.h"

#include <algorithm>

namespace tdxtext
{
namespace
{
constexpr qsizetype blockSize = 512;
}

Position after(Position at, QStringView text)
{
    const qsizetype lines = text.count(QLatin1Char('\n'));
    return lines == 0 ? Position{at.line, at.column + text.size()} : Position{at.line + lines, text.size() - text.lastIndexOf(QLatin1Char('\n')) - 1};
}

Position moved(Position at, Position from, Position to, Position end, bool stays)
{
    if (at < from || (at == from && (stays || from != to))) {
        return at;
    }
    if (at <= to) {
        return end;
    }
    return at.line == to.line ? Position{end.line, end.column + at.column - to.column} : Position{at.line + end.line - to.line, at.column};
}

Buffer::Buffer() : Buffer(QList<QString>{QString()}) {}

Buffer::Buffer(QList<QString> lines)
{
    if (lines.isEmpty()) {
        lines.append(QString());
    }
    m_blocks.append(std::move(lines));
    split(0);
    index(0);
}

void Buffer::index(qsizetype from)
{
    m_starts.resize(m_blocks.size());
    qsizetype start = from == 0 ? 0 : m_starts.at(from - 1) + m_blocks.at(from - 1).size();
    for (qsizetype i = from; i < m_blocks.size(); ++i) {
        m_starts[i] = start;
        start += m_blocks.at(i).size();
    }
    m_count = start;
}

// Cuts a block that has grown too large into pieces.
void Buffer::split(qsizetype block)
{
    if (m_blocks.at(block).size() <= 2 * blockSize) {
        return;
    }
    const QList<QString> all = m_blocks.at(block);
    QList<QList<QString>> pieces;
    pieces.reserve(all.size() / blockSize + 1);
    for (qsizetype i = 0; i < all.size(); i += blockSize) {
        pieces.append(all.mid(i, blockSize));
    }
    m_blocks = m_blocks.mid(0, block) + pieces + m_blocks.mid(block + 1);
}

Buffer::Place Buffer::find(qsizetype line) const
{
    const auto next = std::upper_bound(m_starts.cbegin(), m_starts.cend(), line);
    const qsizetype block = next - m_starts.cbegin() - 1;
    return {block, line - m_starts.at(block)};
}

const QString &Buffer::line(qsizetype index) const
{
    const Place place = find(std::clamp<qsizetype>(index, 0, m_count - 1));
    return m_blocks.at(place.block).at(place.index);
}

Position Buffer::end() const { return {m_count - 1, line(m_count - 1).size()}; }

Position Buffer::clamp(Position at) const
{
    if (at.line < 0) {
        return {0, 0};
    }
    if (at.line >= m_count) {
        return end();
    }
    return {at.line, std::clamp<qsizetype>(at.column, 0, line(at.line).size())};
}

qsizetype Buffer::distance(Position from, Position to) const
{
    if (from.line == to.line) {
        return to.column - from.column;
    }
    qsizetype size = line(from.line).size() - from.column + 1 + to.column;
    for (qsizetype i = from.line + 1; i < to.line; ++i) {
        size += line(i).size() + 1;
    }
    return size;
}

QString Buffer::text(Position from, Position to) const
{
    if (from.line == to.line) {
        return line(from.line).mid(from.column, to.column - from.column);
    }
    QString out;
    out.reserve(distance(from, to));
    out += QStringView(line(from.line)).mid(from.column);
    for (qsizetype i = from.line + 1; i < to.line; ++i) {
        out += QLatin1Char('\n') + line(i);
    }
    out += QLatin1Char('\n');
    out += QStringView(line(to.line)).left(to.column);
    return out;
}

Position Buffer::insert(Position at, QStringView text)
{
    const Place place = find(at.line);
    QList<QString> &block = m_blocks[place.block];
    const qsizetype first = text.indexOf(QLatin1Char('\n'));
    if (first < 0) {
        block[place.index].insert(at.column, text);
        return {at.line, at.column + text.size()};
    }
    QString &line = block[place.index];
    const QString rest = line.mid(at.column);
    line.truncate(at.column);
    line += text.left(first);
    QList<QString> added;
    for (qsizetype start = first + 1;;) {
        const qsizetype next = text.indexOf(QLatin1Char('\n'), start);
        added.append(text.mid(start, next < 0 ? -1 : next - start).toString());
        if (next < 0) {
            break;
        }
        start = next + 1;
    }
    const Position end{at.line + added.size(), added.last().size()};
    added.last() += rest;
    block = block.mid(0, place.index + 1) + added + block.mid(place.index + 1);
    split(place.block);
    index(place.block);
    return end;
}

QString Buffer::remove(Position from, Position to)
{
    const QString removed = text(from, to);
    const Place first = find(from.line);
    if (from.line == to.line) {
        m_blocks[first.block][first.index].remove(from.column, to.column - from.column);
        return removed;
    }
    const QString rest = line(to.line).mid(to.column);
    const Place last = find(to.line);
    QString &line = m_blocks[first.block][first.index];
    line.truncate(from.column);
    line += rest;
    if (first.block == last.block) {
        m_blocks[first.block].remove(first.index + 1, last.index - first.index);
    } else {
        m_blocks[first.block].resize(first.index + 1);
        m_blocks[last.block].remove(0, last.index + 1);
        const qsizetype keep = m_blocks.at(last.block).isEmpty() ? last.block + 1 : last.block;
        m_blocks.remove(first.block + 1, keep - first.block - 1);
    }
    index(first.block);
    return removed;
}
} // namespace tdxtext
