#include "positions.h"

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
bool isInteger(const QJsonValue &value)
{
    return value.isDouble() && value.toDouble() == double(value.toInteger());
}
} // namespace

qint64 readLine(const QJsonValue &value, const tdxtext::Buffer &text, QString &error)
{
    if (!isInteger(value)) {
        error = u"a line must be an integer"_s;
        return -1;
    }
    const qint64 line = value.toInteger();
    if (line < 0 || line >= text.lineCount()) {
        error = u"line %1 is outside the document (%2 lines)"_s.arg(line).arg(text.lineCount());
        return -1;
    }
    return line;
}

bool readPosition(const QJsonValue &value, const tdxtext::Buffer &text, Position &out, QString &error)
{
    if (!value.isObject()) {
        error = u"a position is {\"line\": n, \"character\": n}"_s;
        return false;
    }
    const QJsonValue character = value["character"_L1];
    if (!isInteger(value["line"_L1]) || !isInteger(character)) {
        error = u"line and character must be integers"_s;
        return false;
    }
    const qint64 line = readLine(value["line"_L1], text, error);
    if (line < 0) {
        return false;
    }
    const qint64 column = character.toInteger();
    if (column < 0 || column > text.line(line).size()) {
        error = u"character %1 is outside line %2 (length %3)"_s.arg(column).arg(line).arg(text.line(line).size());
        return false;
    }
    out = {line, column};
    return true;
}

bool readRange(const QJsonValue &value, const tdxtext::Buffer &text, Range &out, QString &error)
{
    if (!value.isObject()) {
        error = u"a range is {\"start\": position, \"end\": position}"_s;
        return false;
    }
    Range read;
    if (!readPosition(value["start"_L1], text, read.from, error) || !readPosition(value["end"_L1], text, read.to, error)) {
        return false;
    }
    if (read.to < read.from) {
        error = u"the end of a range is before its start"_s;
        return false;
    }
    out = read;
    return true;
}
} // namespace tkde::editor
