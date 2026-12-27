#include "terminal.h"
#include "../../terminal/widget.h" // the text component has a widget.h, too
#include "../bridge.h"
#include "../widget/ansidecoder.h"
#include "findbar.h"
#include "tinoxkde.h"

#include <KLocalizedString>

#include <QDesktopServices>
#include <QDir>
#include <QFontDatabase>
#include <QJsonArray>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextFragment>
#include <QUrl>
#include <QVBoxLayout>

namespace tkde::terminal
{
namespace
{
// The container stays when the shell ends, with what it printed last, so a redraw never embeds a dead id.
class Terminal : public QWidget
{
public:
    tdxterm::TerminalWidget *shell = nullptr;
    QPlainTextEdit *console = nullptr;
    QString directory;
    AnsiDecoder decoder;
    bool closing = false;
    bool finished = false;

    void append(const QString &text) { decoder.append(console, text); }

    /// Connects the terminal to its menu, the search bar and the questions it asks.
    void furnish(QVBoxLayout *layout)
    {
        auto *bar = new FindBar(shell->session(), this);
        layout->addWidget(shell, 1);
        layout->addWidget(bar);
        setFocusProxy(shell);
        shell->setAccessibleName(i18n("Terminal"));
        connect(bar, &FindBar::closed, shell, qOverload<>(&QWidget::setFocus));
        connect(shell, &tdxterm::TerminalWidget::searchWanted, bar, &FindBar::open);
        connect(shell, &tdxterm::TerminalWidget::contextMenuWanted, this, [this, bar](const QPoint &at) { openMenu(at, bar); });
        connect(shell, &tdxterm::TerminalWidget::pasteDoubtful, this, [this](const QString &text) { askPaste(text); });
        connect(shell, &tdxterm::TerminalWidget::linkChosen, this, [](const QString &address) {
            // Programs can print any address. Files are left out: opening one could run it.
            const QUrl url(address, QUrl::StrictMode);
            if (QStringList{QStringLiteral("https"), QStringLiteral("http"), QStringLiteral("ftp"), QStringLiteral("mailto")}.contains(
                    url.scheme())) {
                QDesktopServices::openUrl(url);
            }
        });
    }

private:
    void openMenu(const QPoint &at, FindBar *bar)
    {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const auto add = [&](const QString &title, const QString &icon, const QKeySequence &keys, bool on, auto run) {
            QAction *action = menu->addAction(QIcon::fromTheme(icon), title, shell, run);
            action->setShortcut(keys); // only shown; the terminal takes the key itself
            action->setEnabled(on);
        };
        using Qt::CTRL, Qt::SHIFT;
        add(i18n("&Copy"), QStringLiteral("edit-copy"), CTRL | SHIFT | Qt::Key_C, shell->session()->hasSelection(),
            [this] { shell->copy(); });
        add(i18n("&Paste"), QStringLiteral("edit-paste"), CTRL | SHIFT | Qt::Key_V, !finished, [this] { shell->paste(); });
        add(i18n("Select &All"), QStringLiteral("edit-select-all"), CTRL | SHIFT | Qt::Key_A, true, [this] { shell->selectAll(); });
        menu->addSeparator();
        add(i18n("Find"), QStringLiteral("edit-find"), CTRL | SHIFT | Qt::Key_F, true, [bar] { bar->open(); });
        add(i18n("Clear"), QStringLiteral("edit-clear-all"), CTRL | SHIFT | Qt::Key_K, true, [this] { shell->clear(); });
        menu->popup(at);
    }

    void askPaste(const QString &text)
    {
        auto *box =
            new QMessageBox(QMessageBox::Warning, i18n("Paste several lines?"),
                            i18n("The program in the terminal runs every line at once, without asking again."), QMessageBox::Cancel, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setTextFormat(Qt::PlainText);
        box->setInformativeText(text.size() > 600 ? text.left(600) + QStringLiteral(" …") : text);
        QPushButton *yes = box->addButton(i18nc("button: paste the text", "Paste"), QMessageBox::AcceptRole);
        box->setDefaultButton(QMessageBox::Cancel);
        connect(box, &QMessageBox::finished, shell, [this, box, yes, text] {
            if (box->clickedButton() == static_cast<QAbstractButton *>(yes)) {
                shell->pasteText(text);
            }
            shell->setFocus();
        });
        box->open();
    }
};

Reply invalid(const QString &message)
{
    return Reply::failure(TKDE_E_INVALID_ARG, message);
}

bool validDirectory(const QString &directory)
{
    if (!QDir::isAbsolutePath(directory) || !QDir(directory).exists()) {
        return false;
    }
    for (const QChar ch : directory) {
        if (ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
            return false;
        }
    }
    return true;
}

Reply create(Bridge &b, const QJsonObject &cmd)
{
    for (const char *field : {"directory", "title", "backend"}) {
        const QString key = QString::fromLatin1(field);
        if (cmd.contains(key) && !cmd.value(key).isString()) {
            return invalid(key + QStringLiteral(" must be a string"));
        }
    }
    const QString backend = cmd.value(QStringLiteral("backend")).toString(QStringLiteral("auto"));
    if (backend != QLatin1String("auto") && backend != QLatin1String("console")) {
        return invalid(QStringLiteral("backend must be auto or console"));
    }
    const QJsonValue program = cmd.value(QStringLiteral("command"));
    if (!program.isUndefined() && !program.isArray()) {
        return invalid(QStringLiteral("command must be an array of strings"));
    }
    QStringList command;
    for (const QJsonValue word : program.toArray()) {
        if (!word.isString() || word.toString().isEmpty()) {
            return invalid(QStringLiteral("command must be an array of strings"));
        }
        command.append(word.toString());
    }
    const QString directory = cmd.value(QStringLiteral("directory")).toString(QDir::homePath());
    if (!validDirectory(directory)) {
        return invalid(QStringLiteral("directory must be an existing absolute directory without control characters"));
    }
    auto *t = new Terminal;
    t->directory = directory;
    t->setWindowTitle(cmd.value(QStringLiteral("title")).toString(QStringLiteral("Terminal")));
    auto *layout = new QVBoxLayout(t);
    layout->setContentsMargins(0, 0, 0, 0);
    QString reason;
    if (backend == QLatin1String("auto")) {
        t->shell = new tdxterm::TerminalWidget(10000, t);
        if (!t->shell->session()->start({command, directory, {}}, reason)) {
            delete std::exchange(t->shell, nullptr);
        }
    }
    const int64_t id = b.registerObject(t);
    if (t->shell) {
        t->furnish(layout);
        QObject::connect(t->shell->session(), &tdxterm::Session::ended, t, [&b, t, id](int code) {
            t->finished = true;
            if (!t->closing) {
                b.emitEvent(QStringLiteral("terminal.finished"), {{QStringLiteral("code"), code}}, id);
            }
        });
    } else {
        t->console = new QPlainTextEdit(t);
        t->console->setReadOnly(true);
        t->console->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        t->console->setMaximumBlockCount(10000);
        layout->addWidget(t->console);
        t->setFocusProxy(t->console);
        t->console->setAccessibleName(i18n("Terminal"));
    }
    return Reply::success({{QStringLiteral("id"), double(id)},
                           {QStringLiteral("backend"), t->shell ? QStringLiteral("terminal") : QStringLiteral("console")},
                           {QStringLiteral("reason"), reason}});
}
} // namespace

void registerCommands(Bridge &b)
{
    b.addNamespace(QStringLiteral("terminal"));
    b.registerCommand(QStringLiteral("terminal.create"), [&b](const QJsonObject &cmd) { return create(b, cmd); });
    for (const QString &verb :
         {QStringLiteral("sendText"), QStringLiteral("setTitle"), QStringLiteral("setDirectory"), QStringLiteral("info")}) {
        b.registerCommand(QStringLiteral("terminal.") + verb, [&b, verb](const QJsonObject &cmd) {
            const auto target = cmd.value(QStringLiteral("target"));
            if (!target.isDouble() || target.toDouble() != double(target.toInteger())) {
                return invalid(QStringLiteral("target must be an integer"));
            }
            auto *t = dynamic_cast<Terminal *>(b.object(target.toInteger()));
            if (!t) {
                return Reply::failure(TKDE_E_NOT_FOUND, QStringLiteral("unknown terminal"));
            }
            if (verb == QLatin1String("info")) {
                return Reply::success({{QStringLiteral("directory"), t->directory},
                                       {QStringLiteral("title"), t->windowTitle()},
                                       {QStringLiteral("backend"), t->console ? QStringLiteral("console") : QStringLiteral("terminal")},
                                       {QStringLiteral("finished"), t->finished}});
            }
            const QString key = verb == QLatin1String("setDirectory") ? QStringLiteral("directory")
                                : verb == QLatin1String("setTitle")   ? QStringLiteral("title")
                                                                      : QStringLiteral("text");
            if (!cmd.value(key).isString()) {
                return invalid(key + QStringLiteral(" must be a string"));
            }
            const QString value = cmd.value(key).toString();
            if (verb == QLatin1String("setTitle")) {
                t->setWindowTitle(value);
            } else if (verb == QLatin1String("setDirectory")) {
                if (!validDirectory(value)) {
                    return invalid(QStringLiteral("directory must be an existing absolute directory without control characters"));
                }
                if (t->shell && !t->finished) {
                    if (!t->shell->session()->foreground().isEmpty()) {
                        return Reply::failure(TKDE_E_FAILED, QStringLiteral("terminal is busy; directory was not changed"));
                    }
                    QString quoted = value;
                    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
                    t->shell->session()->write("\x05\x15 cd -- '" + quoted.toUtf8() + "'\r");
                }
                t->directory = value;
            } else if (t->console) {
                t->append(value);
            } else if (!t->finished) {
                t->shell->session()->write(value.toUtf8());
            } else {
                return Reply::failure(TKDE_E_FAILED, QStringLiteral("terminal process has finished"));
            }
            return Reply::success();
        });
    }
    if (b.debugCommandsEnabled()) {
        b.registerCommand(QStringLiteral("terminal.debug.dump"), [&b](const QJsonObject &cmd) {
            auto *t = dynamic_cast<Terminal *>(b.object(cmd.value(QStringLiteral("target")).toInteger()));
            if (!t) {
                return Reply::failure(TKDE_E_NOT_FOUND, QStringLiteral("unknown terminal"));
            }
            if (t->shell) {
                const tdxterm::Session *session = t->shell->session();
                return Reply::success(
                    {{QStringLiteral("text"), session->textBetween({session->oldest(), 0}, {session->end() - 1, session->columns()})}});
            }
            QJsonArray runs;
            for (QTextBlock block = t->console->document()->begin(); block.isValid(); block = block.next()) {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto fragment = it.fragment();
                    runs.append(QJsonObject{{QStringLiteral("text"), fragment.text()},
                                            {QStringLiteral("color"), fragment.charFormat().foreground().color().name()}});
                }
            }
            return Reply::success({{QStringLiteral("text"), t->console->toPlainText()},
                                   {QStringLiteral("readOnly"), t->console->isReadOnly()},
                                   {QStringLiteral("runs"), runs}});
        });
    }
    // Releasing a terminal is not a process-exit notification.
    b.addReleaseHook([](QObject *object) {
        if (auto *t = dynamic_cast<Terminal *>(object)) {
            t->closing = true;
        }
    });
}
} // namespace tkde::terminal
