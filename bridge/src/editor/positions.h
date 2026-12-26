// Positions and ranges of the `editor` namespace (docs/abi.md): LSP shaped,
// {"line": 0-based, "character": UTF-16 code units}. The text component counts
// its columns in the same unit: no conversion.
#ifndef TINOXKDE_EDITOR_POSITIONS_H
#define TINOXKDE_EDITOR_POSITIONS_H

#include "document.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace tkde::editor
{
using tdxtext::Position;
using tdxtext::Range;

inline QJsonObject toJson(Position p)
{
    return {{QStringLiteral("line"), qint64(p.line)}, {QStringLiteral("character"), qint64(p.column)}};
}

inline QJsonObject toJson(Position start, Position end)
{
    return {{QStringLiteral("start"), toJson(start)}, {QStringLiteral("end"), toJson(end)}};
}

/// A line number inside the text, or -1 with `error` set.
qint64 readLine(const QJsonValue &value, const tdxtext::Buffer &text, QString &error);
/// Strict: the position must exist in the text (line < line count, character <= line length).
/// A bad position is an error, never silently clamped.
bool readPosition(const QJsonValue &value, const tdxtext::Buffer &text, Position &out, QString &error);
bool readRange(const QJsonValue &value, const tdxtext::Buffer &text, Range &out, QString &error);
} // namespace tkde::editor

#endif // TINOXKDE_EDITOR_POSITIONS_H
