// A document of the editor: the text of the TDX text component (bridge/text), the file it belongs
// to, and the events that tell the logic about both.
#ifndef TINOXKDE_EDITOR_TEXTDOCUMENT_H
#define TINOXKDE_EDITOR_TEXTDOCUMENT_H

#include "document.h"
#include "file.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QUrl>

#include <cstdint>

namespace tkde
{
class Bridge;
namespace editor
{
class TextView;

class TextDocument : public tdxtext::Document
{
    Q_OBJECT
public:
    explicit TextDocument(Bridge &bridge);
    /// Its views go with it.
    ~TextDocument() override;

    int64_t id() const { return m_id; }
    /// Grows by one with every `editor.changed` and `editor.reloaded`; stale asynchronous answers are told by it.
    int64_t version() const { return m_version; }
    QString path() const { return m_path; }
    QUrl url() const { return m_path.isEmpty() ? QUrl() : QUrl::fromLocalFile(m_path); }
    /// The file name, or "Untitled".
    QString name() const;
    bool isReadOnly() const { return m_readOnly; }

    /// The text of a new document: neither a change nor a version.
    void setInitialText(const QString &text);
    /// Reads a file (`encoding` "" is detected). The document belongs to it afterwards.
    bool load(const QString &path, const QString &encoding, QString &error);
    /// Writes the text; "" is the file it belongs to.
    bool save(const QString &path, QString &error);
    /// Reports `editor.reloaded`.
    void reloaded();
    /// Whether another program changed the file since it was read, written or last looked at; reports it.
    void checkFile();

    QString encoding() const { return m_format.encoding.toUpper(); }
    bool setEncoding(const QString &name);
    static bool knowsEncoding(const QString &name);
    QString endOfLine() const { return m_format.lineEnd; }
    void setEndOfLine(const QString &kind);

    static QStringList modes();
    QString mode() const;
    bool setMode(const QString &name);

    /// Tabs, or this many spaces, as the file is indented; 0 if it does not tell.
    bool usesTabs() const { return m_tabs; }
    int indentation() const { return m_indentation; }

    /// Edits meanwhile are the logic's ("command"), not the user's.
    struct CommandScope {
        explicit CommandScope(TextDocument *document) : m_document(document) { ++document->m_commands; }
        ~CommandScope() { --m_document->m_commands; }
        Q_DISABLE_COPY_MOVE(CommandScope)
        TextDocument *m_document;
    };

    void emitEvent(const QString &type, const QJsonObject &fields = {});

    /// Whose diagnostics there are; Notes does not list them.
    QStringList owners;
    /// Colours by semantic token type that the logic wants instead of the theme's.
    QVariantMap semanticColors;
    /// Clicks beside the text are reported.
    bool watchesBreakpoints = false;
    void toggleBreakpoint(qsizetype line);

    QList<TextView *> views; // kept by the views themselves

Q_SIGNALS:
    void pathChanged();
    void semanticColorsChanged();

private:
    void setPath(const QString &path);
    void detectLanguage();
    void readIndentation(const QJsonObject &found);

    Bridge &m_bridge;
    int64_t m_id;
    int64_t m_version = 0;
    int m_commands = 0;
    QJsonArray m_changes;
    bool m_wasModified = false;

    QString m_path;
    tdxtext::Format m_format;
    QString m_stamp;
    bool m_readOnly = false;
    QString m_mode; // as it was asked for; "" follows the file name
    bool m_tabs = false;
    int m_indentation = 0;
};
} // namespace editor
} // namespace tkde

#endif // TINOXKDE_EDITOR_TEXTDOCUMENT_H
