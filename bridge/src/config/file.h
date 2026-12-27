// Settings files in the format of KConfig (tinoxiderc and others), read and written with Qt only.
// Used on the UI thread.
#ifndef TINOXKDE_CONFIG_FILE_H
#define TINOXKDE_CONFIG_FILE_H

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <vector>

namespace tkde::config
{
class Group;

/// One file. Changes are visible at once and reach the disk with sync(), which merges them into what
/// other programs wrote in the meantime. Lines nobody changed, comments included, stay as they are.
class File : public std::enable_shared_from_this<File>
{
public:
    using Ptr = std::shared_ptr<File>;

    /// "" is the application's own file (tinoxiderc for the application "tinoxide"); an absolute path is
    /// used as it is; any other name lives in the user's config directory. The same file gives the same
    /// object, up to date with the disk.
    static Ptr open(const QString &name = {});

    /// As given to open(), with the application's own file spelled out.
    const QString &name() const { return m_name; }
    const QString &path() const { return m_path; }

    Group group(const QString &name);
    /// Names of the groups at the top.
    QStringList groups() const { return groupsBelow({}); }

    /// False when the file cannot be written; the changes since the last sync() are dropped then.
    bool sync();
    /// Reads the file again when another program changed it. Not while changes wait for sync().
    void refresh();

    /// From now on news() tells what others change.
    void track(bool on);
    /// Reads the file again and gives the keys, by group, that differ from the last call although
    /// nobody changed them through this class.
    QMap<QStringList, QStringList> news();

private:
    friend class Group;
    struct Line {
        QByteArray raw; // comments and everything else that is not an entry are only this
        QString key;
        QByteArray value;
        bool entry = false;
        bool expand = false; // key[$e]: $HOME and other variables count
    };
    struct Section {
        QByteArray header;
        QStringList path;
        bool valid = true;
        std::vector<Line> lines;
    };
    struct Change {
        QStringList group;
        std::optional<QString> key;      // without a key: the whole group goes
        std::optional<QByteArray> value; // without a value: the entry goes
        bool expand = false;
    };
    struct Stamp {
        quint64 inode = 0;
        qint64 size = -1;
        qint64 seconds = 0;
        qint64 nanoseconds = 0;
        bool operator==(const Stamp &) const = default;
    };
    File(QString name, QString path) : m_name(std::move(name)), m_path(std::move(path)) {}

    /// group path -> key -> value
    using Snapshot = QMap<QStringList, QMap<QString, QByteArray>>;
    Snapshot snapshot() const;

    static Stamp stampOf(const QString &path);
    static std::vector<Section> parse(const QByteArray &data);
    bool load();
    QByteArray text() const;
    void change(Change c);
    void apply(const Change &c);
    const Line *find(const QStringList &group, const QString &key) const;
    QStringList groupsBelow(const QStringList &parent) const;

    QString m_name;
    QString m_path;
    std::vector<Section> m_sections;
    std::vector<Change> m_changes;
    Stamp m_stamp;
    std::optional<Snapshot> m_known; // while tracked: the last news() plus our own changes
};

class Group
{
public:
    Group(File::Ptr file, QStringList path) : m_file(std::move(file)), m_path(std::move(path)) {}

    Group group(const QString &name) const { return {m_file, m_path + QStringList(name)}; }
    QStringList groups() const { return m_file->groupsBelow(m_path); }
    bool exists() const;
    bool has(const QString &key) const { return m_file->find(m_path, key); }
    /// The stored text of every key.
    QMap<QString, QString> entries() const;

    // The value, or `fallback` when there is none (or, for numbers and colours, when it is not one).
    QByteArray read(const QString &key, const QByteArray &fallback) const;
    QString read(const QString &key, const QString &fallback) const;
    bool read(const QString &key, bool fallback) const;
    int read(const QString &key, int fallback) const;
    qint64 read(const QString &key, qint64 fallback) const;
    double read(const QString &key, double fallback) const;
    QColor read(const QString &key, const QColor &fallback) const;
    QStringList read(const QString &key, const QStringList &fallback) const;
    QList<int> read(const QString &key, const QList<int> &fallback) const;
    /// A literal would silently become a bool.
    template <class T>
    void read(const QString &key, const T *fallback) const = delete;

    void write(const QString &key, const QByteArray &value);
    void write(const QString &key, const QString &value);
    void write(const QString &key, bool value);
    void write(const QString &key, int value);
    void write(const QString &key, qint64 value);
    void write(const QString &key, double value);
    void write(const QString &key, const QColor &value);
    void write(const QString &key, const QStringList &value);
    void write(const QString &key, const QList<int> &value);
    template <class T>
    void write(const QString &key, const T *value) = delete;
    /// A path below the home directory is stored as $HOME/...
    void writePath(const QString &key, const QString &value);

    void remove(const QString &key);
    /// With everything in it, groups included.
    void removeAll();

private:
    File::Ptr m_file;
    QStringList m_path;
};
} // namespace tkde::config

#endif // TINOXKDE_CONFIG_FILE_H
