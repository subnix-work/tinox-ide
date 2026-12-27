#include "tinoxkde.h"

#include "driver.h"
#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <thread>

/// Runs a function on Qt's thread and returns what it says.
template <typename F>
static auto onQt(F what)
{
    decltype(what()) out{};
    QMetaObject::invokeMethod(qApp, [&] { out = what(); }, Qt::BlockingQueuedConnection);
    return out;
}

template <typename F>
static bool eventually(F what)
{
    for (int i = 0; i < 250; ++i) {
        if (what()) {
            return true;
        }
        QThread::msleep(20);
    }
    return false;
}

static void driver(const QString &directory)
{
    GcAttach gc;
    EXPECT(!waitFor("core.ready").isEmpty());
    const auto baseline = query(cmd("core.debug.objects"))["count"].toInteger();
    EXPECT(query(cmd("core.capabilities"))["namespaces"].toArray().contains("terminal"));
    EXPECT_EQ(errorCode(query(cmd("terminal.create", {{"directory", "/no-such-tinox-directory"}}))), int(TKDE_E_INVALID_ARG));
    EXPECT_EQ(errorCode(query(cmd("terminal.create", {{"directory", directory}, {"backend", "bad"}}))), int(TKDE_E_INVALID_ARG));
    const Obj created = query(cmd("terminal.create", {{"directory", directory}, {"backend", "console"}}));
    const auto id = idOf(created);
    EXPECT(id > 0);
    EXPECT_EQ(created["backend"].toString(), QString("console"));
    auto call = [id](const char *name, Obj fields = {}) {
        fields.insert("target", double(id));
        return query(cmd(name, fields));
    };
    // Real dock embedding and destruction use the same path as the IDE.
    const QString tree =
        QString(
            R"({"type":"QMainWindow","key":"main","children":[{"type":"QDockWidget","key":"dock","props":{"title":"Terminal"},"children":[{"type":"Embed","key":"terminal","object":%1}]}]})")
            .arg(id);
    const Obj mounted = query(cmd("widget.mount", {{"tree", QJsonDocument::fromJson(tree.toUtf8()).object()}}));
    EXPECT(mounted["ok"].toBool());
    EXPECT(call("terminal.sendText", {{"text", "plain \033[3"}})["ok"].toBool());
    EXPECT(call("terminal.sendText", {{"text", "1mred\033[0m normal\n"}})["ok"].toBool());
    const Obj dump = call("terminal.debug.dump");
    EXPECT_EQ(dump["text"].toString(), QString("plain red normal\n"));
    EXPECT(dump["readOnly"].toBool());
    bool red = false;
    for (const auto &run : dump["runs"].toArray()) {
        if (run.toObject()["text"] == "red") {
            red = run.toObject()["color"] == "#aa0000";
        }
    }
    EXPECT(red);
    EXPECT(call("terminal.setTitle", {{"title", "Build output"}})["ok"].toBool());
    EXPECT_EQ(call("terminal.info")["title"].toString(), QString("Build output"));
    EXPECT_EQ(errorCode(call("terminal.setDirectory", {{"directory", "relative"}})), int(TKDE_E_INVALID_ARG));
    const QString controlPath = directory + QStringLiteral("/control") + QChar(3);
    EXPECT(QDir().mkpath(controlPath));
    EXPECT_EQ(errorCode(call("terminal.setDirectory", {{"directory", controlPath}})), int(TKDE_E_INVALID_ARG));
    EXPECT_EQ(errorCode(query(cmd("terminal.create", {{"directory", controlPath}}))), int(TKDE_E_INVALID_ARG));
    EXPECT_EQ(call("terminal.info")["directory"].toString(), directory);
    EXPECT(call("terminal.setDirectory", {{"directory", "/"}})["ok"].toBool());
    EXPECT_EQ(call("terminal.info")["directory"].toString(), QString("/"));
    EXPECT_EQ(errorCode(call("terminal.sendText", {{"text", 7}})), int(TKDE_E_INVALID_ARG));
    EXPECT_EQ(errorCode(query(cmd("terminal.info", {{"target", 1.5}}))), int(TKDE_E_INVALID_ARG));
    tkde_release(idOf(mounted));
    tkde_release(id);
    EXPECT_EQ(errorCode(call("terminal.info")), int(TKDE_E_NOT_FOUND));

    // Only the current page of tabs and stacks is shown; others would shine through beside a terminal.
    const Obj pages = query(cmd("widget.mount", {{"tree", QJsonDocument::fromJson(R"({"type":"QMainWindow","key":"pages","children":[
        {"type":"QTabWidget","key":"tabs","children":[{"type":"QLabel","key":"one"},{"type":"QLabel","key":"two"},{"type":"QLabel","key":"three"}]}]})")
                                                              .object()}}));
    EXPECT(pages["ok"].toBool());
    EXPECT_EQ(onQt([] {
                  QStringList visible;
                  for (QWidget *each : QApplication::allWidgets()) {
                      if (each->objectName() == "pages") {
                          each->show();
                      }
                  }
                  for (QWidget *each : QApplication::allWidgets()) {
                      if (each->inherits("QLabel") && each->isVisible()) {
                          visible.append(each->objectName());
                      }
                  }
                  return visible.join(QLatin1Char(' '));
              }),
              QString("one"));

    // A program that cannot be started leaves the console, with the reason.
    EXPECT_EQ(errorCode(query(cmd("terminal.create", {{"directory", directory}, {"command", "sh"}}))), int(TKDE_E_INVALID_ARG));
    EXPECT_EQ(errorCode(query(cmd("terminal.create", {{"directory", directory}, {"command", QJsonArray{1}}}))), int(TKDE_E_INVALID_ARG));
    const Obj missing = query(cmd("terminal.create", {{"directory", directory}, {"command", QJsonArray{"/no/such/program"}}}));
    EXPECT_EQ(missing["backend"].toString(), QString("console"));
    EXPECT(!missing["reason"].toString().isEmpty());
    tkde_release(idOf(missing));

    // The user's shell
    const Obj started = query(cmd("terminal.create", {{"directory", directory}}));
    const auto shell = idOf(started);
    EXPECT(shell > 0);
    EXPECT_EQ(started["backend"].toString(), QString("terminal"));
    EXPECT(started["reason"].toString().isEmpty());
    const auto tell = [shell](const char *name, Obj fields = {}) {
        fields.insert("target", double(shell));
        return query(cmd(name, fields));
    };
    const auto shows = [&](const QString &text) {
        return eventually([&] { return tell("terminal.debug.dump")["text"].toString().contains(text); });
    };
    const QString shellTree =
        QString(R"({"type":"QMainWindow","key":"main","children":[{"type":"Embed","key":"terminal","object":%1}]})").arg(shell);
    const Obj shown = query(cmd("widget.mount", {{"tree", QJsonDocument::fromJson(shellTree.toUtf8()).object()}}));
    EXPECT(shown["ok"].toBool());
    const auto withWindow = query(cmd("core.debug.objects"))["count"].toInteger();
    EXPECT(withWindow > baseline + 1);
    const auto scene = [] {
        for (QWidget *each : QApplication::allWidgets()) {
            if (each->inherits("tdxterm::TerminalWidget")) {
                return each->focusProxy();
            }
        }
        return static_cast<QWidget *>(nullptr);
    };
    EXPECT(onQt([&] {
        scene()->window()->show();
        return QTest::qWaitForWindowExposed(scene()->window());
    }));

    // Its directory follows, unless a program is running.
    const QString project = directory + QStringLiteral("/project 'quoted' $name");
    EXPECT(QDir().mkpath(project));
    EXPECT(tell("terminal.setDirectory", {{"directory", project}})["ok"].toBool());
    const QString output = directory + QStringLiteral("/pwd.txt");
    tell("terminal.sendText", {{"text", QString("pwd > '%1'; echo do''ne\n").arg(output)}});
    EXPECT(shows("\ndone"));
    QFile outputFile(output);
    EXPECT(outputFile.open(QIODevice::ReadOnly));
    EXPECT_EQ(outputFile.readAll(), (project + QLatin1Char('\n')).toUtf8());
    tell("terminal.sendText", {{"text", "echo wait''ing; cat\n"}});
    EXPECT(shows("\nwaiting"));
    EXPECT(eventually([&] { return errorCode(tell("terminal.setDirectory", {{"directory", directory}})) == int(TKDE_E_FAILED); }));
    EXPECT_EQ(tell("terminal.info")["directory"].toString(), project);

    // Several lines for a program that does not mark pasted text (cat): only after a question
    const auto paste = [&](const char *button) {
        return onQt([&] {
            QGuiApplication::clipboard()->setText(QStringLiteral("first\nsecond\n"));
            QTest::keyClick(scene(), Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
            auto *box = scene()->window()->findChild<QMessageBox *>();
            if (!box || !box->informativeText().contains("second")) {
                return false;
            }
            for (QAbstractButton *each : box->buttons()) {
                if (each->text().remove(QLatin1Char('&')) == QLatin1String(button)) {
                    each->click();
                    return true;
                }
            }
            return false;
        });
    };
    EXPECT(paste("Cancel"));
    QThread::msleep(100);
    EXPECT(!tell("terminal.debug.dump")["text"].toString().contains("second"));
    EXPECT(paste("Paste"));
    EXPECT(shows("second\nsecond") || shows("first\nsecond"));

    // Menu and search
    EXPECT(onQt([&] {
        QTest::keyClick(scene(), Qt::Key_Menu);
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        const bool ok = menu && menu->actions().size() == 6 && !menu->actions().at(0)->isEnabled();
        if (menu) {
            menu->close();
        }
        return ok;
    }));
    const auto selection = [&] {
        QTest::keyClick(scene(), Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        return QGuiApplication::clipboard()->text();
    };
    const QString found = onQt([&] {
        scene()->setFocus();
        QTest::keyClick(scene(), Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        auto *text = qobject_cast<QLineEdit *>(scene()->window()->focusWidget());
        if (!text) {
            return QStringLiteral("no search bar");
        }
        QTest::keyClicks(text, "WAITing");
        QTest::keyClick(text, Qt::Key_Return);
        QTest::keyClick(text, Qt::Key_Escape);
        return scene()->window()->focusWidget() == scene() ? selection() : QStringLiteral("no focus");
    });
    EXPECT_EQ(found, QString("waiting"));

    // The end
    tell("terminal.sendText", {{"text", QString(QChar(4))}}); // ends cat
    tell("terminal.sendText", {{"text", "exit 7\n"}});
    const Obj finished = waitFor("terminal.finished");
    EXPECT_EQ(finished["target"].toInteger(), shell);
    EXPECT_EQ(finished["code"].toInt(), 7);
    EXPECT(tell("terminal.info")["finished"].toBool());
    EXPECT(shows("waiting")); // can still be read
    EXPECT_EQ(errorCode(tell("terminal.sendText", {{"text", "echo late\n"}})), int(TKDE_E_FAILED));
    EXPECT(tell("terminal.setDirectory", {{"directory", directory}})["ok"].toBool());

    // Releasing a running one ends it, without an event.
    const Obj running =
        query(cmd("terminal.create", {{"directory", directory}, {"command", QJsonArray{"sh", "-c", "echo $$ > pid; exec sleep 60"}}}));
    QFile pid(directory + QStringLiteral("/pid"));
    EXPECT(eventually([&] { return pid.size() > 0; }));
    EXPECT(pid.open(QIODevice::ReadOnly));
    const QString process = QStringLiteral("/proc/") + QString::fromLatin1(pid.readAll().trimmed());
    EXPECT(QFile::exists(process));
    EXPECT_EQ(int(tkde_release(idOf(running))), int(TKDE_OK));
    EXPECT(eventually([&] { return !QFile::exists(process); }));

    tkde_release(shell);
    drainEvents();
    tkde_release(idOf(pages));
    // Only the window is left. It is not released: the event loop would end with the last one.
    EXPECT_EQ(query(cmd("core.debug.objects"))["count"].toInteger(), withWindow - 1 - 6); // the shell; the pages and their mount
    tkde_post("{\"cmd\":\"core.quit\"}");
}

int main()
{
    gcInit();
    ::setenv("QT_QPA_PLATFORM", "offscreen", 1);
    ::setenv("TKDE_DEBUG_COMMANDS", "1", 1);
    ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent", 1); // never the desktop of who runs this
    QTemporaryDir directory;
    ::setenv("XDG_CONFIG_HOME", qPrintable(directory.path()), 1);
    ::setenv("XDG_DATA_HOME", qPrintable(directory.path()), 1);
    ::setenv("HOME", qPrintable(directory.path()), 1); // no settings of the user's shell
    ::setenv("SHELL", "/bin/sh", 1);
    ::setenv("QT_QUICK_BACKEND", "software", 1);
    if (tkde_init("terminal-test", "Terminal Test") != 0) {
        return 1;
    }
    std::thread logic(driver, directory.path());
    tkde_exec();
    logic.join();
    return g_failures ? 1 : 0;
}
