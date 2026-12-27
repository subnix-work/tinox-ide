#include "instance.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace tkde
{
namespace
{
const QString kPath = u"/org/subnix/tinoxide/Instance"_s;
const QString kInterface = u"org.subnix.tinoxide.Instance"_s;
constexpr int kTimeout = 5000; // ms; the other process may be starting
constexpr char kToken[] = "XDG_ACTIVATION_TOKEN";

/// The real command line; Qt gets only the program's name from the bridge.
QStringList commandLine()
{
    QStringList out;
    QFile file(u"/proc/self/cmdline"_s);
    if (file.open(QIODevice::ReadOnly)) {
        QByteArray all = file.readAll();
        if (all.endsWith('\0')) {
            all.chop(1);
        }
        for (const QByteArray &argument : all.split('\0')) {
            out << QFile::decodeName(argument);
        }
    }
    return out;
}
} // namespace

Instance::Instance(const QString &app, QObject *parent)
    : QObject(parent), m_name(u"org.subnix."_s + QString(app).replace(QRegularExpression(u"[^A-Za-z0-9_]"_s), u"_"_s))
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    // the object first: whoever finds the name must find it, too
    bus.registerObject(kPath, this, QDBusConnection::ExportScriptableSlots);
    m_registered = bus.registerService(m_name);
    if (m_registered) {
        return;
    }
    bus.unregisterObject(kPath);
    QVariantMap platform;
    if (qEnvironmentVariableIsSet(kToken)) {
        platform.insert(u"activation-token"_s, qEnvironmentVariable(kToken));
    }
    QDBusMessage call = QDBusMessage::createMethodCall(m_name, kPath, kInterface, u"Activate"_s);
    call << commandLine() << QDir::currentPath() << platform;
    m_handedOver = bus.call(call, QDBus::Block, kTimeout).type() == QDBusMessage::ReplyMessage;
}

Instance::~Instance()
{
    if (m_registered) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterService(m_name);
        bus.unregisterObject(kPath);
    }
}

void Instance::Activate(const QStringList &arguments, const QString &workingDirectory, const QVariantMap &platform)
{
    // with the token of the process the user has just started, Wayland lets the window come to the front
    if (const QString token = platform.value(u"activation-token"_s).toString(); !token.isEmpty()) {
        qputenv(kToken, token.toUtf8());
    }
    Q_EMIT activated(arguments, workingDirectory);
}
} // namespace tkde
