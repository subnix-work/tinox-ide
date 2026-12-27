// `notify.*`: desktop notifications through org.freedesktop.Notifications.
#include "dialog.h"

#include "../bridge.h"
#include "../i18n.h"
#include "tinoxkde.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>

#include <optional>

using namespace Qt::StringLiterals;

namespace tkde::notify
{
namespace
{
const QString kService = u"org.freedesktop.Notifications"_s;
const QString kPath = u"/org/freedesktop/Notifications"_s;

struct Notification {
    int64_t id = 0; // ours, the server has its own
    QString title;
    QString text;
    QString icon;
    int urgency = 1;     // 0 low, 1 normal, 2 critical
    QStringList actions; // id, label, id, label …
};

/// The notification server of the desktop, and what it has to show of ours. Nothing here waits for it.
class Server : public QObject
{
    Q_OBJECT
public:
    explicit Server(Bridge &bridge, QObject *parent) : QObject(parent), m_bridge(bridge)
    {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.connect(kService, kPath, kService, u"NotificationClosed"_s, this, SLOT(onClosed(uint, uint)));
        bus.connect(kService, kPath, kService, u"ActionInvoked"_s, this, SLOT(onAction(uint, QString)));
        bus.connect(kService, kPath, kService, u"ActivationToken"_s, this, SLOT(onToken(uint, QString)));
        auto *watcher = new QDBusServiceWatcher(kService, bus, QDBusServiceWatcher::WatchForUnregistration, this);
        connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, &Server::onGone);
    }

    void send(const Notification &n)
    {
        if (m_markup) {
            show(n);
            return;
        }
        // whether the text is read as markup decides how it has to be written
        call(u"GetCapabilities"_s, {}, [this, n](const QDBusPendingCall &reply) {
            const QDBusPendingReply<QStringList> capabilities = reply;
            m_markup = capabilities.isValid() && capabilities.value().contains(u"body-markup"_s);
            show(n);
        });
    }

private Q_SLOTS:
    void onClosed(uint server, uint /*reason*/)
    {
        if (const int64_t id = m_shown.take(server)) {
            closed(id);
        } else if (m_pending > 0) {
            m_early << server; // before the answer that tells us its number
        }
    }
    void onAction(uint server, const QString &action)
    {
        if (const int64_t id = m_shown.value(server)) {
            m_bridge.emitEvent(u"notify.action"_s, {{u"id"_s, double(id)}, {u"action"_s, action}});
        }
    }
    void onToken(uint server, const QString &token)
    {
        if (m_shown.contains(server)) {
            qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8()); // lets the window come to the front for the action
        }
    }
    void onGone()
    {
        m_markup.reset(); // the next server may be another one
        const QList<int64_t> gone = m_shown.values();
        m_shown.clear();
        for (const int64_t id : gone) {
            closed(id);
        }
    }

private:
    template <class Then>
    void call(const QString &method, const QVariantList &arguments, Then then)
    {
        QDBusMessage message = QDBusMessage::createMethodCall(kService, kPath, kService, method);
        message.setArguments(arguments);
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, then] {
            then(*watcher);
            watcher->deleteLater();
        });
    }

    void show(const Notification &n)
    {
        const QVariantMap hints{{u"urgency"_s, QVariant::fromValue(uchar(n.urgency))},
                                {u"desktop-entry"_s, QGuiApplication::desktopFileName()}};
        const QString text = m_markup.value_or(false) ? n.text.toHtmlEscaped() : n.text;
        ++m_pending;
        call(u"Notify"_s, {QGuiApplication::applicationDisplayName(), 0U, n.icon, n.title, text, n.actions, hints, -1},
             [this, id = n.id](const QDBusPendingCall &answer) {
                 const QDBusPendingReply<uint> reply = answer;
                 --m_pending;
                 if (reply.isError()) {
                     qCInfo(lcBridge) << "no notification:" << reply.error().message();
                     closed(id);
                 } else if (m_early.removeAll(reply.value()) > 0) {
                     closed(id);
                 } else {
                     m_shown.insert(reply.value(), id);
                 }
                 if (m_pending == 0) {
                     m_early.clear(); // of other programs
                 }
             });
    }

    void closed(int64_t id) { m_bridge.emitEvent(u"notify.closed"_s, {{u"id"_s, double(id)}}); }

    Bridge &m_bridge;
    std::optional<bool> m_markup; // unknown until the server was asked
    QHash<uint, int64_t> m_shown; // number of the server -> ours
    QList<uint> m_early;
    int m_pending = 0;
};

Reply invalid(const QString &message)
{
    return Reply::failure(TKDE_E_INVALID_ARG, message);
}

QString iconOf(const QString &event)
{
    static const QHash<QString, QString> icons{
        {u"buildFinished"_s, u"dialog-ok-apply"_s},      {u"buildFailed"_s, u"dialog-error"_s},
        {u"testsFinished"_s, u"dialog-ok-apply"_s},      {u"testsFailed"_s, u"dialog-warning"_s},
        {u"languageServerCrashed"_s, u"dialog-error"_s}, {u"internalError"_s, u"dialog-error"_s},
    };
    return icons.value(event, QGuiApplication::desktopFileName());
}

int64_t g_nextId = 1;

Reply send(Bridge &b, const QJsonObject &cmd)
{
    const QString event = cmd.value(u"event"_s).toString();
    if (event.isEmpty()) {
        return invalid(u"\"event\" says what has happened (buildFinished, buildFailed, ...)"_s);
    }
    for (const char *name : {"title", "text", "icon", "component", "urgency"}) {
        const QString n = QString::fromLatin1(name);
        if (cmd.contains(n) && !cmd.value(n).isString()) {
            return invalid(u"\"%1\" must be a string"_s.arg(n));
        }
    }
    Notification n;
    if (cmd.contains(u"urgency"_s)) {
        static const QHash<QString, int> urgencies{{u"low"_s, 0}, {u"normal"_s, 1}, {u"high"_s, 1}, {u"critical"_s, 2}};
        const auto urgency = urgencies.constFind(cmd.value(u"urgency"_s).toString());
        if (urgency == urgencies.constEnd()) {
            return invalid(u"\"urgency\" is low, normal, high or critical"_s);
        }
        n.urgency = *urgency;
    }
    for (const QJsonValue &a : cmd.value(u"actions"_s).toArray()) {
        const QString id = a.toObject().value(u"id"_s).toString();
        const QString text = a.toObject().value(u"text"_s).toString();
        if (id.isEmpty() || text.isEmpty()) {
            return invalid(u"an action is {id, text}"_s);
        }
        n.actions << id << tr(text);
    }
    n.id = g_nextId++;
    n.title = tr(cmd.value(u"title"_s).toString());
    n.text = tr(cmd.value(u"text"_s).toString());
    if (n.title.isEmpty()) { // the specification wants one
        n.title = QGuiApplication::applicationDisplayName();
    }
    n.icon = cmd.value(u"icon"_s).toString();
    if (n.icon.isEmpty()) {
        n.icon = iconOf(event);
    }
    static auto *server = new Server(b, qApp);
    server->send(n);
    return Reply::success({{u"id"_s, double(n.id)}});
}
} // namespace

void registerCommands(Bridge &bridge)
{
    bridge.addNamespace(u"notify"_s);
    bridge.registerCommand(u"notify.send"_s, [&bridge](const QJsonObject &cmd) { return send(bridge, cmd); });
}
} // namespace tkde::notify

#include "notify.moc"
