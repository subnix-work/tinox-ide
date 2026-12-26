#include "annotations.h"

#include "../bridge.h"
#include "editor.h"
#include "positions.h"
#include "textview.h"
#include "tinoxkde.h"

#include <QApplication>
#include <QRegularExpression>

#include <limits>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
using tdxtext::Diagnostic;
using tdxtext::Mark;
using tdxtext::Severity;

/// A `version` in the command must be that of the document.
bool isCurrent(const QJsonObject &cmd, const TextDocument *document, const QString &what, Reply &fail)
{
    const QJsonValue version = cmd.value("version"_L1);
    if (!version.isDouble() || version.toDouble() < 0 || version.toDouble() != double(version.toInteger())) {
        fail = Reply::failure(TKDE_E_INVALID_ARG, u"version must be a nonnegative integer"_s);
        return false;
    }
    if (version.toInteger() != document->version()) {
        fail = Reply::failure(TKDE_E_FAILED, u"document changed before %1 could be applied"_s.arg(what));
        return false;
    }
    return true;
}

// -------------------------------------------------------------------- diagnostics

bool readDiagnostic(const QJsonValue &value, const tdxtext::Buffer &text, Diagnostic &out, QString &error)
{
    if (!readRange(value["range"_L1], text, out.range, error)) {
        return false;
    }
    const int severity = value["severity"_L1].toInt(1);
    if (severity < 1 || severity > 4) {
        error = u"severity must be 1 (error) to 4 (hint)"_s;
        return false;
    }
    if (!value["message"_L1].isString()) {
        error = u"it has no string \"message\""_s;
        return false;
    }
    // an empty range would be invisible: widen it to the neighbouring character
    if (out.range.from == out.range.to) {
        if (out.range.to.column < text.line(out.range.to.line).size()) {
            ++out.range.to.column;
        } else if (out.range.from.column > 0) {
            --out.range.from.column;
        }
    }
    out.severity = Severity(severity);
    out.message = value["message"_L1].toString();
    out.code = value["code"_L1].toVariant().toString();
    out.source = value["source"_L1].toString();
    return true;
}

Reply setDiagnostics(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    Reply fail;
    if (cmd.contains("version"_L1) && !isCurrent(cmd, document, u"diagnostics"_s, fail)) {
        return fail;
    }
    QList<Diagnostic> list;
    for (const QJsonValue &value : cmd.value("items"_L1).toArray()) {
        Diagnostic one;
        QString error;
        if (!readDiagnostic(value, document->buffer(), one, error)) {
            return Reply::failure(TKDE_E_INVALID_ARG, u"diagnostic %1: %2"_s.arg(list.size()).arg(error));
        }
        list.append(one);
    }
    const QString owner = cmd.value("owner"_L1).toString(u"default"_s);
    if (!document->owners.contains(owner)) {
        document->owners << owner;
        document->owners.sort();
    }
    document->notes().setDiagnostics(owner, list);
    return Reply::success({{u"count"_s, qint64(document->notes().diagnostics().size())}});
}

Reply getDiagnostics(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    static const char *const names[] = {"error", "warning", "information", "hint"};
    const QVariantMap colors = tdxtext::TextWidget::colorsFor(QApplication::palette());
    const QString wanted = cmd.value("owner"_L1).toString();
    QJsonArray items;
    for (const QString &owner : std::as_const(document->owners)) {
        if (!wanted.isEmpty() && owner != wanted) {
            continue;
        }
        for (const Diagnostic &one : document->notes().diagnostics(owner)) {
            QJsonObject item{{u"owner"_s, owner},
                             {u"range"_s, toJson(one.range.from, one.range.to)},
                             {u"severity"_s, int(one.severity)},
                             {u"message"_s, one.message},
                             {u"color"_s, colors.value(QLatin1String(names[int(one.severity) - 1])).value<QColor>().name()}};
            if (!one.code.isEmpty()) {
                item.insert("code"_L1, one.code);
            }
            if (!one.source.isEmpty()) {
                item.insert("source"_L1, one.source);
            }
            items.append(item);
        }
    }
    return Reply::success({{u"items"_s, items}});
}

// -------------------------------------------------------------------- semantic colours

/// Reads "#RRGGBB" by token type.
bool readColors(const QJsonValue &value, QVariantMap &out, QString &error)
{
    if (!value.isUndefined() && !value.isObject()) {
        error = u"semantic colors must be an object"_s;
        return false;
    }
    static const QRegularExpression hex(u"^#[0-9a-fA-F]{6}$"_s);
    const QJsonObject colors = value.toObject();
    for (auto it = colors.begin(); it != colors.end(); ++it) {
        if (!hex.match(it.value().toString()).hasMatch()) {
            error = u"semantic colors must be #RRGGBB"_s;
            return false;
        }
        out.insert("semantic."_L1 + it.key(), QColor(it.value().toString()));
    }
    return true;
}

bool splitsPair(const QString &line, qint64 at)
{
    return at > 0 && at < line.size() && line.at(at).isLowSurrogate() && line.at(at - 1).isHighSurrogate();
}

/// Reads tokens of five integers, each placed relative to the one before; `value` of a range is the type.
bool readTokens(const QJsonArray &data, qsizetype types, const tdxtext::Buffer &text, QList<Range> &out, QString &error)
{
    qint64 line = 0, column = 0, previousEnd = 0;
    for (qsizetype i = 0; i < data.size(); i += 5) {
        qint64 n[5];
        for (int j = 0; j < 5; ++j) {
            const QJsonValue value = data.at(i + j);
            if (!value.isDouble() || value.toDouble() < 0 || value.toDouble() > std::numeric_limits<int>::max() ||
                value.toDouble() != double(value.toInteger())) {
                error = u"invalid semantic integer"_s;
                return false;
            }
            n[j] = value.toInteger();
        }
        line += n[0];
        column = n[0] ? n[1] : column + n[1];
        const qint64 end = column + n[2];
        if (!n[2] || n[3] >= types || (!n[0] && column < previousEnd)) {
            error = u"invalid or overlapping semantic token"_s;
            return false;
        }
        if (line >= text.lineCount() || end > text.line(line).size()) {
            error = u"semantic token %1:%2-%3 is outside the document"_s.arg(line).arg(column).arg(end);
            return false;
        }
        if (splitsPair(text.line(line), column) || splitsPair(text.line(line), end)) {
            error = u"semantic token splits a UTF-16 surrogate pair"_s;
            return false;
        }
        out.append({{line, column}, {line, end}, int(n[3])});
        previousEnd = end;
    }
    return true;
}

Reply setSemanticTokens(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    Reply fail;
    if (!isCurrent(cmd, document, u"semantic tokens"_s, fail)) {
        return fail;
    }
    const QJsonArray data = cmd.value("data"_L1).toArray();
    const QJsonArray legend = cmd.value("legend"_L1).toArray();
    if (!cmd.value("data"_L1).isArray() || !cmd.value("legend"_L1).isArray() || data.size() % 5) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"semantic data must contain five-integer tokens and a legend"_s);
    }
    QVariantMap colors;
    QList<Range> ranges;
    QString error;
    if (std::any_of(legend.begin(), legend.end(), [](const QJsonValue &type) { return !type.isString(); })) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"invalid semantic legend"_s);
    }
    if (!readColors(cmd.value("colors"_L1), colors, error) || !readTokens(data, legend.size(), document->buffer(), ranges, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    // A colour of its own must not change what the syntax colours of the same name look like.
    QStringList names;
    for (const QJsonValue &type : legend) {
        const QString own = "semantic."_L1 + type.toString();
        names << (colors.contains(own) ? own : type.toString());
    }
    if (document->semanticColors != colors) {
        document->semanticColors = colors;
        Q_EMIT document->semanticColorsChanged();
    }
    document->notes().setColors(ranges, names);
    return Reply::success({{u"count"_s, qint64(ranges.size())}});
}

Reply debugSemanticTokens(Bridge &, TextDocument *document, const QJsonObject &)
{
    QJsonArray items;
    for (qsizetype line = 0; line < document->buffer().lineCount(); ++line) {
        for (const Range &range : document->notes().colorsIn(line)) {
            QString type = document->notes().colorName(range.value);
            type = type.startsWith("semantic."_L1) ? type.mid(9) : type;
            const QColor color = document->views.isEmpty() ? QColor() : document->views.first()->semanticColor(type);
            items.append(QJsonObject{{u"type"_s, type}, {u"range"_s, toJson(range.from, range.to)}, {u"color"_s, color.name()}});
        }
    }
    return Reply::success({{u"items"_s, items}});
}

// -------------------------------------------------------------------- breakpoints

Reply watchBreakpoints(Bridge &, TextDocument *document, const QJsonObject &)
{
    document->watchesBreakpoints = true;
    return Reply::success();
}

Reply setBreakpoints(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    if (!cmd.value("lines"_L1).isArray()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"lines must be an array of line numbers"_s);
    }
    QList<qsizetype> lines;
    for (const QJsonValue &value : cmd.value("lines"_L1).toArray()) {
        QString error;
        const qint64 line = readLine(value, document->buffer(), error);
        if (line < 0) {
            return Reply::failure(TKDE_E_INVALID_ARG, error);
        }
        lines.append(line);
    }
    document->notes().setMarks(Mark::Breakpoint, lines);
    return Reply::success();
}

Reply getBreakpoints(Bridge &, TextDocument *document, const QJsonObject &)
{
    QJsonArray lines;
    for (const qsizetype line : document->notes().marks(Mark::Breakpoint)) {
        lines.append(qint64(line));
    }
    return Reply::success({{u"lines"_s, lines}});
}

Reply setExecutionLine(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QJsonValue value = cmd.value("line"_L1);
    QList<qsizetype> lines;
    if (!value.isNull()) {
        QString error;
        const qint64 line = readLine(value, document->buffer(), error);
        if (line < 0) {
            return Reply::failure(TKDE_E_INVALID_ARG, error);
        }
        lines.append(line);
    }
    document->notes().setMarks(Mark::Stop, lines);
    return Reply::success();
}

// -------------------------------------------------------------------- test hooks

/// Toggles a breakpoint like a click beside the text would (reported as an event).
Reply debugToggleBreakpoint(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    QString error;
    const qint64 line = readLine(cmd.value("line"_L1), document->buffer(), error);
    if (line < 0) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    document->toggleBreakpoint(line);
    return Reply::success();
}

/// The signs beside the lines, as bits: 2 breakpoint, 16 stop line, 32 warning, 64 error, 128 information, 256 hint.
Reply debugMarks(Bridge &, TextDocument *document, const QJsonObject &)
{
    static const int severities[] = {64, 32, 128, 256};
    QMap<qsizetype, int> bits;
    for (const qsizetype line : document->notes().marks(Mark::Breakpoint)) {
        bits[line] |= 2;
    }
    for (const qsizetype line : document->notes().marks(Mark::Stop)) {
        bits[line] |= 16;
    }
    for (const Diagnostic &one : document->notes().diagnostics()) {
        bits[one.range.from.line] |= severities[int(one.severity) - 1];
    }
    QJsonObject marks;
    for (auto it = bits.begin(); it != bits.end(); ++it) {
        marks.insert(QString::number(it.key()), it.value());
    }
    return Reply::success({{u"marks"_s, marks}});
}

/// What the tip at a position says about the diagnostics there.
Reply debugHint(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    Position position;
    QString error;
    if (!readPosition(cmd.value("position"_L1), document->buffer(), position, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    return Reply::success({{u"text"_s, document->views.isEmpty() ? QString() : document->views.first()->text()->problemsAt(position)}});
}

/// Switches the application palette between a dark and a light scheme.
Reply debugSetPalette(const QJsonObject &cmd)
{
    QPalette p;
    if (cmd.contains("base"_L1)) { // any background, e.g. the pure black and white of a high-contrast scheme
        const QColor base(cmd.value("base"_L1).toString());
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::Text, base.lightness() < 128 ? QColor(Qt::white) : QColor(Qt::black));
    } else {
        const bool dark = cmd.value("dark"_L1).toBool();
        p.setColor(QPalette::Base, dark ? QColor(0x1b1e20) : QColor(0xffffff));
        p.setColor(QPalette::Text, dark ? QColor(0xfcfcfc) : QColor(0x232629));
    }
    QApplication::setPalette(p);
    return Reply::success();
}
} // namespace

void registerAnnotationCommands(Bridge &bridge)
{
    registerCommand(bridge, "editor.setDiagnostics", setDiagnostics);
    registerCommand(bridge, "editor.getDiagnostics", getDiagnostics);
    registerCommand(bridge, "editor.setSemanticTokens", setSemanticTokens);
    registerCommand(bridge, "editor.watchBreakpoints", watchBreakpoints);
    registerCommand(bridge, "editor.setBreakpoints", setBreakpoints);
    registerCommand(bridge, "editor.getBreakpoints", getBreakpoints);
    registerCommand(bridge, "editor.setExecutionLine", setExecutionLine);
    if (bridge.debugCommandsEnabled()) {
        registerCommand(bridge, "editor.debug.semanticTokens", debugSemanticTokens);
        registerCommand(bridge, "editor.debug.toggleBreakpoint", debugToggleBreakpoint);
        registerCommand(bridge, "editor.debug.marks", debugMarks);
        registerCommand(bridge, "editor.debug.hint", debugHint);
        bridge.registerCommand(u"editor.debug.setPalette"_s, debugSetPalette);
    }
}
} // namespace tkde::editor
