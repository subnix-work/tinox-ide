#include "editor.h"

#include "../bridge.h"
#include "annotations.h"
#include "assistance.h"
#include "positions.h"
#include "textview.h"
#include "tinoxkde.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QKeyEvent>
#include <QMainWindow>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <vector>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
/// The object with the id in `target`; null with `fail` set if it is none of this kind.
template <typename T>
T *targetOf(Bridge &b, const QJsonValue &target, const QString &kind, Reply &fail)
{
    if (!target.isDouble()) {
        fail = Reply::failure(TKDE_E_INVALID_ARG, u"this command needs the \"target\" id of a %1"_s.arg(kind));
        return nullptr;
    }
    const int64_t id = target.toInteger();
    QObject *object = b.object(id);
    if (!object) {
        fail = Reply::failure(TKDE_E_NOT_FOUND, u"no object with id %1"_s.arg(id));
        return nullptr;
    }
    auto *found = qobject_cast<T *>(object);
    if (!found) {
        fail = Reply::failure(TKDE_E_INVALID_ARG, u"object %1 is not a %2"_s.arg(id).arg(kind));
    }
    return found;
}

/// The path of a local file; "" if the URL is another one.
QString pathOf(const QString &text)
{
    const QUrl url(text);
    return url.scheme().size() <= 1 ? text : url.toLocalFile();
}

Reply notLocal(const QString &url)
{
    return Reply::failure(TKDE_E_FAILED, u"only local files can be edited: %1"_s.arg(url));
}

// -------------------------------------------------------------------- documents

Reply createDocument(Bridge &b, const QJsonObject &cmd)
{
    auto *document = new TextDocument(b);
    if (cmd.contains("text"_L1)) {
        document->setInitialText(cmd.value("text"_L1).toString());
    }
    return Reply::success({{u"id"_s, double(document->id())}});
}

Reply openDocument(Bridge &b, const QJsonObject &cmd)
{
    const QString url = cmd.value("url"_L1).toString();
    if (url.isEmpty()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"editor.openDocument needs a \"url\""_s);
    }
    const QString path = pathOf(url);
    if (path.isEmpty()) {
        return notLocal(url);
    }
    if (!QFile::exists(path)) {
        return Reply::failure(TKDE_E_NOT_FOUND, u"no such file: %1"_s.arg(path));
    }
    const QString encoding = cmd.value("encoding"_L1).toString();
    if (!encoding.isEmpty() && !TextDocument::knowsEncoding(encoding)) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"unknown encoding: %1"_s.arg(encoding));
    }
    auto *document = new TextDocument(b);
    QString error;
    if (!document->load(path, encoding, error)) {
        b.release(document->id());
        return Reply::failure(TKDE_E_FAILED, error);
    }
    return Reply::success(
        {{u"id"_s, double(document->id())}, {u"url"_s, document->url().toString()}, {u"encoding"_s, document->encoding()}});
}

/// Reads the document again from its file, or from another one (`url`: the document now belongs to that
/// file, e.g. after a rename). Unsaved changes are replaced. Raises `editor.reloaded` (not `editor.changed`):
/// whoever tracks the text must take the whole text again.
Reply loadDocument(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QString url = cmd.value("url"_L1).toString();
    const QString path = url.isEmpty() ? document->path() : pathOf(url);
    if (path.isEmpty()) {
        return url.isEmpty() ? Reply::failure(TKDE_E_INVALID_ARG, u"the document has no file to read: pass \"url\""_s) : notLocal(url);
    }
    if (!QFile::exists(path)) {
        return Reply::failure(TKDE_E_NOT_FOUND, u"no such file: %1"_s.arg(path));
    }
    QString error;
    if (!document->load(path, {}, error)) {
        return Reply::failure(TKDE_E_FAILED, error);
    }
    document->reloaded();
    return Reply::success({{u"url"_s, document->url().toString()}});
}

Reply saveDocument(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QString url = cmd.value("url"_L1).toString();
    if (url.isEmpty() && document->path().isEmpty()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"the document has no URL: pass \"url\""_s);
    }
    const QString path = pathOf(url);
    if (path.isEmpty() && !url.isEmpty()) {
        return notLocal(url);
    }
    QString error;
    if (!document->save(path, error)) {
        return Reply::failure(TKDE_E_FAILED, error);
    }
    return Reply::success({{u"url"_s, document->url().toString()}});
}

Reply closeDocument(Bridge &b, TextDocument *document, const QJsonObject &)
{
    document->emitEvent(u"editor.closing"_s);
    const int64_t status = b.release(document->id());
    return status == TKDE_OK ? Reply::success() : Reply::failure(status, QString::fromStdString(lastError()));
}

Reply info(Bridge &, TextDocument *document, const QJsonObject &)
{
    return Reply::success({{u"url"_s, document->url().toString()},
                           {u"modified"_s, document->isModified()},
                           {u"encoding"_s, document->encoding()},
                           {u"endOfLine"_s, document->endOfLine()},
                           {u"lines"_s, qint64(document->buffer().lineCount())},
                           {u"version"_s, double(document->version())},
                           {u"highlightingMode"_s, document->mode()},
                           {u"readOnly"_s, document->isReadOnly()}});
}

Reply setEndOfLine(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QString kind = cmd.value("eol"_L1).toString();
    if (kind != "lf"_L1 && kind != "crlf"_L1 && kind != "cr"_L1) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"\"eol\" must be lf, crlf or cr"_s);
    }
    document->setEndOfLine(kind);
    return Reply::success();
}

Reply setEncoding(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QString encoding = cmd.value("encoding"_L1).toString();
    return document->setEncoding(encoding) ? Reply::success() : Reply::failure(TKDE_E_INVALID_ARG, u"unknown encoding: %1"_s.arg(encoding));
}

Reply setHighlightingMode(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const QString mode = cmd.value("mode"_L1).toString();
    return document->setMode(mode) ? Reply::success() : Reply::failure(TKDE_E_NOT_FOUND, u"unknown highlighting mode: %1"_s.arg(mode));
}

Reply highlightingModes(Bridge &, TextDocument *document, const QJsonObject &)
{
    return Reply::success({{u"modes"_s, QJsonArray::fromStringList(TextDocument::modes())}, {u"current"_s, document->mode()}});
}

// -------------------------------------------------------------------- text

Reply setText(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const TextDocument::CommandScope scope(document);
    document->begin(Position{});
    document->end(document->replace({}, document->buffer().end(), tdxtext::oneKindOfLineEnd(cmd.value("text"_L1).toString())));
    return Reply::success();
}

Reply getText(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    const tdxtext::Buffer &buffer = document->buffer();
    Range range{{}, buffer.end()};
    QString error;
    if (cmd.contains("range"_L1) && !readRange(cmd.value("range"_L1), buffer, range, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    return Reply::success({{u"text"_s, buffer.text(range.from, range.to)}, {u"version"_s, double(document->version())}});
}

struct Edit {
    Range range;
    QString text;
    int order;
};

/// Reads a list of {range, newText} whose ranges refer to the text as it is now. All or nothing.
bool readEdits(const QJsonValue &list, const tdxtext::Buffer &text, std::vector<Edit> &edits, QString &error)
{
    if (!list.isArray()) {
        error = u"editor.edit needs an \"edits\" array of {range, newText}"_s;
        return false;
    }
    int order = 0;
    for (const QJsonValue &value : list.toArray()) {
        Range range;
        if (!readRange(value["range"_L1], text, range, error)) {
            error = u"edit %1: %2"_s.arg(order).arg(error);
            return false;
        }
        if (!value["newText"_L1].isString()) {
            error = u"edit %1 has no string \"newText\""_s.arg(order);
            return false;
        }
        edits.push_back({range, tdxtext::oneKindOfLineEnd(value["newText"_L1].toString()), order++});
    }
    std::stable_sort(edits.begin(), edits.end(), [](const Edit &x, const Edit &y) { return x.range.from < y.range.from; });
    for (size_t i = 1; i < edits.size(); ++i) {
        if (edits[i].range.from < edits[i - 1].range.to) {
            error = u"edits %1 and %2 overlap"_s.arg(edits[i - 1].order).arg(edits[i].order);
            return false;
        }
    }
    return true;
}

/// One undo step.
void applyStep(TextDocument *document, const std::vector<Edit> &edits)
{
    const TextDocument::CommandScope scope(document);
    const Position cursor = document->views.isEmpty() ? Position() : document->views.first()->text()->carets().first().cursor;
    Position after = cursor;
    document->begin(cursor);
    // back to front, so that earlier ranges are not moved by later edits; inserts at one position end up in array order
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) {
        const Position end = document->replace(it->range.from, it->range.to, it->text);
        after = tdxtext::moved(after, it->range.from, it->range.to, end, false);
    }
    document->end(after);
}

Reply applyEdits(Bridge &, TextDocument *document, const QJsonObject &cmd)
{
    std::vector<Edit> edits;
    QString error;
    if (!readEdits(cmd.value("edits"_L1), document->buffer(), edits, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    if (cmd.value("validateOnly"_L1).toBool()) {
        return Reply::success();
    }
    if (document->isReadOnly()) {
        return Reply::failure(TKDE_E_FAILED, u"document is read-only"_s);
    }
    applyStep(document, edits);
    return Reply::success({{u"edits"_s, int(edits.size())}});
}

// Validates the complete WorkspaceEdit before any buffer changes. Qt dispatch cannot
// interleave user input between validation and application of this synchronous command.
Reply workspaceEdit(Bridge &b, const QJsonObject &cmd)
{
    if (!cmd.value("documents"_L1).isArray()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"documents must be an array"_s);
    }
    struct Work {
        TextDocument *document;
        std::vector<Edit> edits;
    };
    std::vector<Work> all;
    for (const QJsonValue &entry : cmd.value("documents"_L1).toArray()) {
        Reply fail;
        auto *document = targetOf<TextDocument>(b, entry["target"_L1], u"document"_s, fail);
        if (!document) {
            return fail;
        }
        if (std::any_of(all.begin(), all.end(), [document](const Work &work) { return work.document == document; })) {
            return Reply::failure(TKDE_E_INVALID_ARG, u"duplicate document"_s);
        }
        const QJsonValue version = entry["version"_L1];
        if (!version.isDouble() || version.toDouble() != double(document->version())) {
            return Reply::failure(TKDE_E_FAILED, u"workspace edit is stale"_s);
        }
        if (document->isReadOnly()) {
            return Reply::failure(TKDE_E_FAILED, u"document is read-only"_s);
        }
        Work work{document, {}};
        QString error;
        if (!readEdits(entry["edits"_L1], document->buffer(), work.edits, error)) {
            return Reply::failure(TKDE_E_INVALID_ARG, error);
        }
        all.push_back(std::move(work));
    }
    QJsonArray inverse;
    for (const Work &work : all) {
        const tdxtext::Buffer before = work.document->buffer();
        applyStep(work.document, work.edits);
        inverse.append(QJsonObject{{u"target"_s, double(work.document->id())},
                                   {u"version"_s, double(work.document->version())},
                                   {u"edits"_s, QJsonArray{QJsonObject{{u"range"_s, toJson({}, work.document->buffer().end())},
                                                                       {u"newText"_s, before.text({}, before.end())}}}}});
    }
    return Reply::success({{u"inverse"_s, inverse}});
}

// -------------------------------------------------------------------- views

Reply createView(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    auto *document = targetOf<TextDocument>(b, cmd.value("document"_L1), u"document"_s, fail);
    if (!document) {
        return fail;
    }
    return Reply::success({{u"id"_s, double((new TextView(b, document))->id())}});
}

Reply undo(Bridge &, TextView *view, const QJsonObject &)
{
    if (!view->text()->canUndo() || view->document()->isReadOnly()) {
        return Reply::failure(TKDE_E_FAILED, u"nothing to undo"_s);
    }
    const TextDocument::CommandScope scope(view->document());
    view->text()->undo();
    return Reply::success();
}

Reply redo(Bridge &, TextView *view, const QJsonObject &)
{
    if (!view->text()->canRedo() || view->document()->isReadOnly()) {
        return Reply::failure(TKDE_E_FAILED, u"nothing to redo"_s);
    }
    const TextDocument::CommandScope scope(view->document());
    view->text()->redo();
    return Reply::success();
}

Reply setCursor(Bridge &, TextView *view, const QJsonObject &cmd)
{
    Position position;
    QString error;
    if (!readPosition(cmd.value("position"_L1), view->document()->buffer(), position, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    view->text()->setCarets({{position, position}});
    return Reply::success();
}

Reply getCursor(Bridge &, TextView *view, const QJsonObject &)
{
    return Reply::success({{u"position"_s, toJson(view->text()->carets().first().cursor)}});
}

Reply setSelection(Bridge &, TextView *view, const QJsonObject &cmd)
{
    const QJsonValue wanted = cmd.value("range"_L1);
    if (wanted.isNull() || wanted.isUndefined()) {
        const Position cursor = view->text()->carets().first().cursor;
        view->text()->setCarets({{cursor, cursor}}, false);
        return Reply::success();
    }
    Range range;
    QString error;
    if (!readRange(wanted, view->document()->buffer(), range, error)) {
        return Reply::failure(TKDE_E_INVALID_ARG, error);
    }
    view->text()->setCarets({{range.to, range.from}});
    return Reply::success();
}

Reply getSelection(Bridge &, TextView *view, const QJsonObject &)
{
    const tdxtext::Caret caret = view->text()->carets().first();
    return Reply::success({{u"range"_s, caret.empty() ? QJsonValue() : toJson(caret.first(), caret.last())},
                           {u"text"_s, view->document()->buffer().text(caret.first(), caret.last())}});
}

Reply setTheme(Bridge &, TextView *view, const QJsonObject &cmd)
{
    const QString theme = cmd.value("theme"_L1).toString();
    return view->setTheme(theme) ? Reply::success() : Reply::failure(TKDE_E_NOT_FOUND, u"unknown theme: %1"_s.arg(theme));
}

Reply themes(Bridge &b, const QJsonObject &cmd)
{
    auto *view = qobject_cast<TextView *>(b.object(cmd.value("target"_L1).toInteger()));
    return Reply::success(
        {{u"themes"_s, QJsonArray::fromStringList(TextView::themes())}, {u"current"_s, view ? view->theme() : QString()}});
}

Reply showConfigDialog(Bridge &, const QJsonObject &)
{
    TextView::openOptions();
    return Reply::success();
}

// A plain top-level window around a view: for development and for hosts that have not
// built their widget tree yet. The real IDE embeds views through the `widget` namespace.
Reply showViewWindow(Bridge &b, TextView *view, const QJsonObject &cmd)
{
    auto *window = new QMainWindow;
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(cmd.value("title"_L1).toString(u"Tinox IDE"_s));
    window->setCentralWidget(view);
    window->resize(cmd.value("width"_L1).toInt(900), cmd.value("height"_L1).toInt(600));
    window->show();
    return Reply::success({{u"id"_s, double(b.registerObject(window))}});
}

// Test hook: feeds key events to a view as if the user typed (printable text, \n, \b).
Reply debugType(Bridge &, TextView *view, const QJsonObject &cmd)
{
    for (const QChar c : cmd.value("text"_L1).toString()) {
        const bool enter = c == u'\n';
        const int key = enter ? Qt::Key_Return : c == u'\b' ? Qt::Key_Backspace : Qt::Key_unknown;
        for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, key, Qt::NoModifier, enter ? u"\r"_s : QString(c));
            QCoreApplication::sendEvent(view->text(), &event);
        }
    }
    return Reply::success();
}
} // namespace

TextDocument *documentOf(Bridge &bridge, const QJsonObject &cmd, Reply &fail)
{
    return targetOf<TextDocument>(bridge, cmd.value("target"_L1), u"document"_s, fail);
}

TextView *viewOf(Bridge &bridge, const QJsonObject &cmd, Reply &fail)
{
    return targetOf<TextView>(bridge, cmd.value("target"_L1), u"view"_s, fail);
}

void registerCommand(Bridge &bridge, const char *name, Reply (*run)(Bridge &, TextDocument *, const QJsonObject &))
{
    bridge.registerCommand(QString::fromLatin1(name), [&bridge, run](const QJsonObject &cmd) {
        Reply fail;
        TextDocument *document = documentOf(bridge, cmd, fail);
        return document ? run(bridge, document, cmd) : fail;
    });
}

void registerCommand(Bridge &bridge, const char *name, Reply (*run)(Bridge &, TextView *, const QJsonObject &))
{
    bridge.registerCommand(QString::fromLatin1(name), [&bridge, run](const QJsonObject &cmd) {
        Reply fail;
        TextView *view = viewOf(bridge, cmd, fail);
        return view ? run(bridge, view, cmd) : fail;
    });
}

void registerCommands(Bridge &bridge)
{
    // The text draws itself with QPainter, so a graphics driver would only be another thing that can fail.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }
    // Languages of the user replace those that come with the IDE (tinox-tdx, docs/SYNTAX.md).
    const auto wrong = tdxtext::Language::loadPlugins(
        {u":/tinoxide/syntax"_s, QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/tinox-ide/syntax"_L1});
    for (auto it = wrong.begin(); it != wrong.end(); ++it) {
        qCWarning(lcBridge, "language %s cannot be used: %s", qPrintable(it.key()), qPrintable(it.value()));
    }

    bridge.addNamespace(u"editor"_s);
    const auto plain = [&bridge](const char *name, Reply (*run)(Bridge &, const QJsonObject &)) {
        bridge.registerCommand(QString::fromLatin1(name), [&bridge, run](const QJsonObject &cmd) { return run(bridge, cmd); });
    };
    plain("editor.createDocument", createDocument);
    plain("editor.openDocument", openDocument);
    plain("editor.workspaceEdit", workspaceEdit);
    plain("editor.createView", createView);
    plain("editor.themes", themes);
    plain("editor.showConfigDialog", showConfigDialog);
    registerCommand(bridge, "editor.saveDocument", saveDocument);
    registerCommand(bridge, "editor.loadDocument", loadDocument);
    registerCommand(bridge, "editor.closeDocument", closeDocument);
    registerCommand(bridge, "editor.info", info);
    registerCommand(bridge, "editor.setEndOfLine", setEndOfLine);
    registerCommand(bridge, "editor.setEncoding", setEncoding);
    registerCommand(bridge, "editor.setHighlightingMode", setHighlightingMode);
    registerCommand(bridge, "editor.highlightingModes", highlightingModes);
    registerCommand(bridge, "editor.setText", setText);
    registerCommand(bridge, "editor.getText", getText);
    registerCommand(bridge, "editor.edit", applyEdits);
    registerCommand(bridge, "editor.undo", undo);
    registerCommand(bridge, "editor.redo", redo);
    registerCommand(bridge, "editor.setCursor", setCursor);
    registerCommand(bridge, "editor.getCursor", getCursor);
    registerCommand(bridge, "editor.setSelection", setSelection);
    registerCommand(bridge, "editor.getSelection", getSelection);
    registerCommand(bridge, "editor.setTheme", setTheme);
    registerCommand(bridge, "editor.showViewWindow", showViewWindow);
    registerAnnotationCommands(bridge);
    registerAssistanceCommands(bridge);
    if (bridge.debugCommandsEnabled()) {
        registerCommand(bridge, "editor.debug.type", debugType);
    }
}
} // namespace tkde::editor
