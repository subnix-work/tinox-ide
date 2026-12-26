#include "view.h"
#include "structure.h"

#include <QCursor>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace tdxtext
{
namespace
{
constexpr qsizetype near = 500; // lines to look for the other bracket in
} // namespace

TextView::TextView(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton | Qt::RightButton);
    setFlag(ItemAcceptsInputMethod);
    setFlag(ItemClipsChildrenToShape);
    setAcceptHoverEvents(true);
    setActiveFocusOnTab(true);
    setCursor(Qt::IBeamCursor);
    setOpaquePainting(true);
    m_drag.setInterval(40);
    connect(&m_drag, &QTimer::timeout, this, [this] {
        const qreal beyond = m_mouse.y() < 0 ? m_mouse.y() : m_mouse.y() > QQuickItem::height() ? m_mouse.y() - QQuickItem::height() : 0;
        if (beyond != 0) {
            scrollBy(qBound(-10 * m_row, beyond, 10 * m_row));
            grow(at(m_mouse));
        }
    });
    m_rest.setSingleShot(true);
    m_rest.setInterval(450);
    connect(&m_rest, &QTimer::timeout, this, &TextView::rest);
    m_count.setSingleShot(true);
    m_count.setInterval(150);
    connect(&m_count, &QTimer::timeout, this, &TextView::count);
    measure();
}

TextView::~TextView()
{
    if (m_counting) {
        *m_counting = false;
    }
}

// ---- document and options

void TextView::keep()
{
    if (m_document) {
        m_document->view = {m_cursor, m_anchor, more(), m_folds, m_top, m_offset, m_left};
    }
}

void TextView::setDocumentObject(QObject *object)
{
    auto *document = qobject_cast<Document *>(object);
    if (document == m_document) {
        return;
    }
    keep();
    if (m_document) {
        m_document->disconnect(this);
        m_document->notes().disconnect(this);
    }
    m_document = document;
    closeList();
    hideTip();
    m_fields.clear();
    m_folds.all.clear();
    m_hidden.clear();
    m_more.clear();
    m_preedit.clear();
    m_dragging = false;
    m_goal = -1;
    if (document) {
        const auto &view = document->view;
        m_folds = view.folds;
        hide();
        restore(view.cursor, view.anchor, view.more);
        m_top = view.top;
        m_offset = view.offset;
        m_left = view.left;
        connect(document, &Document::edited, this, &TextView::follow);
        connect(document, &Document::committed, this, [this] {
            if (!m_editing) { // by someone else
                settle();
                Q_EMIT cursorChanged();
            }
        });
        connect(document, &Document::wasReset, this, [this] {
            closeList();
            hideTip();
            m_fields.clear();
            m_folds.all.clear();
            hide();
            restore(m_document->view.cursor, m_document->view.anchor, {});
            m_top = m_document->view.top;
            m_offset = m_document->view.offset;
            m_count.start();
            relayout();
            Q_EMIT cursorChanged();
        });
        connect(&document->notes(), &Notes::changed, this, &TextView::relayout);
        connect(document, &Document::languageChanged, this, &TextView::relayout);
        connect(document, &Document::stateChanged, this, &TextView::stateChanged);
        connect(document, &QObject::destroyed, this, [this] {
            m_laid.clear();
            m_folds.all.clear();
            m_hidden.clear();
        });
    }
    m_count.start();
    relayout();
    Q_EMIT documentChanged();
    Q_EMIT stateChanged();
    Q_EMIT cursorChanged();
}

void TextView::setFontSize(int size)
{
    m_fontSize = qBound(6, size, 72);
    measure();
    Q_EMIT optionsChanged();
}

void TextView::setWrap(bool on)
{
    m_wrap = on;
    m_left = 0;
    m_offset = 0;
    relayout();
    Q_EMIT optionsChanged();
}

void TextView::setLineNumbers(bool on)
{
    m_numbers = on;
    relayout();
    Q_EMIT optionsChanged();
}

void TextView::setFolding(bool on)
{
    m_folding = on;
    if (!on) {
        unfoldAll();
    }
    relayout();
    Q_EMIT optionsChanged();
}

void TextView::setShowMarks(bool on)
{
    m_showMarks = on;
    relayout();
    Q_EMIT optionsChanged();
}

void TextView::setTabWidth(int width)
{
    m_tabWidth = qBound(1, width, 16);
    relayout();
    Q_EMIT optionsChanged();
}

void TextView::setColors(const QVariantMap &colors)
{
    m_colors = colors;
    relayout();
    Q_EMIT optionsChanged();
}

QColor TextView::color(const char *name, const char *otherwise) const
{
    const QColor found = m_colors.value(QLatin1String(name)).value<QColor>();
    return found.isValid() || !otherwise ? found : color(otherwise);
}

void TextView::measure()
{
    m_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_font.setPixelSize(m_fontSize);
    const QFontMetricsF metrics(m_font);
    m_row = std::ceil(metrics.height() * 1.15);
    m_ascent = std::round((m_row - metrics.height()) / 2);
    m_digit = metrics.horizontalAdvance(QLatin1Char('0'));
    relayout();
}

// ---- layout

qreal TextView::margin() const
{
    const qreal arrows = (m_folding ? m_row * 0.6 : 0) + marksWidth();
    if (!m_numbers || !m_document) {
        return 10 + arrows;
    }
    return std::ceil(m_digit * qMax<qsizetype>(3, QString::number(buffer().lineCount()).size())) + 28 + arrows;
}

/// A column with the hints before it, which are shown but not part of the text.
qsizetype TextView::hinted(qsizetype line, qsizetype column) const
{
    qsizetype more = 0;
    for (const InlineHint &hint : m_document->notes().hintsIn(line)) {
        const qsizetype at = hint.place.from.column;
        more += at < column || (at == column && hint.before) ? hint.text.size() : 0;
    }
    return column + more;
}

// While an input method composes text, it is part of what is shown but not of the document.
qsizetype TextView::shown(qsizetype line, qsizetype column) const
{
    const bool behind = !m_preedit.isEmpty() && line == m_cursor.line && column > m_cursor.column;
    return hinted(line, qMin(column, longest)) + (behind ? m_preedit.size() : 0);
}

qsizetype TextView::unshown(qsizetype line, qsizetype column) const
{
    if (!m_preedit.isEmpty() && line == m_cursor.line) {
        const qsizetype place = hinted(line, m_cursor.column);
        column = column > place ? qMax(place, column - m_preedit.size()) : column;
    }
    qsizetype more = 0;
    for (const InlineHint &hint : m_document->notes().hintsIn(line)) {
        const qsizetype at = hint.place.from.column + more;
        if (column <= at) {
            break;
        }
        if (column < at + hint.text.size()) {
            return hint.place.from.column;
        }
        more += hint.text.size();
    }
    return column - more;
}

const TextView::Laid &TextView::laid(qsizetype line) const
{
    if (const auto found = m_laid.constFind(line); found != m_laid.cend()) {
        return **found;
    }
    if (m_laid.size() > 600) {
        m_laid.clear();
    }
    QString text = buffer().line(line).left(longest);
    // Qt would begin new lines at these.
    text.replace(QChar::LineSeparator, QChar(0x2424)).replace(QChar::ParagraphSeparator, QChar(0x2424));
    QList<QTextLayout::FormatRange> formats;
    static const char *const names[] = {"text", "comment", "string", "number", "keyword", "type", "function", "key", "heading", "added", "removed"};
    if (buffer().line(line).size() <= longest) {
        const QList<Span> spans = m_document->spans(line);
        for (const Span &span : spans) {
            QTextCharFormat format;
            format.setForeground(color(names[int(span.style)]));
            const qsizetype start = shown(line, span.start);
            formats.append({int(start), int(shown(line, span.start + span.length) - start), format});
        }
        decorate(line, text.size(), formats);
    }
    const QList<InlineHint> hints = m_document->notes().hintsIn(line);
    for (auto hint = hints.crbegin(); hint != hints.crend(); ++hint) { // from the end, so that places stay valid
        if (hint->place.from.column <= text.size()) {
            text.insert(hint->place.from.column, hint->text);
        }
    }
    qsizetype added = 0;
    for (const InlineHint &hint : hints) {
        QTextCharFormat format;
        format.setForeground(color("inlineHint", "dim"));
        format.setBackground(color("line"));
        format.setFontItalic(true);
        format.setUnderlineStyle(QTextCharFormat::NoUnderline);
        formats.append({int(hint.place.from.column + added), int(hint.text.size()), format});
        added += hint.text.size();
    }
    if (!m_preedit.isEmpty() && line == m_cursor.line) {
        const qsizetype place = qMin(hinted(line, m_cursor.column), text.size());
        text.insert(place, m_preedit);
        QTextCharFormat underlined;
        underlined.setFontUnderline(true);
        formats.append({int(place), int(m_preedit.size()), underlined});
        for (QTextLayout::FormatRange range : m_preeditFormats) {
            range.start += int(place);
            formats.append(range);
        }
    }
    auto made = std::make_shared<Laid>();
    made->layout = std::make_unique<QTextLayout>(text, m_font);
    QTextOption option;
    option.setWrapMode(m_wrap ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
    option.setTabStopDistance(m_tabWidth * m_digit);
    made->layout->setTextOption(option);
    made->layout->setCacheEnabled(true);
    made->layout->setFormats(formats);
    made->layout->beginLayout();
    const qreal width = qMax<qreal>(m_digit * 4, QQuickItem::width() - margin() - 12);
    int rows = 0;
    for (QTextLine row = made->layout->createLine(); row.isValid(); row = made->layout->createLine()) {
        row.setLineWidth(m_wrap ? width : 1e7);
        row.setPosition({0, rows * m_row + m_ascent});
        m_widest = qMax(m_widest, row.naturalTextWidth());
        ++rows;
    }
    made->layout->endLayout();
    made->rows = qMax(rows, 1);
    made->folds = m_folding && canFold(*m_document, line, m_tabWidth);
    m_laid.insert(line, made);
    return *made;
}

void TextView::relayout()
{
    m_laid.clear();
    m_widest = 0;
    settle();
}

// Keeps the visible part inside the text, and tells everyone about it.
void TextView::settle()
{
    if (m_document) {
        const qsizetype count = buffer().lineCount();
        m_cursor = buffer().clamp(m_cursor);
        m_anchor = buffer().clamp(m_anchor);
        m_top = shownLine(qBound<qsizetype>(0, m_top, count - 1));
        while (m_offset < 0 && m_top > 0) {
            m_top = previous(m_top);
            m_offset += height(m_top);
        }
        m_offset = qMax<qreal>(m_offset, 0);
        while (next(m_top) < count && m_offset >= height(m_top)) {
            m_offset -= height(m_top);
            m_top = next(m_top);
        }
        // The last line does not go above the lower edge.
        qreal room = QQuickItem::height() - 6 + m_offset;
        for (qsizetype line = m_top; line < count && room > 0; line = next(line)) {
            room -= height(line);
        }
        if (room > 0) {
            m_offset -= room;
            while (m_offset < 0 && m_top > 0) {
                m_top = previous(m_top);
                m_offset += height(m_top);
            }
            m_offset = qMax<qreal>(m_offset, 0);
        }
        if (!m_wrap) {
            m_left = qBound<qreal>(0, m_left, qMax<qreal>(0, m_widest + margin() + 40 - width()));
        }
        m_cursorRectangle = rectangle(m_cursor, true);
        m_moreRectangles.clear();
        for (const Extra &extra : std::as_const(m_more)) {
            if (const QRectF found = rectangle(extra.cursor, false); found.x() >= 0) {
                m_moreRectangles.append(found);
            }
        }
    }
    placePopups();
    keep();
    update();
    Q_EMIT viewChanged();
}

/// Where a cursor is drawn; outside if it cannot be seen.
QRectF TextView::rectangle(Position place, bool main) const
{
    const QRectF nowhere(-10, -10, 2, m_row);
    if (place.line < m_top || isHidden(place.line)) {
        return nowhere;
    }
    qreal y = -m_offset;
    for (qsizetype i = m_top; i < place.line && y < QQuickItem::height(); i = next(i)) {
        y += height(i);
    }
    if (y >= QQuickItem::height()) {
        return nowhere;
    }
    const int column = int(shown(place.line, place.column)) + (main && !m_preedit.isEmpty() ? m_preeditCursor : 0);
    const QTextLine row = laid(place.line).layout->lineForTextPosition(column);
    if (!row.isValid()) {
        return nowhere;
    }
    const QRectF found(textLeft() + row.cursorToX(column), y + row.lineNumber() * m_row, 2, m_row);
    return found.x() < margin() - 1 ? nowhere : found; // it may be scrolled out sideways
}

void TextView::scrollBy(qreal pixels)
{
    m_offset += pixels;
    if (m_tipKind == Tip::Hover) {
        hideTip();
    }
    settle();
}

void TextView::reveal(bool centre)
{
    if (!m_document) {
        return;
    }
    show(m_cursor.line);
    const Laid &line = laid(m_cursor.line);
    const int column = int(shown(m_cursor.line, m_cursor.column)) + (m_preedit.isEmpty() ? 0 : m_preeditCursor);
    const QTextLine row = line.layout->lineForTextPosition(column);
    const qreal inside = row.isValid() ? row.lineNumber() * m_row : 0;
    const qreal page = qMax(QQuickItem::height() - 6, m_row);
    bool below = false;
    if (m_cursor.line >= m_top) {
        qreal y = -m_offset;
        for (qsizetype i = m_top; i < m_cursor.line && y < page; i = next(i)) {
            y += height(i);
        }
        below = y + inside + m_row > page;
    }
    const bool above = m_cursor.line < m_top || (m_cursor.line == m_top && inside < m_offset);
    if (above || below) {
        m_top = m_cursor.line;
        m_offset = inside - (centre ? page / 3 : above ? 0 : page - m_row);
        for (int steps = 0; m_offset < 0 && m_top > 0 && steps < 1000; ++steps) {
            m_top = previous(m_top);
            m_offset += height(m_top);
        }
    }
    if (!m_wrap && row.isValid()) {
        const qreal x = row.cursorToX(column);
        const qreal room = width() - margin() - 30;
        if (x < m_left) {
            m_left = qMax<qreal>(0, x - room / 4);
        } else if (x > m_left + room) {
            m_left = x - room * 3 / 4;
        }
    }
    settle();
}

qsizetype TextView::lineAt(qreal wanted, qreal *top) const
{
    qreal y = -m_offset;
    qsizetype line = m_top;
    while (next(line) < buffer().lineCount() && y + height(line) <= wanted) {
        y += height(line);
        line = next(line);
    }
    *top = y;
    return line;
}

QRectF TextView::placeRectangle(Position place) const
{
    if (!m_document || width() <= 0 || QQuickItem::height() <= 0 || buffer().clamp(place) != place) {
        return {};
    }
    const QRectF found = rectangle(place, false);
    return found.x() < 0 || found.x() > width() ? QRectF() : found;
}

Position TextView::at(QPointF point) const
{
    qreal y = 0;
    const qsizetype line = lineAt(point.y(), &y);
    const Laid &found = laid(line);
    const QTextLine row = found.layout->lineAt(qBound(0, int((point.y() - y) / m_row), found.rows - 1));
    return buffer().clamp({line, row.isValid() ? unshown(line, row.xToCursor(point.x() - textLeft())) : 0});
}

qreal TextView::position() const
{
    return m_document ? (qreal(m_top - hiddenBefore(m_top)) + m_offset / height(m_top)) / qreal(shownCount()) : 0;
}

qreal TextView::pageSize() const
{
    if (!m_document) {
        return 1;
    }
    qreal room = QQuickItem::height() - 6 + m_offset;
    qreal lines = -m_offset / height(m_top);
    for (qsizetype i = m_top; i < buffer().lineCount() && room > 0; i = next(i)) {
        const qreal tall = height(i);
        lines += qMin<qreal>(1, room / tall);
        room -= tall;
    }
    return qMin<qreal>(1, lines / qreal(shownCount()));
}

qreal TextView::sidePosition() const { return m_wrap ? 0 : m_left / qMax<qreal>(1, m_widest + margin() + 40); }
qreal TextView::sideSize() const { return m_wrap ? 1 : qMin<qreal>(1, width() / qMax<qreal>(1, m_widest + margin() + 40)); }

void TextView::scrollTo(qreal position)
{
    if (m_document) {
        const qreal line = qBound<qreal>(0, position, 1) * qreal(shownCount());
        m_top = qMin(shownAt(qsizetype(line)), shownLine(buffer().lineCount() - 1));
        m_offset = (line - std::floor(line)) * height(m_top);
        settle();
    }
}

void TextView::scrollSideways(qreal position)
{
    m_left = position * (m_widest + margin() + 40);
    settle();
}

// ---- folding: m_folds is what the user has folded, m_hidden the lines that this hides

void TextView::hide()
{
    m_folds.all.removeIf([](const Range &fold) { return fold.to.line <= fold.from.line; });
    std::sort(m_folds.all.begin(), m_folds.all.end(), [](const Range &a, const Range &b) { return a.from < b.from; });
    m_hidden.clear();
    qsizetype before = 0;
    for (const Range &fold : std::as_const(m_folds.all)) {
        if (!m_hidden.isEmpty() && fold.from.line <= m_hidden.last().last) {
            if (fold.to.line > m_hidden.last().last) { // two folds that share lines
                before += fold.to.line - m_hidden.last().last;
                m_hidden.last().last = fold.to.line;
            }
            continue;
        }
        m_hidden.append({fold.from.line + 1, fold.to.line, before});
        before += fold.to.line - fold.from.line;
    }
}

/// The last hidden piece that begins at or before a line.
const TextView::Hidden *TextView::hiddenNear(qsizetype line) const
{
    const auto after = std::upper_bound(m_hidden.cbegin(), m_hidden.cend(), line, [](qsizetype wanted, const Hidden &one) { return wanted < one.first; });
    return after == m_hidden.cbegin() ? nullptr : &*(after - 1);
}

bool TextView::isHidden(qsizetype line) const
{
    const Hidden *found = hiddenNear(line);
    return found && line <= found->last;
}

qsizetype TextView::next(qsizetype line) const
{
    const Hidden *found = hiddenNear(line + 1);
    return found && line + 1 <= found->last ? found->last + 1 : line + 1;
}

qsizetype TextView::previous(qsizetype line) const { return shownLine(line - 1); }

/// The line itself, or the one it is folded into.
qsizetype TextView::shownLine(qsizetype line) const
{
    const Hidden *found = hiddenNear(line);
    return found && line <= found->last ? found->first - 1 : line;
}

qsizetype TextView::hiddenBefore(qsizetype line) const
{
    const Hidden *found = hiddenNear(line);
    return found ? found->before + qMin(line, found->last) - found->first + 1 : 0;
}

qsizetype TextView::shownCount() const { return buffer().lineCount() - hiddenBefore(buffer().lineCount()); }

/// The line that is number `index` of those shown.
qsizetype TextView::shownAt(qsizetype index) const
{
    const auto after = std::upper_bound(m_hidden.cbegin(), m_hidden.cend(), index, [](qsizetype wanted, const Hidden &one) { return wanted < one.first - one.before; });
    if (after == m_hidden.cbegin()) {
        return index;
    }
    const Hidden &last = *(after - 1);
    return index + last.before + last.last - last.first + 1;
}

/// Unfolds whatever hides a line.
void TextView::show(qsizetype line)
{
    if (isHidden(line)) {
        m_folds.all.removeIf([line](const Range &fold) { return line > fold.from.line && line <= fold.to.line; });
        hide();
    }
}

void TextView::fold(int number)
{
    const qsizetype line = number - 1;
    if (!m_document || !m_folding || line < 0 || line >= buffer().lineCount()) {
        return;
    }
    if (m_folds.all.removeIf([line](const Range &fold) { return fold.from.line == line; }) == 0) {
        const qsizetype end = foldEnd(*m_document, line, m_tabWidth);
        if (end == line) {
            return;
        }
        m_folds.all.append(Range{{line, 0}, {end, 0}});
    }
    hide();
    climb();
    settle();
    Q_EMIT cursorChanged();
}

/// The line to fold for a cursor in `line`: this one, the next one if only that has the bracket, or the one around it.
qsizetype TextView::foldNear(qsizetype line) const
{
    if (next(line) != line + 1 || canFold(*m_document, line, m_tabWidth)) {
        return line;
    }
    if (line + 1 < buffer().lineCount() && QStringLiteral("([{").contains(QStringView(buffer().line(line + 1)).trimmed().left(1)) && !buffer().line(line + 1).trimmed().isEmpty() && canFold(*m_document, line + 1, m_tabWidth)) {
        return line + 1;
    }
    for (qsizetype i = line - 1; i >= 0 && i > line - 5000; --i) {
        if (canFold(*m_document, i, m_tabWidth) && foldEnd(*m_document, i, m_tabWidth) >= line) {
            return i;
        }
    }
    return line;
}

void TextView::foldAll()
{
    if (!m_document || !m_folding) {
        return;
    }
    m_folds.all.clear();
    const auto all = folds(*m_document, m_tabWidth);
    for (const auto &[from, to] : all) {
        m_folds.all.append(Range{{from, 0}, {to, 0}});
    }
    hide();
    climb();
    reveal();
    Q_EMIT cursorChanged();
}

void TextView::unfoldAll()
{
    m_folds.all.clear();
    hide();
    settle();
}

/// Cursors in what has just been folded go to the end of the line that is left of it.
void TextView::climb()
{
    const auto up = [this](Position &cursor, Position &anchor) {
        if (isHidden(cursor.line) || isHidden(anchor.line)) {
            const qsizetype line = shownLine(cursor.line);
            cursor = anchor = {line, buffer().line(line).size()};
        }
    };
    up(m_cursor, m_anchor);
    for (Extra &extra : m_more) {
        up(extra.cursor, extra.anchor);
    }
    unite();
}

void TextView::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickPaintedItem::geometryChange(now, before);
    // Who sees the cursor goes on seeing it, for example when a bar opens below the text.
    const bool seen = m_document && m_cursorRectangle.y() >= 0 && QRectF({}, before.size()).contains(m_cursorRectangle);
    if (now.width() != before.width() && m_wrap) {
        relayout();
    } else {
        settle();
    }
    if (seen && now.height() > m_row) {
        reveal();
    }
}

void TextView::paint(QPainter *painter)
{
    painter->fillRect(QRectF(0, 0, width(), QQuickItem::height()), color("background"));
    if (!m_document) {
        return;
    }
    const Carets all = carets();
    const QColor dim = color("dim");
    const qreal edge = margin();
    const auto pair = m_document->language().isPlain() || !all.first().empty() ? std::nullopt : pairAt(*m_document, m_cursor, near);
    QTextCharFormat matched;
    matched.setBackground(color("match"));
    QTextCharFormat bracket;
    bracket.setBackground(color("bracket", "selection"));
    const bool signs = marksWidth() > 0;
    QHash<qsizetype, Severity> worst;
    const QList<Diagnostic> diagnostics = signs ? m_document->notes().diagnostics() : QList<Diagnostic>();
    for (const Diagnostic &one : diagnostics) { // the worst come first
        if (!worst.contains(shownLine(one.range.from.line))) {
            worst.insert(shownLine(one.range.from.line), one.severity);
        }
    }
    qreal y = -m_offset;
    for (qsizetype i = m_top; i < buffer().lineCount() && y < QQuickItem::height(); i = next(i)) {
        const Laid &line = laid(i);
        const qreal tall = height(i);
        if (i == m_cursor.line && m_cursor == m_anchor) {
            painter->fillRect(QRectF(0, y, width(), tall), color("line"));
        }
        if (m_document->notes().hasMark(Mark::Stop, i)) {
            painter->fillRect(QRectF(edge - 2, y, width(), tall), color("stopLine", "match"));
        }
        QList<QTextLayout::FormatRange> marks;
        if (!m_pattern.pattern().isEmpty()) {
            auto found = m_pattern.globalMatch(buffer().line(i).left(longest));
            for (int n = 0; found.hasNext() && n < 2000; ++n) {
                const auto match = found.next();
                const qsizetype start = shown(i, match.capturedStart());
                marks.append({int(start), int(shown(i, match.capturedEnd()) - start), matched});
            }
        }
        if (pair) {
            for (const Position &place : {pair->open, pair->close}) {
                if (place.line == i && place.column < longest) {
                    marks.append({int(shown(i, place.column)), 1, bracket});
                }
            }
        }
        painter->save();
        painter->setClipRect(QRectF(edge - 2, y, width() - edge + 2, tall));
        for (const Caret &caret : all) {
            paintSelection(painter, i, y, caret, marks);
        }
        painter->setPen(color("text"));
        line.layout->draw(painter, QPointF(textLeft(), y), marks);
        const bool folded = next(i) != i + 1;
        if (folded) {
            const QRectF box = foldBox(i, y);
            painter->setPen(dim);
            painter->drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
            painter->setFont(m_font);
            painter->drawText(box.translated(0, -m_row * 0.12), Qt::AlignCenter, QStringLiteral("…"));
        }
        painter->restore();
        if (m_numbers) {
            painter->setFont(m_font);
            painter->setPen(i == m_cursor.line ? color("text") : dim);
            painter->drawText(QRectF(0, y, edge - 14 - (m_folding ? m_row * 0.6 : 0), m_row), Qt::AlignRight | Qt::AlignVCenter, QString::number(i + 1));
        }
        if (signs || !m_document->notes().changes().isEmpty()) {
            paintMarks(painter, i, y, tall, worst);
        }
        if (line.folds || folded) {
            paintArrow(painter, y, folded);
        }
        y += tall;
    }
}

void TextView::paintSelection(QPainter *painter, qsizetype number, qreal y, const Caret &caret, QList<QTextLayout::FormatRange> &marks) const
{
    const Position from = caret.first();
    const Position to = caret.last();
    if (from == to || number < from.line || number > to.line) {
        return;
    }
    QTextCharFormat selected;
    selected.setBackground(color("selection"));
    const Laid &line = laid(number);
    const qsizetype start = number == from.line ? shown(number, from.column) : 0;
    const qsizetype end = number == to.line ? shown(number, to.column) : line.layout->text().size();
    if (end > start) {
        marks.append({int(start), int(end - start), selected});
    }
    if (number < to.line) { // the line end is selected, too
        const QTextLine row = line.layout->lineAt(line.rows - 1);
        painter->fillRect(QRectF(textLeft() + (row.isValid() ? row.naturalTextWidth() : 0), y + (line.rows - 1) * m_row, m_digit, m_row), color("selection"));
    }
}

/// The sign after a folded line.
QRectF TextView::foldBox(qsizetype line, qreal y) const
{
    const Laid &found = laid(line);
    const QTextLine row = found.layout->lineAt(found.rows - 1);
    return {textLeft() + (row.isValid() ? row.naturalTextWidth() : 0) + m_digit, y + (found.rows - 1) * m_row + m_row * 0.2, m_digit * 2.5, m_row * 0.6};
}

void TextView::paintArrow(QPainter *painter, qreal y, bool folded) const
{
    const qreal size = m_row * 0.2;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->translate(margin() - 6 - m_row * 0.3, y + m_row / 2);
    painter->rotate(folded ? -90 : 0);
    painter->setPen(Qt::NoPen);
    painter->setBrush(color(folded ? "text" : "dim"));
    painter->drawPolygon(QPolygonF{{-size, -size / 2}, {size, -size / 2}, {0, size * 0.7}});
    painter->restore();
}

// ---- overview

QList<QPair<qreal, QColor>> TextView::overview() const
{
    QList<QPair<qreal, QColor>> out;
    if (!m_document) {
        return out;
    }
    const qreal count = qMax<qreal>(1, qreal(shownCount()));
    const auto add = [&](qsizetype line, const QColor &colour) {
        line = shownLine(qMin(line, buffer().lineCount() - 1));
        out.append({qreal(line - hiddenBefore(line)) / count, colour});
    };
    for (const qsizetype line : m_found) {
        add(line, color("matchMark", "number"));
    }
    for (const Range &change : m_document->notes().changes()) {
        for (qsizetype line = change.from.line, n = 0; line <= change.to.line && n < 2000; ++line, ++n) {
            add(line, color(change.value == int(ChangeKind::Added) ? "added" : "changed", "key"));
        }
    }
    const QList<Diagnostic> diagnostics = m_document->notes().diagnostics();
    for (auto one = diagnostics.crbegin(); one != diagnostics.crend(); ++one) {
        const bool error = one->severity == Severity::Error;
        if (error || one->severity == Severity::Warning) {
            add(one->range.from.line, error ? color("error", "removed") : color("warning", "number"));
        }
    }
    for (const qsizetype line : m_document->notes().marks(Mark::Bookmark)) {
        add(line, color("bookmark", "key"));
    }
    for (const Caret &caret : carets()) {
        add(caret.cursor.line, color("text"));
    }
    return out;
}

TextOverview::TextOverview(QQuickItem *parent) : QQuickPaintedItem(parent) {}

void TextOverview::setView(TextView *view)
{
    if (m_view) {
        m_view->disconnect(this);
    }
    m_view = view;
    if (view) {
        connect(view, &TextView::viewChanged, this, [this] { update(); });
        connect(view, &TextView::matchesChanged, this, [this] { update(); });
    }
    update();
    Q_EMIT viewChanged();
}

void TextOverview::paint(QPainter *painter)
{
    if (!m_view || m_view->pageSize() >= 1) {
        return;
    }
    const auto marks = m_view->overview();
    for (const auto &[place, colour] : marks) {
        painter->fillRect(QRectF(0, std::floor(place * (height() - 3)), width(), 3), colour);
    }
}
} // namespace tdxtext
