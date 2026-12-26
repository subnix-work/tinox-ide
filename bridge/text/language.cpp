#include "language.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace tdxtext
{
namespace
{
Style styleOf(const QString &name)
{
    static const QHash<QString, Style> styles{
        {QStringLiteral("comment"), Style::Comment}, {QStringLiteral("string"), Style::String}, {QStringLiteral("number"), Style::Number},
        {QStringLiteral("keyword"), Style::Keyword}, {QStringLiteral("type"), Style::Type}, {QStringLiteral("function"), Style::Function},
        {QStringLiteral("key"), Style::Key}, {QStringLiteral("heading"), Style::Heading}, {QStringLiteral("added"), Style::Added},
        {QStringLiteral("removed"), Style::Removed}};
    return styles.value(name, Style::Plain);
}

bool isStyle(const QString &name) { return name == QLatin1String("plain") || styleOf(name) != Style::Plain; }

QStringList strings(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &item : value.toArray()) {
        out << item.toString();
    }
    return out;
}

bool isWord(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }
} // namespace

QList<std::shared_ptr<const Language>> &Language::known()
{
    static QList<std::shared_ptr<const Language>> languages = [] {
        auto plain = std::make_shared<Language>();
        plain->id = QStringLiteral("plain");
        plain->name = QStringLiteral("Plain text");
        plain->files = QStringList{QStringLiteral("*.txt"), QStringLiteral("*.log")};
        plain->m_words = false;
        return QList<std::shared_ptr<const Language>>{plain};
    }();
    return languages;
}

QHash<QString, QString> Language::loadPlugins(const QStringList &directories)
{
    QHash<QString, QString> errors;
    QList<std::shared_ptr<const Language>> &languages = known();
    for (const QString &directory : directories) {
        const QFileInfoList files = QDir(directory).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QFileInfo &info : files) {
            QFile file(info.filePath());
            QString error;
            std::shared_ptr<const Language> made;
            if (info.size() > 1 << 20) {
                error = QStringLiteral("larger than 1 MB");
            } else if (!file.open(QIODevice::ReadOnly)) {
                error = file.errorString();
            } else {
                made = parse(file.readAll(), error);
            }
            if (!made) {
                errors.insert(info.filePath(), error);
                continue;
            }
            languages.removeIf([&](const auto &old) { return old->id == made->id; });
            languages.append(made);
        }
    }
    std::sort(languages.begin() + 1, languages.end(), [](const auto &a, const auto &b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; });
    return errors;
}

std::shared_ptr<const Language> Language::parse(const QByteArray &data, QString &error)
{
    const auto refuse = [&error](const QString &why) {
        error = why;
        return nullptr;
    };
    QJsonParseError problem;
    const QJsonDocument document = QJsonDocument::fromJson(data, &problem);
    if (!document.isObject()) {
        return refuse(problem.error == QJsonParseError::NoError ? QStringLiteral("not a JSON object") : problem.errorString());
    }
    const QJsonObject json = document.object();
    if (json.value(QLatin1String("format")).toInt() != 1) {
        return refuse(QStringLiteral("\"format\" must be 1"));
    }
    auto language = std::make_shared<Language>();
    language->id = json.value(QLatin1String("id")).toString();
    language->name = json.value(QLatin1String("name")).toString();
    if (language->id.isEmpty() || language->name.isEmpty() || language->id == QLatin1String("plain")) {
        return refuse(QStringLiteral("\"id\" and \"name\" are needed"));
    }
    language->files = strings(json.value(QLatin1String("files")));
    language->interpreters = strings(json.value(QLatin1String("interpreters")));
    language->m_lineComments = strings(json.value(QLatin1String("comments")));
    language->m_lineComments.removeAll(QString());
    language->m_commentNeedsSpace = json.value(QLatin1String("commentNeedsSpace")).toBool();
    language->m_quotes = json.value(QLatin1String("quotes")).toString();
    language->m_escapes = json.value(QLatin1String("escapes")).toBool(true);
    language->m_ignoreCase = json.value(QLatin1String("ignoreCase")).toBool();
    language->m_words = json.value(QLatin1String("words")).toBool(true);
    for (const QJsonValue &value : json.value(QLatin1String("blocks")).toArray()) {
        const QStringList block = strings(value);
        if (block.size() < 3 || block.at(0).isEmpty() || block.at(1).isEmpty() || !isStyle(block.at(2)) || language->m_blocks.size() == 250) {
            return refuse(QStringLiteral("bad block: ") + block.join(QLatin1Char(' ')));
        }
        language->m_blocks.append({block.at(0), block.at(1), styleOf(block.at(2)), block.value(3) == QLatin1String("escapes")});
    }
    for (const QJsonValue &value : json.value(QLatin1String("rules")).toArray()) {
        const QStringList rule = strings(value);
        if (rule.size() != 2 || !isStyle(rule.at(1))) {
            return refuse(QStringLiteral("bad rule: ") + rule.join(QLatin1Char(' ')));
        }
        Rule made{QRegularExpression(rule.at(0)), styleOf(rule.at(1)), rule.at(0).startsWith(QLatin1Char('^'))};
        if (!made.pattern.isValid()) {
            return refuse(QStringLiteral("bad rule: ") + rule.at(0) + QStringLiteral(": ") + made.pattern.errorString());
        }
        made.pattern.optimize();
        language->m_rules.append(made);
    }
    language->m_indentAfter = QRegularExpression(json.value(QLatin1String("indentAfter")).toString());
    if (!language->m_indentAfter.isValid()) {
        return refuse(QStringLiteral("bad \"indentAfter\": ") + language->m_indentAfter.errorString());
    }
    for (const char *kind : {"keyword", "type"}) {
        const QStringList words = json.value(QLatin1String(kind) + QLatin1Char('s')).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &word : words) {
            language->m_known.insert(word, styleOf(QLatin1String(kind)));
        }
    }
    return language;
}

std::shared_ptr<const Language> Language::find(const QString &id)
{
    for (const auto &language : all()) {
        if (language->id == id) {
            return language;
        }
    }
    return all().first();
}

QPair<QString, QString> Language::blockComment() const
{
    const auto block = std::find_if(m_blocks.cbegin(), m_blocks.cend(), [](const Block &one) { return one.style == Style::Comment; });
    return block == m_blocks.cend() ? QPair<QString, QString>() : qMakePair(block->open, block->close);
}

/// Where a block that is open at `from` ends (after its closing mark), or -1.
qsizetype Language::blockEnd(const Block &block, const QString &line, qsizetype from) const
{
    for (qsizetype i = from; i < line.size(); ++i) {
        if (block.escapes && line.at(i) == QLatin1Char('\\')) {
            ++i;
        } else if (QStringView(line).mid(i).startsWith(block.close)) {
            return i + block.close.size();
        }
    }
    return -1;
}

Language::State Language::read(const QString &line, State state, QList<Span> *spans) const
{
    const auto add = [spans](qsizetype start, qsizetype end, Style style) {
        if (spans && end > start && style != Style::Plain) {
            spans->append({start, end - start, style});
        }
    };
    const QStringView view(line);
    qsizetype at = 0;
    if (state > 0) {
        const Block &block = m_blocks.at(state - 1);
        const qsizetype end = blockEnd(block, line, 0);
        add(0, end < 0 ? line.size() : end, block.style);
        if (end < 0) {
            return state;
        }
        at = end;
    }
    while (at < line.size()) {
        const QChar c = line.at(at);
        if (c == QLatin1Char(' ') || c == QLatin1Char('\t')) {
            ++at;
            continue;
        }
        bool taken = false;
        for (const QString &mark : m_lineComments) {
            if (view.mid(at).startsWith(mark) && (!m_commentNeedsSpace || at == 0 || line.at(at - 1).isSpace())) {
                add(at, line.size(), Style::Comment);
                return 0;
            }
        }
        for (qsizetype i = 0; i < m_blocks.size() && !taken; ++i) {
            const Block &block = m_blocks.at(i);
            if (view.mid(at).startsWith(block.open)) {
                const qsizetype end = blockEnd(block, line, at + block.open.size());
                add(at, end < 0 ? line.size() : end, block.style);
                if (end < 0) {
                    return State(i + 1);
                }
                at = end;
                taken = true;
            }
        }
        for (qsizetype i = 0; i < m_rules.size() && !taken; ++i) {
            const Rule &rule = m_rules.at(i);
            if (rule.lineStart && at > 0 && !view.left(at).trimmed().isEmpty()) {
                continue;
            }
            const auto match = rule.pattern.match(line, rule.lineStart ? 0 : at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (match.hasMatch() && match.capturedEnd() > at) {
                add(at, match.capturedEnd(), rule.style);
                at = match.capturedEnd();
                taken = true;
            }
        }
        if (taken) {
            continue;
        }
        if (m_quotes.contains(c)) {
            qsizetype end = at + 1;
            while (end < line.size() && line.at(end) != c) {
                end += m_escapes && line.at(end) == QLatin1Char('\\') ? 2 : 1;
            }
            end = qMin(end + 1, line.size());
            add(at, end, Style::String);
            at = end;
            continue;
        }
        if (!isWord(c)) {
            ++at;
            continue;
        }
        qsizetype end = at + 1;
        const bool number = c.isDigit();
        while (end < line.size() && (isWord(line.at(end)) || (number && line.at(end) == QLatin1Char('.') && end + 1 < line.size() && line.at(end + 1).isDigit()))) {
            ++end;
        }
        if (number) {
            add(at, end, m_words ? Style::Number : Style::Plain);
        } else if (spans) {
            const QString word = line.mid(at, end - at);
            const Style known = m_known.value(m_ignoreCase ? word.toLower() : word, Style::Plain);
            const bool call = m_words && end < line.size() && line.at(end) == QLatin1Char('(');
            add(at, end, known != Style::Plain ? known : call ? Style::Function : Style::Plain);
        }
        at = end;
    }
    return 0;
}
} // namespace tdxtext
