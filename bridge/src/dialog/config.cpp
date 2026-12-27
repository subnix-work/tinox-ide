#include "configutil.h"
#include "dialog.h"

#include "../bridge.h"
#include "tinoxkde.h"

#include <QColor>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QTimer>

#include <map>
#include <memory>

namespace tkde::config
{
Group groupOf(const File::Ptr &config, const QString &path)
{
    // "Editor/Fonts" is the group Fonts inside the group Editor
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    Group g = config->group(parts.value(0));
    for (int i = 1; i < parts.size(); ++i) {
        g = g.group(parts.at(i));
    }
    return g;
}

void writeValue(Group &g, const QString &key, const QVariant &value)
{
    switch (value.typeId()) {
    case QMetaType::Bool:
        return g.write(key, value.toBool());
    case QMetaType::LongLong:
        return g.write(key, value.toLongLong());
    case QMetaType::Double:
        return g.write(key, value.toDouble());
    case QMetaType::QStringList:
        return g.write(key, value.toStringList());
    case QMetaType::QColor:
        return g.write(key, value.value<QColor>());
    default:
        return g.write(key, value.toString());
    }
}

QVariant fromJson(const QJsonValue &v, const QString &type, QString &error)
{
    if (type == QLatin1String("string") || (type.isEmpty() && v.isString())) {
        return v.toString();
    }
    if (type == QLatin1String("bool") || (type.isEmpty() && v.isBool())) {
        return v.toBool();
    }
    if (type == QLatin1String("int") || (type.isEmpty() && v.isDouble() && v.toDouble() == double(qint64(v.toDouble())))) {
        return qint64(v.toDouble());
    }
    if (type == QLatin1String("double") || (type.isEmpty() && v.isDouble())) {
        return v.toDouble();
    }
    if (type == QLatin1String("stringList") || (type.isEmpty() && v.isArray())) {
        QStringList l;
        for (const QJsonValue &i : v.toArray()) {
            if (!i.isString()) {
                error = QStringLiteral("a list holds strings only");
                return QVariant();
            }
            l << i.toString();
        }
        return l;
    }
    if (type == QLatin1String("color")) {
        if (!QColor::isValidColorName(v.toString())) {
            error = QStringLiteral("'%1' is not a colour").arg(v.toString());
            return QVariant();
        }
        return QColor::fromString(v.toString());
    }
    error = QStringLiteral("cannot store this value as '%1'").arg(type.isEmpty() ? QStringLiteral("this JSON type") : type);
    return QVariant();
}

QJsonValue toJson(const Group &g, const QString &key, const QString &type, const QJsonValue &def)
{
    QString t = type;
    if (t.isEmpty()) {
        t = def.isBool()     ? QStringLiteral("bool")
            : def.isDouble() ? (def.toDouble() == double(qint64(def.toDouble())) ? QStringLiteral("int") : QStringLiteral("double"))
            : def.isArray()  ? QStringLiteral("stringList")
                             : QStringLiteral("string");
    }
    if (t == QLatin1String("bool")) {
        return g.read(key, def.toBool());
    }
    if (t == QLatin1String("int")) {
        return double(g.read(key, qint64(def.toDouble())));
    }
    if (t == QLatin1String("double")) {
        return g.read(key, def.toDouble());
    }
    if (t == QLatin1String("stringList")) {
        QStringList defaults;
        for (const QJsonValue &i : def.toArray()) {
            defaults << i.toString();
        }
        QJsonArray out;
        for (const QString &s : g.read(key, defaults)) {
            out.append(s);
        }
        return out;
    }
    if (t == QLatin1String("color")) {
        return g.read(key, QColor::fromString(def.toString())).name();
    }
    return g.read(key, def.toString());
}

namespace
{
Reply invalid(const QString &message)
{
    return Reply::failure(TKDE_E_INVALID_ARG, message);
}

/// Reports what other programs change in a file.
class Watch : public QObject
{
public:
    Watch(Bridge &bridge, File::Ptr file) : m_bridge(bridge), m_file(std::move(file))
    {
        m_file->track(true);
        m_delay.setSingleShot(true);
        m_delay.setInterval(50); // a file is written in several steps
        connect(&m_delay, &QTimer::timeout, this, &Watch::compare);
        // the directory too: most programs replace the file, which ends the watch on it
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_delay, qOverload<>(&QTimer::start));
        connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_delay, qOverload<>(&QTimer::start));
        m_watcher.addPath(QFileInfo(m_file->path()).absolutePath());
        watchFile();
    }

    ~Watch() override { m_file->track(false); }

    void compare()
    {
        watchFile();
        const QMap<QStringList, QStringList> news = m_file->news();
        for (auto it = news.begin(); it != news.end(); ++it) {
            QJsonObject f;
            f.insert(QStringLiteral("file"), m_file->name());
            f.insert(QStringLiteral("group"), it.key().join(QLatin1Char('/')));
            f.insert(QStringLiteral("keys"), QJsonArray::fromStringList(it.value()));
            m_bridge.emitEvent(QStringLiteral("config.changed"), f);
        }
    }

private:
    void watchFile()
    {
        if (!m_watcher.files().contains(m_file->path()) && QFileInfo::exists(m_file->path())) {
            m_watcher.addPath(m_file->path());
        }
    }

    Bridge &m_bridge;
    File::Ptr m_file;
    QFileSystemWatcher m_watcher;
    QTimer m_delay;
};

std::map<QString, std::unique_ptr<Watch>> g_watches; // by path

QString groupName(const QJsonObject &cmd, QString &error)
{
    const QString g = cmd.value(QStringLiteral("group")).toString();
    if (g.isEmpty() || g.startsWith(QLatin1Char('/')) || g.endsWith(QLatin1Char('/'))) {
        error = QStringLiteral("\"group\" is a name such as \"Editor\" or \"Editor/Fonts\"");
    }
    return g;
}

Reply read(Bridge &, const QJsonObject &cmd)
{
    QString error;
    const QString group = groupName(cmd, error);
    const QString key = cmd.value(QStringLiteral("key")).toString();
    if (!error.isEmpty() || key.isEmpty()) {
        return invalid(error.isEmpty() ? QStringLiteral("\"key\" is required") : error);
    }
    const Group g = groupOf(File::open(cmd.value(QStringLiteral("file")).toString()), group);
    const QJsonValue def = cmd.value(QStringLiteral("default"));
    const QString type = cmd.value(QStringLiteral("type")).toString();
    if (type.isEmpty() && def.isUndefined()) {
        return invalid(QStringLiteral("name the \"type\" (string, bool, int, double, stringList, color) or give a \"default\""));
    }
    QJsonObject f;
    const bool exists = g.has(key);
    f.insert(QStringLiteral("exists"), exists);
    f.insert(QStringLiteral("value"), exists || !def.isUndefined() ? toJson(g, key, type, def) : QJsonValue(QJsonValue::Null));
    return Reply::success(f);
}

Reply readGroup(Bridge &, const QJsonObject &cmd)
{
    QString error;
    const QString group = groupName(cmd, error);
    if (!error.isEmpty()) {
        return invalid(error);
    }
    const Group g = groupOf(File::open(cmd.value(QStringLiteral("file")).toString()), group);
    QJsonObject values;
    const QMap<QString, QString> entries = g.entries(); // as stored text: a settings page shows it, a typed read is config.read
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        values.insert(it.key(), it.value());
    }
    QJsonObject f;
    f.insert(QStringLiteral("values"), values);
    f.insert(QStringLiteral("exists"), g.exists());
    return Reply::success(f);
}

struct Entry {
    QString group;
    QString key;
    QVariant value;
};

bool parseEntries(const QJsonArray &list, std::vector<Entry> &out, QString &error)
{
    int n = 0;
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        Entry e;
        e.group = groupName(o, error);
        e.key = o.value(QStringLiteral("key")).toString();
        if (!error.isEmpty() || e.key.isEmpty()) {
            if (error.isEmpty()) {
                error = QStringLiteral("entry %1 has no \"key\"").arg(n);
            }
            return false;
        }
        e.value = fromJson(o.value(QStringLiteral("value")), o.value(QStringLiteral("type")).toString(), error);
        if (!error.isEmpty()) {
            error = QStringLiteral("%1/%2: %3").arg(e.group, e.key, error);
            return false;
        }
        out.push_back(std::move(e));
        ++n;
    }
    return true;
}

Reply writeEntries(const QString &file, const QJsonArray &list)
{
    std::vector<Entry> entries;
    QString error;
    if (!parseEntries(list, entries, error)) {
        return invalid(error);
    }
    File::Ptr config = File::open(file);
    for (const Entry &e : entries) {
        Group g = groupOf(config, e.group);
        writeValue(g, e.key, e.value);
    }
    if (!config->sync()) {
        return Reply::failure(TKDE_E_FAILED, QStringLiteral("could not write %1").arg(config->name()));
    }
    return Reply::success();
}

Reply write(Bridge &, const QJsonObject &cmd)
{
    return writeEntries(cmd.value(QStringLiteral("file")).toString(), QJsonArray{cmd});
}

Reply writeMany(Bridge &, const QJsonObject &cmd)
{
    if (!cmd.value(QStringLiteral("entries")).isArray()) {
        return invalid(QStringLiteral("\"entries\" must be an array of {group, key, value, type?}"));
    }
    return writeEntries(cmd.value(QStringLiteral("file")).toString(), cmd.value(QStringLiteral("entries")).toArray());
}

Reply remove(Bridge &, const QJsonObject &cmd)
{
    QString error;
    const QString group = groupName(cmd, error);
    if (!error.isEmpty()) {
        return invalid(error);
    }
    File::Ptr config = File::open(cmd.value(QStringLiteral("file")).toString());
    Group g = groupOf(config, group);
    const QString key = cmd.value(QStringLiteral("key")).toString();
    if (key.isEmpty()) {
        g.removeAll();
    } else {
        g.remove(key);
    }
    if (!config->sync()) {
        return Reply::failure(TKDE_E_FAILED, QStringLiteral("could not write %1").arg(config->name()));
    }
    return Reply::success();
}

Reply groups(Bridge &, const QJsonObject &cmd)
{
    File::Ptr config = File::open(cmd.value(QStringLiteral("file")).toString());
    QStringList names =
        cmd.contains(QStringLiteral("group")) ? groupOf(config, cmd.value(QStringLiteral("group")).toString()).groups() : config->groups();
    QJsonArray out;
    for (const QString &n : names) {
        out.append(n);
    }
    QJsonObject f;
    f.insert(QStringLiteral("groups"), out);
    f.insert(QStringLiteral("file"), config->name());
    return Reply::success(f);
}

Reply watch(Bridge &b, const QJsonObject &cmd)
{
    const File::Ptr config = File::open(cmd.value(QStringLiteral("file")).toString());
    std::unique_ptr<Watch> &watch = g_watches[config->path()];
    if (!watch) {
        watch = std::make_unique<Watch>(b, config);
    }
    return Reply::success();
}

Reply unwatch(Bridge &, const QJsonObject &cmd)
{
    g_watches.erase(File::open(cmd.value(QStringLiteral("file")).toString())->path());
    return Reply::success();
}

Reply info(Bridge &, const QJsonObject &cmd)
{
    File::Ptr config = File::open(cmd.value(QStringLiteral("file")).toString());
    QJsonObject f;
    f.insert(QStringLiteral("name"), config->name());
    f.insert(QStringLiteral("path"), config->path());
    return Reply::success(f);
}
} // namespace

void registerCommands(Bridge &bridge)
{
    bridge.addNamespace(QStringLiteral("config"));
    auto reg = [&bridge](const char *name, Reply (*fn)(Bridge &, const QJsonObject &)) {
        bridge.registerCommand(QString::fromLatin1(name), [&bridge, fn](const QJsonObject &cmd) { return fn(bridge, cmd); });
    };
    reg("config.read", read);
    reg("config.readGroup", readGroup);
    reg("config.write", write);
    reg("config.writeMany", writeMany);
    reg("config.delete", remove);
    reg("config.groups", groups);
    reg("config.watch", watch);
    reg("config.unwatch", unwatch);
    reg("config.info", info);
}
} // namespace tkde::config
