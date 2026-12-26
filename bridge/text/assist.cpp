#include "assist.h"
#include "structure.h"
#include "view.h"

#include <QAbstractTextDocumentLayout>
#include <QAccessible>
#include <QCursor>
#include <QGuiApplication>
#include <QPainter>
#include <QScopeGuard>
#include <QTextFrame>

#include <algorithm>
#include <utility>

namespace tdxtext
{
namespace
{
constexpr int listRows = 10;
constexpr qsizetype wordLines = 50000; // to collect words from
constexpr int patience = 500;          // ms until an unanswered request may be repeated

bool isWord(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }

Position place(const QJsonValue &value)
{
    return {value[QLatin1String("line")].toInteger(), value[QLatin1String("character")].toInteger()};
}

QColor severityColor(Severity severity, const std::function<QColor(const char *, const char *)> &color)
{
    switch (severity) {
    case Severity::Error: return color("error", "removed");
    case Severity::Warning: return color("warning", "number");
    case Severity::Information: return color("information", "key");
    default: return color("hint", "dim");
    }
}
} // namespace

// ---- what servers send

QString markup(const QJsonValue &value)
{
    if (value.isArray()) {
        QStringList parts;
        for (const QJsonValue &part : value.toArray()) {
            parts << markup(part);
        }
        parts.removeAll(QString());
        return parts.join(QStringLiteral("<hr>"));
    }
    const QJsonObject object = value.toObject();
    const QString text = value.isString() ? value.toString() : object.value(QLatin1String("value")).toString();
    if (text.isEmpty()) {
        return {};
    }
    if (object.contains(QLatin1String("language"))) {
        return QStringLiteral("<pre>%1</pre>").arg(text.toHtmlEscaped());
    }
    if (value.isString() || object.value(QLatin1String("kind")) == QLatin1String("markdown")) {
        TipDocument document;
        document.setMarkdown(text, QTextDocument::MarkdownNoHTML);
        return document.toHtml();
    }
    return QStringLiteral("<p>%1</p>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")));
}

namespace
{
/// Reads up to an unescaped "}" if `inner`; appends to the snippet.
void readSnippet(const QString &source, qsizetype &at, bool inner, Snippet &out)
{
    const auto number = [&] {
        int value = 0;
        while (at < source.size() && source.at(at).isDigit() && value < 100000) {
            value = value * 10 + source.at(at++).digitValue();
        }
        return value;
    };
    while (at < source.size()) {
        const QChar c = source.at(at++);
        const QChar next = at < source.size() ? source.at(at) : QChar();
        if (c == QLatin1Char('\\') && (next == QLatin1Char('$') || next == QLatin1Char('}') || next == QLatin1Char('\\'))) {
            out.text += next;
            ++at;
        } else if (c == QLatin1Char('}') && inner) {
            return;
        } else if (c == QLatin1Char('$') && next.isDigit()) {
            const int field = number();
            out.fields.append({field, out.text.size(), 0});
        } else if (c == QLatin1Char('$') && isWord(next)) { // a variable that is not known here
            while (at < source.size() && isWord(source.at(at))) {
                ++at;
            }
        } else if (c == QLatin1Char('$') && next == QLatin1Char('{')) {
            ++at;
            const bool isField = at < source.size() && source.at(at).isDigit();
            const int field = isField ? number() : 0;
            while (!isField && at < source.size() && isWord(source.at(at))) {
                ++at; // a variable; its default counts
            }
            const qsizetype index = out.fields.size();
            const qsizetype start = out.text.size();
            if (isField) {
                out.fields.append({field, start, 0});
            }
            const QChar kind = at < source.size() ? source.at(at++) : QLatin1Char('}');
            if (kind == QLatin1Char('|')) { // the first of several choices
                const qsizetype end = source.indexOf(QLatin1String("|}"), at);
                out.text += source.mid(at, end < 0 ? -1 : end - at).section(QLatin1Char(','), 0, 0);
                at = end < 0 ? source.size() : end + 2;
            } else if (kind == QLatin1Char(':')) {
                readSnippet(source, at, true, out);
            } else if (kind != QLatin1Char('}')) { // a transformation
                const qsizetype end = source.indexOf(QLatin1Char('}'), at);
                at = end < 0 ? source.size() : end + 1;
            }
            if (isField) {
                out.fields[index].length = out.text.size() - start;
            }
        } else {
            out.text += c;
        }
    }
}
} // namespace

Snippet Snippet::parse(const QString &source)
{
    Snippet out;
    qsizetype at = 0;
    readSnippet(source, at, false, out);
    // "$1" shows what "${1:default}" says elsewhere.
    for (qsizetype i = 0; i < out.fields.size(); ++i) {
        const Field empty = out.fields.at(i);
        const auto full = std::find_if(out.fields.cbegin(), out.fields.cend(), [&empty](const Field &one) { return one.number == empty.number && one.length > 0; });
        if (empty.length > 0 || empty.number == 0 || full == out.fields.cend()) {
            continue;
        }
        const QString filled = out.text.mid(full->start, full->length);
        out.text.insert(empty.start, filled);
        for (qsizetype n = 0; n < out.fields.size(); ++n) {
            Field &field = out.fields[n];
            if (n == i) {
                field.length = filled.size();
            } else if (field.start > empty.start || (field.start == empty.start && n > i)) {
                field.start += filled.size();
            } else if (field.start + field.length > empty.start) {
                field.length += filled.size();
            }
        }
    }
    if (std::none_of(out.fields.cbegin(), out.fields.cend(), [](const Field &field) { return field.number == 0; })) {
        out.fields.append({0, out.text.size(), 0});
    }
    std::stable_sort(out.fields.begin(), out.fields.end(), [](const Field &a, const Field &b) { return b.number == 0 ? a.number != 0 : a.number != 0 && a.number < b.number; });
    return out;
}

Completion Completion::read(const QJsonObject &json)
{
    static const char *const kinds[] = {"", "text", "method", "function", "constructor", "field", "variable", "class", "interface", "module", "property", "unit", "value", "enum", "keyword", "snippet", "color", "file", "reference", "folder", "enum", "constant", "struct", "event", "operator", "type"};
    const auto text = [&json](const char *name) { return json.value(QLatin1String(name)).toString(); };
    Completion out;
    out.label = text("label");
    out.detail = text("detail");
    const QJsonValue documentation = json.value(QLatin1String("documentation"));
    out.documentation = markup(documentation.isString() ? QJsonValue(QJsonObject{{QStringLiteral("kind"), QStringLiteral("plaintext")}, {QStringLiteral("value"), documentation}}) : documentation);
    out.edit = json.value(QLatin1String("textEdit")).toObject();
    out.insert = !out.edit.isEmpty() ? out.edit.value(QLatin1String("newText")).toString() : json.contains(QLatin1String("insertText")) ? text("insertText") : out.label;
    out.filter = json.contains(QLatin1String("filterText")) ? text("filterText") : out.label;
    out.sort = json.contains(QLatin1String("sortText")) ? text("sortText") : out.label;
    const QJsonValue kind = json.value(QLatin1String("kind"));
    out.kind = kind.isString() ? kind.toString() : kind.toInt() > 0 && kind.toInt() < int(std::size(kinds)) ? QLatin1String(kinds[kind.toInt()]) : QString();
    out.snippet = json.value(QLatin1String("insertTextFormat")).toInt(1) == 2;
    out.others = json.value(QLatin1String("additionalTextEdits")).toArray();
    return out;
}

int Completion::rank(const QString &typed) const
{
    if (filter.startsWith(typed)) {
        return 0;
    }
    if (filter.startsWith(typed, Qt::CaseInsensitive)) {
        return 1;
    }
    if (filter.contains(typed, Qt::CaseInsensitive)) {
        return 2;
    }
    qsizetype at = 0; // the letters in this order, beginning with the first
    for (const QChar c : filter) {
        if (at < typed.size() && c.toCaseFolded() == typed.at(at).toCaseFolded()) {
            ++at;
        } else if (at == 0 && c != QLatin1Char('_')) {
            return -1;
        }
    }
    return at == typed.size() ? 3 : -1;
}

Popup::Popup(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setVisible(false);
    setZ(10);
    setAcceptedMouseButtons(Qt::AllButtons);
    setCursor(Qt::ArrowCursor);
}

void Popup::mousePressEvent(QMouseEvent *event)
{
    if (clicked) {
        clicked(event->position());
    }
}

void Popup::wheelEvent(QWheelEvent *event)
{
    m_turned += event->angleDelta().y();
    const int rows = int(m_turned / 40);
    m_turned -= rows * 40;
    if (turned && rows != 0) {
        turned(-rows);
    }
}

// ---- completion

void TextView::setCompletion(bool on, const QStringList &triggers, int shortest)
{
    m_completing = on;
    m_triggers = triggers;
    m_shortest = qMax(1, shortest);
    closeList();
}

Position TextView::wordStart() const
{
    const QString &line = buffer().line(m_cursor.line);
    Position start = m_cursor;
    while (start.column > 0 && isWord(line.at(start.column - 1))) {
        --start.column;
    }
    return start;
}

void TextView::askCompletion(const QString &trigger)
{
    if (!m_document || m_readOnly || !m_preedit.isEmpty()) {
        return;
    }
    m_wordAt = wordStart();
    m_askedAt = m_cursor;
    m_asked.start();
    m_pending = true;
    ++m_request;
    if (m_completing) {
        Q_EMIT completionWanted(m_request, int(m_cursor.line), int(m_cursor.column), int(m_wordAt.column), trigger);
    } else if (m_wordCompletion) {
        m_items = words();
        m_incomplete = false;
        openList();
    }
}

/// The words of this text, nearest ones first, and those the language knows.
QList<Completion> TextView::words() const
{
    QHash<QString, qsizetype> found;
    const qsizetype from = qMax<qsizetype>(0, m_cursor.line - wordLines / 2);
    const qsizetype to = qMin(buffer().lineCount(), from + wordLines);
    for (qsizetype i = from; i < to; ++i) {
        const QString &line = buffer().line(i);
        const qsizetype distance = qAbs(i - m_cursor.line);
        for (qsizetype at = 0; at < qMin(line.size(), longest); ++at) {
            if (!isWord(line.at(at))) {
                continue;
            }
            const qsizetype start = at;
            while (at < line.size() && isWord(line.at(at))) {
                ++at;
            }
            if (at - start < 3 || line.at(start).isDigit() || (i == m_wordAt.line && start == m_wordAt.column)) {
                continue;
            }
            const QString word = line.mid(start, at - start);
            const auto known = found.find(word);
            if (known == found.end()) {
                found.insert(word, distance);
            } else {
                *known = qMin(*known, distance);
            }
        }
    }
    const QStringList own = m_document->language().words();
    for (const QString &word : own) {
        if (!found.contains(word)) {
            found.insert(word, wordLines);
        }
    }
    QList<Completion> out;
    for (auto it = found.cbegin(); it != found.cend(); ++it) {
        Completion item;
        item.label = item.insert = item.filter = it.key();
        item.sort = QStringLiteral("%1").arg(it.value(), 8, 10, QLatin1Char('0')) + it.key();
        out.append(item);
    }
    return out;
}

bool TextView::setCompletions(int request, const QJsonArray &items, bool incomplete)
{
    if (request != m_request || !m_pending || !m_document || !inWord()) {
        return false;
    }
    m_items.clear();
    for (const QJsonValue &item : items) {
        m_items.append(Completion::read(item.toObject()));
    }
    m_incomplete = incomplete;
    openList();
    return true;
}

/// Whether the cursor is still in the word that was asked for.
bool TextView::inWord() const { return m_more.isEmpty() ? m_cursor == m_anchor && wordStart() == m_wordAt && m_cursor >= m_askedAt : wordStart() == m_wordAt; }

void TextView::openList()
{
    m_pending = false;
    m_itemsAt = m_askedAt;
    if (!m_list) {
        m_list = new Popup(this);
        m_list->draw = [this](QPainter *painter) { paintList(painter); };
        m_list->clicked = [this](QPointF at) {
            m_chosen = qMin(m_listTop + int((at.y() - 4) / m_row), int(m_fitting.size()) - 1);
            acceptCompletion();
        };
        m_list->turned = [this](int rows) {
            m_listTop = qBound(0, m_listTop + rows, qMax(0, int(m_fitting.size()) - listRows));
            m_list->update();
        };
    }
    filterList();
}

void TextView::filterList()
{
    const QString typed = buffer().line(m_cursor.line).mid(m_wordAt.column, m_cursor.column - m_wordAt.column);
    QList<QPair<int, qsizetype>> ranks;
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        if (const int rank = m_items.at(i).rank(typed); rank >= 0) {
            ranks.append({rank, i});
        }
    }
    std::stable_sort(ranks.begin(), ranks.end(), [this](const auto &a, const auto &b) { return a.first != b.first ? a.first < b.first : m_items.at(a.second).sort < m_items.at(b.second).sort; });
    m_fitting.clear();
    for (const auto &[rank, index] : std::as_const(ranks)) {
        m_fitting.append(index);
    }
    if (m_fitting.isEmpty() || (m_fitting.size() == 1 && m_items.at(m_fitting.first()).insert == typed)) {
        closeList();
        return;
    }
    m_listTop = 0;
    m_list->setVisible(true);
    choose(0);
}

void TextView::choose(int index)
{
    m_chosen = qBound(0, index, int(m_fitting.size()) - 1);
    m_listTop = qBound(m_chosen - listRows + 1, m_listTop, m_chosen);
    m_listTop = qMax(0, m_listTop);
    const Completion &item = m_items.at(m_fitting.at(m_chosen));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (QAccessible::isActive()) {
        QAccessibleAnnouncementEvent event(this, item.label + QLatin1Char(' ') + item.detail);
        QAccessible::updateAccessibility(&event);
    }
#endif
    if (item.documentation.isEmpty()) {
        hideTip();
    } else {
        showTip(item.documentation, Tip::Documentation);
    }
    placePopups();
    m_list->update();
    Q_EMIT completionChanged();
}

void TextView::closeList()
{
    m_pending = false;
    if (m_list && m_list->isVisible()) {
        m_list->setVisible(false);
        if (m_tipKind == Tip::Documentation) {
            hideTip();
        }
        Q_EMIT completionChanged();
    }
}

bool TextView::isCompleting() const { return m_list && m_list->isVisible(); }

QString TextView::completion() const { return isCompleting() ? m_items.at(m_fitting.at(m_chosen)).label : QString(); }

/// After something was typed: opens the list if the word is long enough or a trigger was typed.
void TextView::suggest()
{
    if (!m_completing || isCompleting() || (m_pending && m_asked.elapsed() < patience && wordStart() == m_wordAt)) {
        return;
    }
    const QStringView before = QStringView(buffer().line(m_cursor.line)).left(m_cursor.column);
    const bool triggered = std::any_of(m_triggers.cbegin(), m_triggers.cend(), [before](const QString &trigger) { return !trigger.isEmpty() && before.endsWith(trigger); });
    const qsizetype length = m_cursor.column - wordStart().column;
    if (triggered || (length >= m_shortest && !before.at(before.size() - length).isDigit())) {
        askCompletion(QStringLiteral("automatic"));
    }
}

bool TextView::acceptCompletion(int index)
{
    if (!isCompleting() || index < 0 || index >= m_fitting.size()) {
        return false;
    }
    m_chosen = index;
    acceptCompletion();
    return true;
}

QStringList TextView::completions() const
{
    QStringList out;
    if (isCompleting()) {
        for (const qsizetype index : m_fitting) {
            out << m_items.at(index).label;
        }
    }
    return out;
}

void TextView::acceptCompletion()
{
    if (!isCompleting()) {
        return;
    }
    const Completion item = m_items.at(m_fitting.at(m_chosen));
    closeList();
    if (m_readOnly) {
        return;
    }
    // The server knew the text as it was when it was asked; since then the word has grown.
    const auto now = [this](const QJsonValue &range) {
        return Range{moved(place(range[QLatin1String("start")]), m_itemsAt, m_itemsAt, m_cursor, true), moved(place(range[QLatin1String("end")]), m_itemsAt, m_itemsAt, m_cursor, false)};
    };
    const auto valid = [this](const Range &range) { return range.from <= range.to && buffer().clamp(range.from) == range.from && buffer().clamp(range.to) == range.to; };
    Range word{m_wordAt, m_cursor};
    if (!item.edit.isEmpty()) {
        const Range wanted = now(item.edit.contains(QLatin1String("range")) ? item.edit.value(QLatin1String("range")) : item.edit.value(QLatin1String("replace")));
        word = valid(wanted) ? wanted : word;
    }
    Ranges others;
    QStringList texts;
    for (const QJsonValue &other : item.others) {
        Range range = now(other[QLatin1String("range")]);
        if (valid(range) && (range.to <= word.from || range.from >= word.to)) {
            range.value = int(texts.size());
            others.all.append(range);
            texts << other[QLatin1String("newText")].toString();
        }
    }
    const Snippet snippet = item.snippet ? Snippet::parse(item.insert) : Snippet{item.insert, {}};
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(carets());
    const auto following = connect(m_document, &Document::edited, this, [&others](Position from, Position to, Position end) { others.edited(from, to, end, false); });
    insertAt(word, snippet);
    for (qsizetype i = 0; i < others.all.size(); ++i) {
        const Range range = others.all.at(i);
        const Position end = m_document->replace(range.from, range.to, texts.at(range.value));
        const auto follow = [&](Position &at) { at = moved(at, range.from, range.to, end, false); };
        follow(m_cursor);
        follow(m_anchor);
        for (Extra &extra : m_more) {
            follow(extra.cursor);
            follow(extra.anchor);
        }
    }
    disconnect(following);
    m_document->end(carets());
    m_editing = mine;
    arrived();
    Q_EMIT completionAccepted(item.label);
}

/// Puts a snippet in the place of a word, at every cursor.
void TextView::insertAt(const Range &word, const Snippet &snippet)
{
    // Further lines are indented like this one, and as the user indents.
    const QString &line = buffer().line(word.from.line);
    const QString indentation = line.left(qMin(blanks(line), word.from.column));
    const QString unit = m_useSpaces ? QString(m_tabWidth, QLatin1Char(' ')) : QStringLiteral("\t");
    QString text;
    QList<Snippet::Field> fields = snippet.fields;
    bool first = true;
    qsizetype done = 0;
    const auto shift = [&](qsizetype at, qsizetype by) {
        for (qsizetype i = 0; i < fields.size(); ++i) {
            const Snippet::Field &old = snippet.fields.at(i);
            fields[i].start += old.start >= at ? by : 0;
            fields[i].length += old.start < at && old.start + old.length >= at ? by : 0;
        }
    };
    for (const QChar c : snippet.text) {
        ++done;
        const QString now = c == QLatin1Char('\n') ? QLatin1Char('\n') + indentation : c == QLatin1Char('\t') && !fields.isEmpty() ? unit : QString(c);
        first = first && c != QLatin1Char('\n');
        text += now;
        shift(done, now.size() - 1);
    }
    QList<Change> changes;
    const qsizetype before = m_cursor.line == word.from.line ? m_cursor.column - word.from.column : 0;
    const qsizetype behind = word.to.line == m_cursor.line ? word.to.column - m_cursor.column : 0;
    const QString replaced = buffer().text(word.from, m_cursor);
    for (const Caret &caret : carets()) {
        Change change{{caret.cursor.line, caret.cursor.column - before}, {caret.cursor.line, caret.cursor.column + behind}, text};
        if (caret.cursor == m_cursor) {
            change = {word.from, word.to, text};
        } else if (change.from.column < 0 || buffer().text(change.from, caret.cursor) != replaced) {
            change = {caret.first(), caret.last(), text};
        }
        change.to = buffer().clamp(change.to);
        changes.append(change);
    }
    const bool alone = m_more.isEmpty();
    apply(changes);
    m_fields.clear();
    if (!alone || fields.isEmpty()) {
        return;
    }
    for (const Snippet::Field &field : std::as_const(fields)) {
        const QStringView view(text);
        m_fields.append({after(word.from, view.left(field.start)), after(word.from, view.left(field.start + field.length)), field.number});
    }
    m_field = -1;
    nextField(true);
}

// ---- the places of a snippet

bool TextView::nextField(bool forward)
{
    if (m_fields.isEmpty()) {
        return false;
    }
    QList<int> numbers;
    for (const Range &field : std::as_const(m_fields)) {
        if (!numbers.contains(field.value)) {
            numbers << field.value;
        }
    }
    const qsizetype index = numbers.indexOf(m_field) + (forward ? 1 : -1);
    if (index < 0 || index >= numbers.size()) {
        return !forward;
    }
    m_field = numbers.at(index);
    Carets all;
    for (const Range &field : std::as_const(m_fields)) {
        if (field.value == m_field) {
            all.append({field.to, field.from});
        }
    }
    if (m_field == 0) {
        m_fields.clear();
    }
    setCarets(all);
    return true;
}

void TextView::leaveFields()
{
    if (m_fields.isEmpty()) {
        return;
    }
    const auto [first, last] = std::minmax_element(m_fields.cbegin(), m_fields.cend(), [](const Range &a, const Range &b) { return a.from.line < b.from.line; });
    if (m_cursor.line < first->from.line || m_cursor.line > last->to.line) {
        m_fields.clear();
    }
}

// ---- keys that belong to the list, a tip or a snippet

bool TextView::assistKey(QKeyEvent *event)
{
    const auto held = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    const int key = event->key();
    if (key == Qt::Key_Space && held == Qt::ControlModifier) {
        askCompletion(QStringLiteral("user"));
        return true;
    }
    if (key == Qt::Key_Escape) {
        if (isCompleting()) {
            closeList();
            return true;
        }
        if (m_tip && m_tip->isVisible()) {
            hideTip();
            return true;
        }
        if (!m_fields.isEmpty()) {
            m_fields.clear();
            return m_more.isEmpty();
        }
        return false;
    }
    if (isCompleting() && !held) {
        switch (key) {
        case Qt::Key_Up: choose(m_chosen > 0 ? m_chosen - 1 : int(m_fitting.size()) - 1); return true;
        case Qt::Key_Down: choose(m_chosen + 1 < m_fitting.size() ? m_chosen + 1 : 0); return true;
        case Qt::Key_PageUp: choose(m_chosen - listRows); return true;
        case Qt::Key_PageDown: choose(m_chosen + listRows); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Tab: acceptCompletion(); return true;
        default: return false;
        }
    }
    if (key == Qt::Key_Tab && !held) {
        return nextField(true);
    }
    return key == Qt::Key_Backtab && !m_fields.isEmpty() && nextField(false);
}

/// The cursor has moved: what belonged to its old place goes.
void TextView::assistMoved()
{
    leaveFields();
    if (isCompleting()) {
        if (!inWord()) {
            closeList();
        } else if (m_incomplete && m_cursor != m_askedAt) {
            askCompletion(QStringLiteral("again")); // the old answer stays until the new one is there
            filterList();
        } else {
            filterList();
        }
    }
    ++m_hover;
    if (m_tipKind == Tip::Hover || (m_tipKind == Tip::Signature && m_cursor.line != m_tipAt.line)) {
        hideTip();
    }
}

// ---- tips

QString TextView::problems(const QList<Diagnostic> &list) const
{
    QStringList parts;
    for (const Diagnostic &one : list) {
        const QString colour = severityColor(one.severity, [this](const char *name, const char *other) { return color(name, other); }).name();
        const QString name = m_severities.value(int(one.severity) - 1);
        const QString origin = QStringList{one.source, one.code}.join(QLatin1Char(' ')).trimmed();
        parts << QStringLiteral("<p><span style=\"color:%1\">●</span> %2%3%4</p>").arg(colour, name.isEmpty() ? QString() : QStringLiteral("<b>%1</b> ").arg(name.toHtmlEscaped()), one.message.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")), origin.isEmpty() ? QString() : QStringLiteral(" <span style=\"color:%1\">%2</span>").arg(color("dim").name(), origin.toHtmlEscaped()));
    }
    return parts.join(QString());
}

void TextView::hoverAt(Position at, bool byMouse)
{
    m_byMouse = byMouse;
    m_hoverAt = at;
    m_hoverText = problems(m_document->notes().diagnosticsAt(at));
    if (!m_hoverText.isEmpty()) {
        m_tipAt = at;
        showTip(m_hoverText, Tip::Hover);
    }
    Q_EMIT hovered(++m_hover, int(at.line), int(at.column));
}

bool TextView::showHover(int request, const QString &html)
{
    if (request != m_hover || !m_document) {
        return false;
    }
    if (!html.isEmpty()) {
        m_tipAt = m_hoverAt;
        showTip(m_hoverText.isEmpty() ? html : m_hoverText + QStringLiteral("<hr>") + html, Tip::Hover);
    }
    return true;
}

void TextView::showSignature(const QString &html)
{
    if (html.isEmpty()) {
        if (m_tipKind == Tip::Signature) {
            hideTip();
        }
    } else if (m_document && !isCompleting()) {
        m_tipAt = m_cursor;
        showTip(html, Tip::Signature);
    }
}

bool TextView::showTipAt(Position at, const QString &html)
{
    if (!m_document || html.isEmpty() || placeRectangle(at).isNull()) {
        return false;
    }
    m_byMouse = false;
    m_tipAt = at;
    showTip(html, Tip::Hover);
    return true;
}

void TextView::showTip(const QString &html, Tip kind)
{
    if (!m_tip) {
        m_tip = new Popup(this);
        m_tipText = new TipDocument(this);
        m_tipText->setUndoRedoEnabled(false);
        m_tipText->setDocumentMargin(8);
        m_tip->draw = [this](QPainter *painter) {
            paintSurface(painter, m_tip);
            QAbstractTextDocumentLayout::PaintContext context;
            context.palette.setColor(QPalette::Text, color("text"));
            painter->setClipRect(QRectF(1, 1, m_tip->width() - 2, m_tip->height() - 2));
            painter->translate(0, -m_tipTop);
            m_tipText->documentLayout()->draw(painter, context);
        };
        m_tip->turned = [this](int rows) {
            m_tipTop = qBound<qreal>(0, m_tipTop + rows * m_row, qMax<qreal>(0, m_tipText->size().height() - m_tip->height()));
            m_tip->update();
        };
    }
    QFont font = QGuiApplication::font();
    font.setPixelSize(m_fontSize);
    m_tipText->setDefaultFont(font);
    m_tipText->setDefaultStyleSheet(QStringLiteral("pre, code { font-family: \"%1\"; } a { color: %2; }").arg(m_font.family(), color("key", "text").name()));
    m_tipText->setHtml(html);
    m_tipTop = 0;
    m_tipKind = kind;
    m_tip->setVisible(true);
    placePopups();
    m_tip->update();
    Q_EMIT tipChanged();
}

void TextView::hideTip()
{
    m_tipKind = Tip::None;
    if (m_tip && m_tip->isVisible()) {
        m_tip->setVisible(false);
        Q_EMIT tipChanged();
    }
}

QString TextView::tip() const { return m_tip && m_tip->isVisible() ? m_tipText->toPlainText() : QString(); }

/// Below the place they belong to, or above it if there is more room.
void TextView::placePopups()
{
    const qreal wide = width() - 20;
    const qreal tall = QQuickItem::height();
    const auto put = [&](Popup *popup, QSizeF size, QRectF at, bool above) {
        const qreal low = tall - at.bottom() - 6;
        const qreal high = at.top() - 6;
        const bool over = above ? high >= size.height() || high > low : low < size.height() && high > low;
        size.setHeight(qMin(size.height(), qMax(over ? high : low, m_row * 2)));
        popup->setSize(size);
        popup->setPosition({qBound<qreal>(4, at.x(), qMax<qreal>(4, width() - size.width() - 16)), over ? at.top() - size.height() - 2 : at.bottom() + 2});
    };
    if (isCompleting()) {
        qreal longestLabel = 0;
        const QFontMetricsF metrics(m_font);
        for (qsizetype i = 0; i < qMin<qsizetype>(m_fitting.size(), 200); ++i) {
            const Completion &item = m_items.at(m_fitting.at(i));
            longestLabel = qMax(longestLabel, metrics.horizontalAdvance(item.label) + (item.detail.isEmpty() ? 0 : metrics.horizontalAdvance(item.detail.left(60)) + 24));
        }
        QRectF at = rectangle(m_wordAt, false);
        if (at.x() < 0) {
            closeList();
            return;
        }
        at.translate(-m_row - 8, 0);
        put(m_list, {qBound<qreal>(160, longestLabel + m_row + 32, qMax<qreal>(160, wide)), qMin<qsizetype>(listRows, m_fitting.size()) * m_row + 8}, at, false);
    }
    if (m_tip && m_tip->isVisible()) {
        m_tipText->setTextWidth(-1);
        m_tipText->setTextWidth(qMin(m_tipText->idealWidth(), qMin<qreal>(m_fontSize * 42, wide)));
        const QSizeF size(m_tipText->size().width(), qMin(m_tipText->size().height(), tall * 0.45));
        if (m_tipKind == Tip::Documentation && isCompleting()) {
            const qreal right = m_list->x() + m_list->width() + 4;
            const bool fits = right + size.width() < width() - 12;
            if (fits || m_list->x() - size.width() - 4 > 0) {
                m_tip->setSize({size.width(), qMin(size.height(), qMax(m_list->height(), tall - m_list->y() - 6))});
                m_tip->setPosition({fits ? right : m_list->x() - size.width() - 4, m_list->y()});
            } else {
                put(m_tip, size, QRectF(m_list->position(), m_list->size()), false);
            }
            return;
        }
        const QRectF at = rectangle(m_tipAt, false);
        if (at.x() < 0) {
            hideTip();
            return;
        }
        put(m_tip, size, at, m_tipKind == Tip::Signature);
    }
}

void TextView::paintSurface(QPainter *painter, const Popup *popup) const
{
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(color("dim"));
    painter->setBrush(color("popup", "line"));
    painter->drawRoundedRect(QRectF(0.5, 0.5, popup->width() - 1, popup->height() - 1), 5, 5);
}

void TextView::paintList(QPainter *painter) const
{
    paintSurface(painter, m_list);
    painter->setFont(m_font);
    static const QHash<QString, QPair<QChar, const char *>> signs{
        {QStringLiteral("function"), {QLatin1Char('f'), "function"}}, {QStringLiteral("method"), {QLatin1Char('m'), "function"}}, {QStringLiteral("constructor"), {QLatin1Char('m'), "function"}},
        {QStringLiteral("class"), {QLatin1Char('C'), "type"}}, {QStringLiteral("struct"), {QLatin1Char('S'), "type"}}, {QStringLiteral("interface"), {QLatin1Char('I'), "type"}}, {QStringLiteral("enum"), {QLatin1Char('E'), "type"}}, {QStringLiteral("type"), {QLatin1Char('T'), "type"}},
        {QStringLiteral("variable"), {QLatin1Char('v'), "key"}}, {QStringLiteral("field"), {QLatin1Char('v'), "key"}}, {QStringLiteral("property"), {QLatin1Char('p'), "key"}}, {QStringLiteral("constant"), {QLatin1Char('c'), "number"}},
        {QStringLiteral("keyword"), {QLatin1Char('k'), "keyword"}}, {QStringLiteral("snippet"), {QChar(0x2026), "string"}}, {QStringLiteral("module"), {QLatin1Char('M'), "heading"}}};
    const qreal wide = m_list->width();
    const int visible = int((m_list->height() - 8) / m_row);
    for (int i = 0; i < visible && m_listTop + i < m_fitting.size(); ++i) {
        const Completion &item = m_items.at(m_fitting.at(m_listTop + i));
        const QRectF row(4, 4 + i * m_row, wide - 8, m_row);
        if (m_listTop + i == m_chosen) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(color("selection"));
            painter->drawRoundedRect(row, 3, 3);
        }
        const auto sign = signs.value(item.kind, {QChar(0xb7), "dim"});
        painter->setPen(color(sign.second, "dim"));
        painter->drawText(QRectF(row.x(), row.y(), m_row, m_row), Qt::AlignCenter, sign.first);
        painter->setPen(color("text"));
        const QRectF text = row.adjusted(m_row + 4, 0, -10, 0);
        QRectF used;
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, item.label, &used);
        const QRectF rest(used.right() + 16, row.y(), text.right() - used.right() - 16, m_row);
        if (!item.detail.isEmpty() && rest.width() > m_digit * 4) {
            QColor faint = color("text");
            faint.setAlphaF(0.65f);
            painter->setPen(faint);
            painter->drawText(rest, Qt::AlignVCenter | Qt::AlignRight | Qt::TextSingleLine, QFontMetricsF(m_font).elidedText(item.detail.simplified(), Qt::ElideRight, rest.width()));
        }
    }
    if (m_fitting.size() > visible) { // where in the list this is
        const qreal tall = m_list->height() - 8;
        painter->setPen(Qt::NoPen);
        painter->setBrush(color("dim"));
        painter->drawRoundedRect(QRectF(wide - 7, 4 + tall * m_listTop / m_fitting.size(), 3, qMax<qreal>(8, tall * visible / m_fitting.size())), 1.5, 1.5);
    }
}

// ---- hints, underlines and signs beside the text

/// Colours of the server and underlines of diagnostics for one line, over those of the language.
QColor TextView::noteColor(const QString &name) const
{
    static const QHash<QString, const char *> styles{
        {QStringLiteral("class"), "type"}, {QStringLiteral("enum"), "type"}, {QStringLiteral("interface"), "type"}, {QStringLiteral("struct"), "type"}, {QStringLiteral("typeParameter"), "type"},
        {QStringLiteral("method"), "function"}, {QStringLiteral("event"), "function"}, {QStringLiteral("macro"), "function"}, {QStringLiteral("property"), "key"}, {QStringLiteral("decorator"), "function"},
        {QStringLiteral("enumMember"), "number"}, {QStringLiteral("modifier"), "keyword"}, {QStringLiteral("regexp"), "string"}};
    return color(name.toUtf8().constData(), styles.value(name, nullptr));
}

void TextView::decorate(qsizetype line, qsizetype size, QList<QTextLayout::FormatRange> &formats) const
{
    const Notes &notes = m_document->notes();
    const auto add = [&](const Range &range, const QTextCharFormat &format, qsizetype least) {
        const qsizetype start = range.from.line < line ? 0 : range.from.column;
        const qsizetype end = qMin(size, range.to.line > line ? size : qMax(range.to.column, start + least));
        const qsizetype from = shown(line, end > start ? start : qMax<qsizetype>(0, end - least));
        formats.append({int(from), int(shown(line, end) - from), format});
    };
    for (const Range &range : notes.colorsIn(line)) {
        const QColor colour = noteColor(notes.colorName(range.value));
        if (colour.isValid()) {
            QTextCharFormat format;
            format.setForeground(colour);
            add(range, format, 0);
        }
    }
    const QList<Diagnostic> all = notes.diagnostics();
    for (auto one = all.crbegin(); one != all.crend(); ++one) { // errors last, over the others
        if (one->range.from.line <= line && one->range.to.line >= line) {
            QTextCharFormat format;
            format.setUnderlineStyle(one->severity == Severity::Hint ? QTextCharFormat::DotLine : QTextCharFormat::WaveUnderline);
            format.setUnderlineColor(severityColor(one->severity, [this](const char *name, const char *other) { return color(name, other); }));
            add(one->range, format, 1);
        }
    }
}

qreal TextView::marksWidth() const { return m_document && (m_showMarks || m_document->notes().hasMarks()) ? m_row : 0; }

/// Breakpoint, stop line, bookmark, the worst diagnostic, and a bar for changes. Shapes differ, not only colours.
void TextView::paintMarks(QPainter *painter, qsizetype line, qreal y, qreal tall, const QHash<qsizetype, Severity> &worst) const
{
    const Notes &notes = m_document->notes();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    const qreal size = m_row * 0.3;
    const QPointF middle(m_row / 2 + 1, y + m_row / 2);
    const auto severity = worst.constFind(line);
    if (notes.hasMark(Mark::Bookmark, line)) {
        painter->setBrush(color("bookmark", "key"));
        painter->drawPolygon(QPolygonF{middle + QPointF(-size * 0.8, -size), middle + QPointF(size * 0.8, -size), middle + QPointF(size * 0.8, size), middle + QPointF(0, size * 0.4), middle + QPointF(-size * 0.8, size)});
    }
    if (severity != worst.cend() && !notes.hasMark(Mark::Breakpoint, line)) {
        painter->setBrush(severityColor(*severity, [this](const char *name, const char *other) { return color(name, other); }));
        if (*severity == Severity::Error) { // a square on its corner
            painter->drawPolygon(QPolygonF{middle + QPointF(0, -size), middle + QPointF(size, 0), middle + QPointF(0, size), middle + QPointF(-size, 0)});
        } else if (*severity == Severity::Warning) {
            painter->drawPolygon(QPolygonF{middle + QPointF(0, -size), middle + QPointF(size, size * 0.8), middle + QPointF(-size, size * 0.8)});
        } else {
            painter->drawRect(QRectF(middle.x() - size * 0.25, middle.y() - size, size * 0.5, size * 2));
        }
    }
    if (notes.hasMark(Mark::Breakpoint, line)) {
        painter->setBrush(color("breakpoint", "removed"));
        painter->drawEllipse(middle, size * 1.1, size * 1.1);
    }
    if (notes.hasMark(Mark::Stop, line)) {
        painter->setBrush(color("stop", "number"));
        painter->drawPolygon(QPolygonF{middle + QPointF(-size * 0.8, -size), middle + QPointF(size, 0), middle + QPointF(-size * 0.8, size)});
    }
    for (const Range &change : notes.changes()) {
        if (line < change.from.line || line > change.to.line) {
            continue;
        }
        const qreal x = margin() - 4;
        if (change.value == int(ChangeKind::Removed)) { // something was here, above this line
            painter->setBrush(color("removed"));
            painter->drawPolygon(QPolygonF{QPointF(x - 2, y - 4), QPointF(x + 4, y), QPointF(x - 2, y + 4)});
        } else {
            painter->fillRect(QRectF(x, y, change.value == int(ChangeKind::Added) ? 3 : 2, tall), change.value == int(ChangeKind::Added) ? color("added") : color("changed", "key"));
        }
    }
    painter->restore();
}

/// Goes to the next line with a sign of this kind, around the end.
void TextView::nextMark(const QList<Position> &places, bool forward)
{
    if (places.isEmpty()) {
        return;
    }
    QList<Position> sorted = places;
    std::sort(sorted.begin(), sorted.end());
    Position to = forward ? sorted.first() : sorted.last();
    if (forward) {
        const auto next = std::upper_bound(sorted.cbegin(), sorted.cend(), m_cursor);
        to = next == sorted.cend() ? to : *next;
    } else {
        const auto next = std::lower_bound(sorted.cbegin(), sorted.cend(), m_cursor);
        to = next == sorted.cbegin() ? to : *(next - 1);
    }
    select(to, to);
}
} // namespace tdxtext
