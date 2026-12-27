// Tests what the bridge does on the session bus: `notify.*` and `core.singleInstance`. The bus is one of its own
// (dbus-daemon), with a notification server that records what it is told. Offscreen.
#include "tinoxkde.h"

#include "driver.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QVariantMap>

#include <thread>

/// The notification server of the test. Lives in the UI thread, on a connection of its own.
class Desktop : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    struct Shown {
        uint id;
        QString app, icon, title, text;
        QStringList actions;
        QVariantMap hints;
    };
    QStringList capabilities{"body", "actions"};
    bool closeAtOnce = false;
    QList<Shown> shown;

public Q_SLOTS:
    Q_SCRIPTABLE QStringList GetCapabilities() { return capabilities; }
    Q_SCRIPTABLE uint Notify(const QString &app, uint, const QString &icon, const QString &title, const QString &text,
                             const QStringList &actions, const QVariantMap &hints, int)
    {
        const uint id = 100 + uint(shown.size());
        shown << Shown{id, app, icon, title, text, actions, hints};
        if (closeAtOnce) {
            Q_EMIT NotificationClosed(id, 1); // before the answer, as with "do not disturb"
        }
        return id;
    }

Q_SIGNALS:
    Q_SCRIPTABLE void NotificationClosed(uint id, uint reason);
    Q_SCRIPTABLE void ActionInvoked(uint id, const QString &action);
    Q_SCRIPTABLE void ActivationToken(uint id, const QString &token);
};

static Desktop *g_desktop = nullptr;
static const char kService[] = "org.freedesktop.Notifications";
static const char kPath[] = "/org/freedesktop/Notifications";

template <class F>
static auto onUi(F f)
{
    decltype(f()) result{};
    QMetaObject::invokeMethod(qApp, [&] { result = f(); }, Qt::BlockingQueuedConnection);
    return result;
}

static bool serve(bool on)
{
    return onUi([on] {
        static QDBusConnection bus = [] {
            QDBusConnection own = QDBusConnection::connectToBus(qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS"), "desktop");
            own.registerObject(kPath, g_desktop, QDBusConnection::ExportScriptableContents);
            return own;
        }();
        g_desktop->shown.clear();
        return on ? bus.registerService(kService) : bus.unregisterService(kService);
    });
}

/// Waits until the desktop shows `count` notifications and gives the last one.
static Desktop::Shown shown(int count)
{
    for (int i = 0; i < 500; ++i) {
        const auto all = onUi([] { return g_desktop->shown; });
        if (all.size() >= count) {
            return all.last();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::fprintf(stderr, "FAIL notification %d never came\n", count);
    ++g_failures;
    return {};
}

static int send(Obj fields)
{
    const Obj r = query(cmd("notify.send", fields));
    EXPECT(r.value("ok").toBool());
    return r.value("id").toInt();
}

/// Lets the bridge read the answer to Notify before a signal follows.
static void settle()
{
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

static void testNotifications()
{
    EXPECT(serve(true));
    const int failed = send(Obj{{"event", "buildFailed"},
                                {"title", "Build failed"},
                                {"text", "List<String> & more"},
                                {"urgency", "critical"},
                                {"actions", QJsonArray{Obj{{"id", "show"}, {"text", "Show problems"}}}}});
    Desktop::Shown one = shown(1);
    EXPECT_EQ(one.app, QString("Tinox IDE"));
    EXPECT_EQ(one.title, QString("Build failed"));
    EXPECT_EQ(one.text, QString("List<String> & more")); // this desktop shows the text as it is
    EXPECT_EQ(one.icon, QString("dialog-error"));        // that of the event
    EXPECT_EQ(one.actions, QStringList({"show", "Show problems"}));
    EXPECT_EQ(one.hints.value("urgency").toInt(), 2);
    EXPECT_EQ(int(one.hints.value("urgency").typeId()), int(QMetaType::UChar)); // the specification wants a byte
    EXPECT_EQ(one.hints.value("desktop-entry").toString(), QString("org.subnix.tinoxide"));

    const int plain = send(Obj{{"event", "somethingElse"}, {"icon", "own"}, {"text", "x"}});
    Desktop::Shown two = shown(2);
    EXPECT_EQ(two.title, QString("Tinox IDE"));
    EXPECT_EQ(two.icon, QString("own"));
    EXPECT_EQ(two.hints.value("urgency").toInt(), 1);
    settle();
    drainEvents();

    // what the user does with them; numbers of other programs mean nothing
    onUi([&] {
        Q_EMIT g_desktop->ActionInvoked(77, "show");
        Q_EMIT g_desktop->NotificationClosed(77, 2);
        Q_EMIT g_desktop->ActivationToken(one.id, "token-1");
        Q_EMIT g_desktop->ActionInvoked(one.id, "show");
        Q_EMIT g_desktop->NotificationClosed(one.id, 2);
        return true;
    });
    Obj action = waitFor("notify.action");
    EXPECT_EQ(action.value("id").toInt(), failed);
    EXPECT_EQ(action.value("action").toString(), QString("show"));
    EXPECT_EQ(waitFor("notify.closed").value("id").toInt(), failed);
    EXPECT_EQ(onUi([] { return qEnvironmentVariable("XDG_ACTIVATION_TOKEN"); }), QString("token-1"));

    // the desktop goes away with what it shows, and another one reads the text as markup
    EXPECT(serve(false));
    EXPECT_EQ(waitFor("notify.closed").value("id").toInt(), plain);
    onUi([] {
        g_desktop->capabilities << "body-markup";
        g_desktop->closeAtOnce = true;
        return true;
    });
    EXPECT(serve(true));
    const int quiet = send(Obj{{"event", "buildFinished"}, {"text", "List<String> & more"}});
    EXPECT_EQ(shown(1).text, QString("List&lt;String&gt; &amp; more"));
    EXPECT_EQ(waitFor("notify.closed").value("id").toInt(), quiet);
    EXPECT(waitFor("notify.closed", 200).isEmpty()); // once

    // no desktop that shows any: the IDE goes on and hears that it is gone
    EXPECT(serve(false));
    settle();
    const int nobody = send(Obj{{"event", "buildFinished"}, {"text", "x"}});
    EXPECT_EQ(waitFor("notify.closed").value("id").toInt(), nobody);
}

/// Starts this program again as the second IDE and gives what it printed.
static QString second(const QString &dir)
{
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("XDG_ACTIVATION_TOKEN", "token-2");
    p.setProcessEnvironment(env);
    p.setWorkingDirectory(dir);
    p.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    p.start(QFile::symLinkTarget("/proc/self/exe"), {"--second", "a file.tnx", "ü.tnx"});
    EXPECT(p.waitForFinished(20000));
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

static void testInstance(const QString &dir)
{
    // nobody is running: the other process is the one
    EXPECT_EQ(second(dir), QString("registered=1 handedOver=0"));
    Obj r = query(cmd("core.singleInstance"));
    EXPECT(r.value("ok").toBool() && r.value("registered").toBool() && !r.value("handedOver").toBool());
    EXPECT(query(cmd("core.singleInstance")).value("registered").toBool()); // again changes nothing
    drainEvents();
    EXPECT_EQ(second(dir), QString("registered=0 handedOver=1"));
    const Obj activated = waitFor("core.activated");
    EXPECT_EQ(activated.value("arguments").toArray().size(), 4);
    EXPECT_EQ(activated.value("arguments").toArray().at(2).toString(), QString("a file.tnx"));
    EXPECT_EQ(activated.value("arguments").toArray().at(3).toString(), QString("ü.tnx"));
    EXPECT_EQ(activated.value("workingDirectory").toString(), QDir(dir).canonicalPath());
    EXPECT_EQ(onUi([] { return qEnvironmentVariable("XDG_ACTIVATION_TOKEN"); }), QString("token-2"));
    EXPECT(query(cmd("core.singleInstance", Obj{{"enabled", false}})).value("ok").toBool());
    EXPECT_EQ(second(dir), QString("registered=1 handedOver=0"));
}

int main(int argc, char **argv)
{
    gcInit();
    const bool isSecond = argc > 1 && std::string(argv[1]) == "--second";
    ::setenv("QT_QPA_PLATFORM", "offscreen", 0);
    QTemporaryDir dir;
    ::setenv("XDG_CONFIG_HOME", qPrintable(dir.path()), 1);
    QProcess bus;
    if (!isSecond) {
        bus.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        // not --session: that one would start the services of the computer, its real desktop among them
        QFile config(dir.path() + "/bus.conf");
        EXPECT(config.open(QIODevice::WriteOnly));
        config.write("<busconfig><listen>unix:path=" + dir.path().toUtf8() +
                     "/bus</listen><policy context=\"default\"><allow own=\"*\"/>"
                     "<allow send_destination=\"*\"/><allow receive_sender=\"*\"/></policy></busconfig>");
        config.close();
        bus.start(DBUS_DAEMON, {"--config-file=" + config.fileName(), "--nofork", "--nopidfile", "--print-address"});
        if (!bus.waitForReadyRead(10000)) {
            std::fprintf(stderr, "no bus\n");
            return 1;
        }
        ::setenv("DBUS_SESSION_BUS_ADDRESS", bus.readAllStandardOutput().trimmed().constData(), 1);
    }
    if (tkde_init("tinoxide", "Tinox IDE") != 0) {
        std::fprintf(stderr, "init failed: %s\n", tkde_last_error());
        return 1;
    }
    g_desktop = new Desktop;
    std::thread logic([&] {
        GcAttach gc;
        EXPECT(!waitFor("core.ready").isEmpty());
        if (isSecond) {
            const Obj r = query(cmd("core.singleInstance"));
            std::printf("registered=%d handedOver=%d\n", int(r.value("registered").toBool()), int(r.value("handedOver").toBool()));
        } else {
            testNotifications();
            testInstance(dir.path());
        }
        tkde_post("{\"cmd\":\"core.quit\"}");
    });
    tkde_exec();
    logic.join();
    bus.kill();
    bus.waitForFinished();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures.load());
        return 1;
    }
    if (!isSecond) {
        std::puts("bus ok");
    }
    return 0;
}

#include "bus_test.moc"
