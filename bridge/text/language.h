// Colours for source text. Languages are plugins: JSON files (docs/SYNTAX.md), which one tokenizer reads.
#pragma once

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QString>

#include <memory>

namespace tdxtext
{
enum class Style : quint8 { Plain, Comment, String, Number, Keyword, Type, Function, Key, Heading, Added, Removed };

struct Span {
    qsizetype start;
    qsizetype length;
    Style style;
};

class Language
{
public:
    /// What a line begins in: 0, or inside a comment or string that spans lines.
    using State = quint8;

    QString id;
    QString name;
    /// File names it is used for ("*.py", "Makefile") and interpreters in a first line "#!".
    QStringList files;
    QStringList interpreters;

    /// Reads a line that begins in `state`; appends its spans if wanted and returns the state of the next line.
    State read(const QString &line, State state, QList<Span> *spans) const;

    /// Keywords and types.
    QStringList words() const { return m_known.keys(); }
    bool isPlain() const { return id == QLatin1String("plain"); }
    /// The mark of a comment up to the end of the line; empty if there is none.
    QString lineComment() const { return m_lineComments.value(0); }
    /// Beginning and end of a comment that may span lines; empty if there is none.
    QPair<QString, QString> blockComment() const;
    bool isComment(State state) const { return state > 0 && m_blocks.at(state - 1).style == Style::Comment; }
    /// Whether the line after one that begins like this is indented further, brackets aside.
    bool indentsAfter(const QString &line) const { return !m_indentAfter.pattern().isEmpty() && m_indentAfter.match(line).hasMatch(); }

    /// Reads every plugin (*.json) in these directories; of two with the same ID the later one counts.
    /// Returns what is wrong with those that cannot be used, by path.
    static QHash<QString, QString> loadPlugins(const QStringList &directories);
    /// Reads one plugin; null with an error if it cannot be used.
    static std::shared_ptr<const Language> parse(const QByteArray &json, QString &error);
    /// Plain text and the plugins by name.
    static const QList<std::shared_ptr<const Language>> &all() { return known(); }
    static std::shared_ptr<const Language> find(const QString &id);

private:
    static QList<std::shared_ptr<const Language>> &known();
    struct Block { QString open; QString close; Style style; bool escapes; };
    struct Rule { QRegularExpression pattern; Style style; bool lineStart; };
    qsizetype blockEnd(const Block &block, const QString &line, qsizetype from) const;

    QStringList m_lineComments;
    bool m_commentNeedsSpace = false;
    QList<Block> m_blocks;
    QString m_quotes;
    bool m_escapes = true;
    bool m_ignoreCase = false;
    bool m_words = true; // numbers and calls are coloured
    QList<Rule> m_rules;
    QHash<QString, Style> m_known;
    QRegularExpression m_indentAfter;
};
} // namespace tdxtext
