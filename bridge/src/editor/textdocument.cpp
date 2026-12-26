#include "textdocument.h"

#include "../bridge.h"
#include "positions.h"
#include "textview.h"
#include "view.h"

#include <KLocalizedString>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHash>
#include <QRegularExpression>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
/// Tells documents that their file may have changed. One for all: every QFileSystemWatcher needs an
/// inotify instance, and a user may have only 128 of them.
class FileWatch : public QObject
{
public:
    static FileWatch &instance()
    {
        static QPointer<FileWatch> watch;
        if (!watch) {
            watch = new FileWatch(qApp);
        }
        return *watch;
    }

    void add(TextDocument *document, const QString &path)
    {
        remove(document);
        m_paths.insert(document, path);
        watch(path);
    }

    void remove(TextDocument *document)
    {
        const QString path = m_paths.take(document);
        if (path.isEmpty()) {
            return;
        }
        const QString folder = QFileInfo(path).path();
        bool fileUsed = false;
        bool folderUsed = false;
        for (const QString &other : std::as_const(m_paths)) {
            fileUsed |= other == path;
            folderUsed |= QFileInfo(other).path() == folder;
        }
        if (!fileUsed) {
            m_watcher.removePath(path);
        }
        if (!folderUsed) {
            m_watcher.removePath(folder);
        }
    }

private:
    explicit FileWatch(QObject *parent) : QObject(parent)
    {
        // Programs write a file in several steps, or replace it by another one; wait until they are done.
        m_settle.setSingleShot(true);
        m_settle.setInterval(150);
        connect(&m_settle, &QTimer::timeout, this, &FileWatch::look);
        connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_settle, qOverload<>(&QTimer::start));
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_settle, qOverload<>(&QTimer::start));
    }

    void watch(const QString &path)
    {
        const QStringList files = m_watcher.files();
        if (!files.contains(path) && QFileInfo::exists(path)) {
            m_watcher.addPath(path);
        }
        const QString folder = QFileInfo(path).path(); // a file that is deleted or replaced is no longer watched itself
        if (!m_watcher.directories().contains(folder)) {
            m_watcher.addPath(folder);
        }
    }

    void look()
    {
        const auto paths = m_paths;
        for (auto it = paths.begin(); it != paths.end(); ++it) {
            if (m_paths.contains(it.key())) {
                watch(it.value());
                it.key()->checkFile();
            }
        }
    }

    QFileSystemWatcher m_watcher;
    QTimer m_settle;
    QHash<TextDocument *, QString> m_paths;
};

/// The component's name of an encoding, "" if it has none.
QString encodingNamed(const QString &name)
{
    static const QHash<QString, QString> others{{u"utf8"_s, u"utf-8"_s},           {u"utf-16"_s, u"utf-16le-bom"_s},
                                                {u"utf16"_s, u"utf-16le-bom"_s},   {u"latin1"_s, u"iso-8859-1"_s},
                                                {u"latin-1"_s, u"iso-8859-1"_s},   {u"iso8859-1"_s, u"iso-8859-1"_s},
                                                {u"iso 8859-1"_s, u"iso-8859-1"_s}};
    static const QStringList known{u"utf-8"_s,        u"utf-8-bom"_s, u"utf-16le"_s,  u"utf-16le-bom"_s,
                                   u"utf-16be-bom"_s, u"utf-16be"_s,  u"iso-8859-1"_s};
    const QString lower = name.toLower();
    return known.contains(lower) ? lower : others.value(lower);
}

/// "C / C++" stands for two names.
QStringList namesOf(const tdxtext::Language &language)
{
    return language.name.split(" / "_L1);
}

std::shared_ptr<const tdxtext::Language> languageNamed(const QString &name)
{
    for (const auto &language : tdxtext::Language::all()) {
        if (language->name == name || language->id == name || namesOf(*language).contains(name)) {
            return language;
        }
    }
    return nullptr;
}

std::shared_ptr<const tdxtext::Language> languageFor(const QString &file, const QString &firstLine)
{
    for (const auto &language : tdxtext::Language::all()) {
        for (const QString &pattern : language->files) {
            const QRegularExpression whole(QRegularExpression::wildcardToRegularExpression(pattern),
                                           QRegularExpression::CaseInsensitiveOption);
            if (whole.match(file).hasMatch()) {
                return language;
            }
        }
    }
    if (firstLine.startsWith("#!"_L1)) { // "#!/usr/bin/env python3"
        const QStringList words = firstLine.mid(2).split(u' ', Qt::SkipEmptyParts);
        QString program = words.value(0).section(u'/', -1);
        program = program == "env"_L1 ? words.value(1) : program;
        for (const auto &language : tdxtext::Language::all()) {
            for (const QString &interpreter : language->interpreters) {
                if (program.startsWith(interpreter)) {
                    return language;
                }
            }
        }
    }
    return tdxtext::Language::find(u"plain"_s);
}

QString explain(const QString &error, const QString &message)
{
    if (error == "binary"_L1) {
        return u"it is not a text file"_s;
    }
    if (error == "large"_L1) {
        return u"it is too large"_s;
    }
    if (error == "owner"_L1) {
        return u"replacing it would change its owner"_s;
    }
    return message.isEmpty() ? error : message;
}
} // namespace

TextDocument::TextDocument(Bridge &bridge) : m_bridge(bridge), m_id(bridge.registerObject(this))
{
    // One event per undoable step with every edit in order; each one's range refers to the text after the
    // one before (LSP didChange).
    connect(this, &Document::edited, this, [this](Position from, Position to, Position, const QString &text) {
        m_changes.append(QJsonObject{{u"range"_s, toJson(from, to)}, {u"text"_s, text}});
    });
    connect(this, &Document::committed, this, [this] {
        if (m_changes.isEmpty()) {
            return;
        }
        ++m_version;
        const QJsonArray changes = std::exchange(m_changes, {});
        emitEvent(u"editor.changed"_s,
                  {{u"version"_s, double(m_version)}, {u"origin"_s, m_commands > 0 ? u"command"_s : u"user"_s}, {u"changes"_s, changes}});
    });
    connect(this, &Document::stateChanged, this, [this] {
        if (m_wasModified != isModified()) {
            m_wasModified = isModified();
            emitEvent(u"editor.modifiedChanged"_s, {{u"modified"_s, m_wasModified}});
        }
    });
    connect(this, &Document::languageChanged, this, [this] { emitEvent(u"editor.highlightingModeChanged"_s, {{u"mode"_s, mode()}}); });
    notes().setTracking(true);
}

TextDocument::~TextDocument()
{
    if (!m_path.isEmpty()) {
        FileWatch::instance().remove(this);
    }
    const QList<TextView *> all = views;
    qDeleteAll(all);
}

void TextDocument::emitEvent(const QString &type, const QJsonObject &fields)
{
    m_bridge.emitEvent(type, fields, m_id);
}

QString TextDocument::name() const
{
    return m_path.isEmpty() ? i18nc("name of a document without a file", "Untitled") : QFileInfo(m_path).fileName();
}

void TextDocument::setInitialText(const QString &text)
{
    reset(tdxtext::Buffer(tdxtext::oneKindOfLineEnd(text).split(u'\n')));
}

// -------------------------------------------------------------------- files

bool TextDocument::load(const QString &path, const QString &encoding, QString &error)
{
    tdxtext::Loaded loaded = tdxtext::load(path);
    if (!encoding.isEmpty()) {
        tdxtext::Format wanted{encodingNamed(encoding), {}};
        if (wanted.encoding.endsWith("-bom"_L1) && !loaded.format.encoding.endsWith("-bom"_L1)) {
            wanted.encoding.chop(4); // there is none to skip
        }
        if (wanted.encoding == "utf-8"_L1 && loaded.error.isEmpty() && !loaded.format.encoding.startsWith("utf-8"_L1)) {
            // Reading it nevertheless would replace what is not valid, and saving would lose it.
            error = u"cannot open %1 (it is not valid UTF-8)"_s.arg(path);
            return false;
        }
        if (!loaded.format.encoding.startsWith(wanted.encoding)) {
            loaded = tdxtext::load(path, &wanted);
        }
    }
    if (!loaded.error.isEmpty()) {
        error = u"cannot open %1 (%2)"_s.arg(path, explain(loaded.error, loaded.message));
        return false;
    }

    struct Seen {
        TextView *view;
        tdxtext::Caret caret;
        qreal position;
    };
    QList<Seen> seen;
    for (TextView *view : std::as_const(views)) {
        seen.append({view, view->text()->carets().first(), view->text()->position()});
    }
    QHash<tdxtext::Mark, QList<qsizetype>> marks;
    if (path == m_path) {
        for (const auto mark : {tdxtext::Mark::Breakpoint, tdxtext::Mark::Bookmark}) {
            marks.insert(mark, notes().marks(mark));
        }
    }
    m_format = loaded.format;
    m_stamp = loaded.stamp;
    m_readOnly = !QFileInfo(path).isWritable();
    readIndentation(loaded.indentation);
    owners.clear();
    reset(loaded.text);
    for (auto it = marks.begin(); it != marks.end(); ++it) {
        it->removeIf([this](qsizetype line) { return line >= buffer().lineCount(); });
        notes().setMarks(it.key(), *it);
    }
    setPath(path);
    for (const Seen &one : std::as_const(seen)) {
        one.view->text()->setCarets({{buffer().clamp(one.caret.cursor), buffer().clamp(one.caret.anchor)}}, false);
        one.view->text()->scrollTo(one.position);
        one.view->applyOptions();
    }
    return true;
}

bool TextDocument::save(const QString &path, QString &error)
{
    const QString target = path.isEmpty() ? m_path : path;
    const bool same = target == m_path;
    const tdxtext::Saved saved = tdxtext::save(buffer(), target, m_format, same ? m_stamp : QString());
    if (!saved.error.isEmpty()) {
        QString reason = explain(saved.error, saved.message);
        if (saved.error == "changed"_L1) {
            // Whoever saves again after being told means it.
            checkFile();
            reason = u"another program has changed it"_s;
        } else if (saved.error == "encoding"_L1) {
            reason = u"line %1 has a character that %2 cannot store"_s.arg(saved.message, encoding());
        }
        error = u"saving %1 failed: %2"_s.arg(target, reason);
        return false;
    }
    m_stamp = saved.stamp;
    m_readOnly = false;
    setClean(revision());
    notes().saved();
    setPath(target);
    for (TextView *view : std::as_const(views)) {
        view->applyOptions();
    }
    emitEvent(u"editor.saved"_s, {{u"url"_s, url().toString()}, {u"saveAs"_s, !path.isEmpty()}});
    return true;
}

void TextDocument::reloaded()
{
    ++m_version;
    emitEvent(u"editor.reloaded"_s, {{u"version"_s, double(m_version)}, {u"url"_s, url().toString()}});
}

void TextDocument::checkFile()
{
    const QString now = tdxtext::stampOf(m_path);
    if (m_path.isEmpty() || now == m_stamp) {
        return;
    }
    const QString reason = now.isEmpty() ? u"deleted"_s : m_stamp.isEmpty() ? u"created"_s : u"modified"_s;
    m_stamp = now;
    emitEvent(u"editor.externallyModified"_s, {{u"modified"_s, true}, {u"reason"_s, reason}});
}

void TextDocument::setPath(const QString &path)
{
    FileWatch::instance().add(this, path);
    if (path == m_path) {
        return;
    }
    m_path = path;
    if (m_mode.isEmpty()) {
        detectLanguage();
    }
    emitEvent(u"editor.urlChanged"_s, {{u"url"_s, url().toString()}});
    Q_EMIT pathChanged();
}

void TextDocument::readIndentation(const QJsonObject &found)
{
    const auto count = [&found](const char *name) { return found.value(QLatin1String(name)).toInt(); };
    const int two = count("two");
    const int four = count("four");
    const int eight = count("eight");
    m_tabs = count("tabs") > two + four + eight;
    m_indentation = m_tabs || two + four + eight == 0 ? 0 : two > four && two > eight ? 2 : four >= eight ? 4 : 8;
}

bool TextDocument::knowsEncoding(const QString &name)
{
    return !encodingNamed(name).isEmpty();
}

bool TextDocument::setEncoding(const QString &name)
{
    const QString known = encodingNamed(name);
    if (!known.isEmpty()) {
        m_format.encoding = known;
    }
    return !known.isEmpty();
}

void TextDocument::setEndOfLine(const QString &kind)
{
    if (m_format.lineEnd == "mixed"_L1) { // the carriage returns are part of the lines
        const CommandScope scope(this);
        begin(Position{});
        for (qsizetype line = 0; line < buffer().lineCount(); ++line) {
            if (const qsizetype size = buffer().line(line).size(); buffer().line(line).endsWith(u'\r')) {
                replace({line, size - 1}, {line, size}, {});
            }
        }
        end(Position{});
    }
    m_format.lineEnd = kind;
}

// -------------------------------------------------------------------- languages

QStringList TextDocument::modes()
{
    QStringList names;
    for (const auto &language : tdxtext::Language::all()) {
        names << namesOf(*language);
    }
    return names;
}

QString TextDocument::mode() const
{
    return m_mode.isEmpty() ? namesOf(language()).first() : m_mode;
}

bool TextDocument::setMode(const QString &name)
{
    const auto found = languageNamed(name);
    if (found) {
        m_mode = name;
        setLanguage(found);
    }
    return bool(found);
}

void TextDocument::detectLanguage()
{
    const auto found = languageFor(QFileInfo(m_path).fileName(), buffer().line(0));
    if (found && found->id != language().id) {
        setLanguage(found);
    }
}

// -------------------------------------------------------------------- breakpoints

void TextDocument::toggleBreakpoint(qsizetype line)
{
    notes().toggleMark(tdxtext::Mark::Breakpoint, line);
    if (watchesBreakpoints) {
        emitEvent(u"editor.breakpointToggled"_s,
                  {{u"line"_s, qint64(line)}, {u"added"_s, notes().hasMark(tdxtext::Mark::Breakpoint, line)}});
    }
}
} // namespace tkde::editor
