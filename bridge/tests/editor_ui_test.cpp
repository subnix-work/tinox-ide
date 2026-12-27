// The parts of an editor view that a user works with: search bar, options, text size; and what
// happens to files with unusual line ends or that another program changes. Offscreen.
#include "tinoxkde.h"

#include "driver.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>

#include <chrono>
#include <thread>

static bool ok(const Obj &reply)
{
    return reply.value(QStringLiteral("ok")).toBool();
}

/// Runs on the main thread and waits for it.
template <typename F>
static auto onUi(F run)
{
    decltype(run()) out{};
    QMetaObject::invokeMethod(qApp, [&] { out = run(); }, Qt::BlockingQueuedConnection);
    return out;
}

static QWidget *editor()
{
    const QWidgetList all = QApplication::allWidgets();
    for (QWidget *w : all) {
        if (QByteArray(w->metaObject()->className()) == "tkde::editor::TextView") {
            return w;
        }
    }
    return nullptr;
}

template <typename T>
static T *named(const QString &name)
{
    const QList<T *> all = editor()->findChildren<T *>();
    for (T *w : all) {
        if (w->accessibleName() == name || w->property("text").toString() == name) {
            return w;
        }
    }
    return nullptr;
}

static bool trigger(const char *action)
{
    auto *a = editor() ? editor()->findChild<QAction *>(QLatin1String(action)) : nullptr;
    if (a) {
        a->trigger();
    }
    return a != nullptr;
}

static QString textOf(int64_t doc)
{
    return query(cmd("editor.getText", Obj{{"target", double(doc)}})).value(QStringLiteral("text")).toString();
}

static bool shows(const QString &label)
{
    for (int i = 0; i < 100; ++i) {
        if (onUi([&] { return named<QLabel>(label) != nullptr; })) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

static void testSearch()
{
    const int64_t doc = idOf(query(cmd("editor.createDocument", Obj{{"text", "one two One\nphone one\n"}})));
    const int64_t view = idOf(query(cmd("editor.createView", Obj{{"document", double(doc)}})));
    EXPECT(onUi([] {
        editor()->resize(900, 400);
        editor()->show();
        editor()->activateWindow();
        return QTest::qWaitForWindowActive(editor());
    }));
    EXPECT(onUi([] { return trigger("find"); }));
    EXPECT(onUi([] {
        QLineEdit *find = named<QLineEdit>(QStringLiteral("Find"));
        return find && find->isVisible() && find->hasFocus() && !named<QLineEdit>(QStringLiteral("Replace with"))->isVisible();
    }));
    onUi([] {
        QTest::keyClicks(named<QLineEdit>(QStringLiteral("Find")), QStringLiteral("one"));
        return 0;
    });
    EXPECT(shows(QStringLiteral("4 matches")));
    onUi([] {
        named<QCheckBox>(QStringLiteral("Whole words"))->click();
        named<QCheckBox>(QStringLiteral("Match case"))->click();
        return 0;
    });
    EXPECT(shows(QStringLiteral("2 matches")));
    // Return in the field goes to the next match
    onUi([] {
        QTest::keyClick(named<QLineEdit>(QStringLiteral("Find")), Qt::Key_Return);
        return 0;
    });
    const Obj selected = query(cmd("editor.getSelection", Obj{{"target", double(view)}}));
    EXPECT_EQ(
        selected.value(QStringLiteral("range")).toObject().value(QStringLiteral("start")).toObject().value(QStringLiteral("line")).toInt(),
        1);

    EXPECT(onUi([] { return trigger("replace"); }));
    onUi([] {
        named<QLineEdit>(QStringLiteral("Replace with"))->setText(QStringLiteral("1"));
        named<QToolButton>(QStringLiteral("Replace All"))->click();
        return 0;
    });
    EXPECT_EQ(textOf(doc), QStringLiteral("1 two One\nphone 1\n"));
    EXPECT(ok(query(cmd("editor.undo", Obj{{"target", double(view)}}))));
    EXPECT_EQ(textOf(doc), QStringLiteral("one two One\nphone one\n")); // one step
    // a wrong pattern is explained instead of searched
    onUi([] {
        named<QCheckBox>(QStringLiteral("Regular expression"))->click();
        named<QLineEdit>(QStringLiteral("Find"))->setText(QStringLiteral("(one"));
        return 0;
    });
    EXPECT(!shows(QStringLiteral("Not found")));
    onUi([] {
        QTest::keyClick(named<QLineEdit>(QStringLiteral("Find")), Qt::Key_Escape);
        return 0;
    });
    EXPECT(onUi([] { return !named<QLineEdit>(QStringLiteral("Find"))->isVisible(); }));
    EXPECT(query(cmd("widget.debug.focus")).value(QStringLiteral("chain")).toString().contains(QStringLiteral("tdxtext::")));

    // the text size is kept, and there is a way back
    EXPECT(onUi([] { return trigger("larger") && trigger("larger"); }));
    const auto stored = [] {
        QFile f(qEnvironmentVariable("XDG_CONFIG_HOME") + QStringLiteral("/editor-ui-testrc"));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    };
    EXPECT(stored().contains(QStringLiteral("[Text View]")) && !stored().contains(QStringLiteral("fontSize=0")));
    EXPECT(onUi([] { return trigger("standardSize"); }));
    EXPECT(stored().contains(QStringLiteral("fontSize=0")));

    EXPECT(ok(query(cmd("editor.showConfigDialog"))));
    onUi([] {
        const QWidgetList all = QApplication::topLevelWidgets();
        for (QWidget *w : all) {
            if (w->objectName() == QLatin1String("editorOptions")) {
                w->findChildren<QSpinBox *>().at(1)->setValue(3);
                static_cast<QDialog *>(w)->accept();
            }
        }
        return 0;
    });
    EXPECT(stored().contains(QStringLiteral("tabWidth=3")));
    // the document first: the window is the last one, and closing it would end the application
    tkde_release(doc);
}

static void write(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) {
        ++g_failures;
    }
}
static QByteArray read(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static bool append(int64_t doc, const char *text)
{
    const Obj start{{"line", 0}, {"character", 0}};
    return ok(
        query(cmd("editor.edit", Obj{{"target", double(doc)},
                                     {"edits", QJsonArray{Obj{{"range", Obj{{"start", start}, {"end", start}}}, {"newText", text}}}}})));
}

static void testFiles(const QString &dir)
{
    const QString mac = dir + QStringLiteral("/mac.txt");
    write(mac, "a\rb\r");
    const int64_t doc = idOf(query(cmd("editor.openDocument", Obj{{"url", mac}})));
    EXPECT_EQ(textOf(doc), QStringLiteral("a\nb\n"));
    EXPECT_EQ(query(cmd("editor.info", Obj{{"target", double(doc)}})).value(QStringLiteral("endOfLine")).toString(), QStringLiteral("cr"));
    EXPECT(append(doc, "x"));
    EXPECT(ok(query(cmd("editor.saveDocument", Obj{{"target", double(doc)}}))));
    EXPECT_EQ(read(mac), QByteArray("xa\rb\r"));

    // what another program wrote is not lost: saving is refused once, and works for who insists
    write(mac, "theirs, and longer\r");
    EXPECT(append(doc, "y"));
    EXPECT(errorCode(query(cmd("editor.saveDocument", Obj{{"target", double(doc)}}))) != 0);
    EXPECT_EQ(read(mac), QByteArray("theirs, and longer\r"));
    EXPECT(ok(query(cmd("editor.saveDocument", Obj{{"target", double(doc)}}))));
    EXPECT_EQ(read(mac), QByteArray("yxa\rb\r"));
    tkde_release(doc);

    // a character the encoding lacks is an error, not a question mark
    const QString latin = dir + QStringLiteral("/latin.txt");
    write(latin, "caf\xe9\n");
    const int64_t old = idOf(query(cmd("editor.openDocument", Obj{{"url", latin}, {"encoding", "ISO-8859-1"}})));
    EXPECT(append(old, "€"));
    EXPECT(!ok(query(cmd("editor.saveDocument", Obj{{"target", double(old)}}))));
    EXPECT_EQ(read(latin), QByteArray("caf\xe9\n"));
    tkde_release(old);
}

static void driver(const QString &dir)
{
    GcAttach gc;
    EXPECT(!waitFor("core.ready").isEmpty());
    testFiles(dir);
    testSearch();
    tkde_post("{\"cmd\":\"core.quit\"}");
}

int main()
{
    gcInit();
    ::setenv("QT_QPA_PLATFORM", "offscreen", 0);
    ::setenv("LANGUAGE", "en", 1);
    ::setenv("TKDE_DEBUG_COMMANDS", "1", 1);
    ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent", 1); // never the desktop of who runs this
    QTemporaryDir dir;
    ::setenv("XDG_CONFIG_HOME", qPrintable(dir.path()), 1); // the options of the user are theirs
    if (tkde_init("editor-ui-test", "Editor UI test") != 0) {
        std::fprintf(stderr, "init failed: %s\n", tkde_last_error());
        return 1;
    }
    std::thread logic(driver, dir.path());
    tkde_exec();
    logic.join();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures.load());
        return 1;
    }
    std::puts("editor ui ok");
    return 0;
}
