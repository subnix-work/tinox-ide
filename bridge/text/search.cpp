// Finding and replacing.
#include "view.h"

#include <QCoreApplication>
#include <QThreadPool>

namespace tdxtext
{
QString TextView::selectedWords() const
{
    return m_document && m_cursor.line == m_anchor.line ? buffer().text(first(), last()).left(1000) : QString();
}

void TextView::setSearch(const QVariantMap &search)
{
    if (search == m_search) {
        return;
    }
    m_search = search;
    QString text = search.value(QStringLiteral("text")).toString();
    if (!text.isEmpty()) {
        if (!search.value(QStringLiteral("regex")).toBool()) {
            text = QRegularExpression::escape(text);
        }
        if (search.value(QStringLiteral("words")).toBool()) {
            text = QStringLiteral("(?<!\\w)(?:") + text + QStringLiteral(")(?!\\w)");
        }
    }
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    options.setFlag(QRegularExpression::CaseInsensitiveOption, !search.value(QStringLiteral("matchCase")).toBool());
    m_pattern = QRegularExpression(text, options);
    m_searchError = m_pattern.isValid() ? QString() : m_pattern.errorString();
    if (!m_pattern.isValid()) {
        m_pattern = QRegularExpression();
    }
    m_count.start();
    update();
    Q_EMIT searchChanged();
}

// Counts on another thread; a snapshot of the text does not change meanwhile.
void TextView::count()
{
    if (m_counting) {
        *m_counting = false;
        m_counting.reset();
    }
    const bool searching = m_document && !m_pattern.pattern().isEmpty();
    m_matches = searching ? -1 : 0;
    m_found.clear();
    Q_EMIT matchesChanged();
    if (!searching) {
        return;
    }
    m_counting = std::make_shared<std::atomic_bool>(true);
    QThreadPool::globalInstance()->start([wanted = m_counting, text = buffer(), pattern = m_pattern, view = QPointer<TextView>(this)] {
        int found = 0;
        QList<qsizetype> lines;
        for (qsizetype i = 0; i < text.lineCount() && *wanted; ++i) {
            for (auto matches = pattern.globalMatch(text.line(i)); matches.hasNext();) {
                if (matches.next().capturedLength() == 0) {
                    continue;
                }
                ++found;
                if (lines.size() < 5000 && (lines.isEmpty() || lines.last() != i)) { // as many as an overview can show
                    lines.append(i);
                }
            }
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [wanted, found, lines, view] {
            if (*wanted && view) {
                view->m_matches = found;
                view->m_found = lines;
                Q_EMIT view->matchesChanged();
            }
        });
    });
}

bool TextView::find(bool backwards, bool stay)
{
    if (!m_document || m_pattern.pattern().isEmpty()) {
        return false;
    }
    const Position from = backwards || stay ? first() : last();
    const qsizetype count = buffer().lineCount();
    for (qsizetype i = 0; i <= count; ++i) { // once around, and the first line again
        const qsizetype line = ((backwards ? from.line - i : from.line + i) % count + count) % count;
        QRegularExpressionMatch best;
        for (auto matches = m_pattern.globalMatch(buffer().line(line)); matches.hasNext();) {
            const auto match = matches.next();
            if (match.capturedLength() == 0 || (i == 0 && !backwards && match.capturedStart() < from.column)) {
                continue;
            }
            if (backwards && i == 0 && match.capturedEnd() > from.column) {
                break;
            }
            best = match;
            if (!backwards) {
                break;
            }
        }
        if (best.hasMatch()) {
            select({line, best.capturedStart()}, {line, best.capturedEnd()});
            return true;
        }
    }
    return false;
}

QString TextView::expand(const QString &with, const QRegularExpressionMatch &match) const
{
    if (!m_search.value(QStringLiteral("regex")).toBool()) {
        return with;
    }
    QString out;
    for (qsizetype i = 0; i < with.size(); ++i) {
        const QChar c = with.at(i);
        const QChar next = i + 1 < with.size() ? with.at(i + 1) : QChar();
        if ((c == QLatin1Char('\\') || c == QLatin1Char('$')) && next.isDigit()) {
            out += match.captured(next.digitValue());
        } else if (c == QLatin1Char('\\') && (next == QLatin1Char('n') || next == QLatin1Char('t') || next == QLatin1Char('\\') || next == QLatin1Char('$'))) {
            out += next == QLatin1Char('n') ? QLatin1Char('\n') : next == QLatin1Char('t') ? QLatin1Char('\t') : next;
        } else {
            out += c;
            continue;
        }
        ++i;
    }
    return out;
}

bool TextView::replace(const QString &with)
{
    if (!m_document || m_pattern.pattern().isEmpty()) {
        return false;
    }
    if (m_cursor != m_anchor && m_cursor.line == m_anchor.line) {
        // In its line, so that what surrounds it counts.
        for (auto matches = m_pattern.globalMatch(buffer().line(m_cursor.line)); matches.hasNext();) {
            const auto match = matches.next();
            if (match.capturedStart() == first().column && match.capturedEnd() == last().column) {
                edit(first(), last(), expand(with, match));
                break;
            }
        }
    }
    return find(false);
}

int TextView::replaceAll(const QString &with)
{
    if (!m_document || m_readOnly || m_pattern.pattern().isEmpty()) {
        return 0;
    }
    int replaced = 0;
    const bool mine = std::exchange(m_editing, true);
    m_document->begin(carets());
    for (qsizetype i = buffer().lineCount() - 1; i >= 0; --i) { // from the end: line numbers before stay valid
        const QString line = buffer().line(i);
        QString made;
        qsizetype done = 0;
        for (auto matches = m_pattern.globalMatch(line); matches.hasNext();) {
            const auto match = matches.next();
            if (match.capturedLength() > 0) {
                made += QStringView(line).mid(done, match.capturedStart() - done);
                made += expand(with, match);
                done = match.capturedEnd();
                ++replaced;
            }
        }
        if (done > 0) {
            made += QStringView(line).mid(done);
            m_document->replace({i, 0}, {i, line.size()}, made);
        }
    }
    m_document->end(buffer().clamp(first()));
    m_editing = mine;
    moveTo(first(), false);
    return replaced;
}
} // namespace tdxtext
