// One running IDE per user: the first process takes a name on the session bus, a later one hands its command
// line to it.
#ifndef TINOXKDE_INSTANCE_H
#define TINOXKDE_INSTANCE_H

#include <QObject>
#include <QStringList>
#include <QVariantMap>

namespace tkde
{
class Instance : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.subnix.tinoxide.Instance")
public:
    /// `app` is the application name, "tinoxide"; the name on the bus is "org.subnix.tinoxide".
    explicit Instance(const QString &app, QObject *parent = nullptr);
    ~Instance() override;

    /// True when this process is the one. Without a session bus no process is.
    bool isRegistered() const { return m_registered; }
    /// True when another process is running and has taken the command line of this one.
    bool isHandedOver() const { return m_handedOver; }

public Q_SLOTS:
    Q_SCRIPTABLE void Activate(const QStringList &arguments, const QString &workingDirectory, const QVariantMap &platform);

Q_SIGNALS:
    void activated(const QStringList &arguments, const QString &workingDirectory);

private:
    QString m_name;
    bool m_registered = false;
    bool m_handedOver = false;
};
} // namespace tkde

#endif // TINOXKDE_INSTANCE_H
