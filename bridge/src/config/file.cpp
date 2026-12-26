#include "file.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringDecoder>

#include <algorithm>

#include <sys/stat.h>

using namespace Qt::StringLiterals;

namespace tkde::config
{
namespace
{
enum class Part { Group, Key, Value };

void appendHex(QByteArray &out, char c)
{
    out += "\\x" + QByteArray(1, c).toHex();
}

/// Length of the valid UTF-8 sequence at `i`, 0 when there is none.
qsizetype utf8Length(const QByteArray &s, qsizetype i)
{
    const auto c = uchar(s[i]);
    const qsizetype n = c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
    if (n == 0 || i + n > s.size()) {
        return 0;
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(QByteArrayView(s).sliced(i, n));
    return decoder.hasError() || text.isEmpty() ? 0 : n;
}

QByteArray escaped(const QByteArray &s, Part part)
{
    QByteArray out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == ' ' && (i == 0 || i == s.size() - 1)) {
            out += "\\s"; // blanks at the ends would be trimmed
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\\') {
            out += "\\\\";
        } else if ((c == '=' && part == Part::Key) || ((c == '[' || c == ']') && part != Part::Value) ||
                   (c == '#' && part == Part::Key && i == 0) || (uchar(c) < 32) || c == 127) {
            appendHex(out, c);
        } else if (const qsizetype n = utf8Length(s, i); n > 0) {
            out += s.sliced(i, n);
            i += n - 1;
        } else {
            appendHex(out, c);
        }
    }
    return out;
}

QByteArray unescaped(const QByteArray &s)
{
    QByteArray out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) {
            out += s[i];
            continue;
        }
        const char c = s[++i];
        if (c == 's') {
            out += ' ';
        } else if (c == 't') {
            out += '\t';
        } else if (c == 'n') {
            out += '\n';
        } else if (c == 'r') {
            out += '\r';
        } else if (c == '\\') {
            out += '\\';
        } else if (c == 'x') {
            bool ok = false;
            const int code = i + 2 < s.size() ? s.sliced(i + 1, 2).toInt(&ok, 16) : -1;
            if (ok) {
                out += char(code);
                i += 2;
            } else {
                out += "\\x";
            }
        } else {
            out += '\\'; // "\;" and "\," belong to the value
            out += c;
        }
    }
    return out;
}

/// $NAME and ${NAME} from the environment, $$ is a dollar. Commands, $(...), are not run.
QByteArray expanded(const QByteArray &s)
{
    QByteArray out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s[i] != '$' || i + 1 == s.size()) {
            out += s[i];
            continue;
        }
        if (s[i + 1] == '$') {
            out += '$';
            ++i;
            continue;
        }
        const bool braces = s[i + 1] == '{';
        const qsizetype from = i + (braces ? 2 : 1);
        qsizetype to = from;
        while (to < s.size() && (braces ? s[to] != '}' : (QChar::isLetterOrNumber(uchar(s[to])) && uchar(s[to]) < 128) || s[to] == '_')) {
            ++to;
        }
        if (to == from || (braces && to == s.size())) {
            out += '$';
            continue;
        }
        const QByteArray name = s.sliced(from, to - from);
        out += name == "HOME" ? QFile::encodeName(QDir::homePath()) : qgetenv(name.constData());
        i = braces ? to : to - 1;
    }
    return out;
}

QStringList splitList(const QString &text)
{
    if (text.isEmpty()) {
        return {};
    }
    if (text == u"\\0"_s) {
        return {QString()};
    }
    QStringList out;
    QString item;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == u'\\' && i + 1 < text.size()) {
            item += text[++i];
        } else if (text[i] == u',') {
            out << item;
            item.clear();
        } else {
            item += text[i];
        }
    }
    return out << item;
}

QString joinList(const QStringList &list)
{
    if (list.size() == 1 && list.first().isEmpty()) {
        return u"\\0"_s; // not the empty list
    }
    QStringList out;
    for (QString item : list) {
        out << item.replace(u'\\', u"\\\\"_s).replace(u',', u"\\,"_s);
    }
    return out.join(u',');
}

bool startsWith(const QStringList &path, const QStringList &parent)
{
    return path.size() >= parent.size() && path.first(parent.size()) == parent;
}

QHash<QString, std::weak_ptr<File>> &openFiles()
{
    static QHash<QString, std::weak_ptr<File>> files;
    return files;
}
} // namespace

// ---- File

File::Ptr File::open(const QString &given)
{
    const QString name = given.isEmpty() ? QCoreApplication::applicationName() + u"rc"_s : given;
    const QString path = QDir::cleanPath(
        QDir::isAbsolutePath(name) ? name : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u'/' + name);
    Ptr file = openFiles().value(path).lock();
    if (file) {
        file->refresh();
        return file;
    }
    file = Ptr(new File(name, path));
    file->load();
    openFiles().insert(path, file);
    return file;
}

Group File::group(const QString &name)
{
    return {shared_from_this(), {name}};
}

File::Stamp File::stampOf(const QString &path)
{
    struct stat s;
    if (::stat(QFile::encodeName(path).constData(), &s) != 0) {
        return {};
    }
    return {quint64(s.st_ino), qint64(s.st_size), qint64(s.st_mtim.tv_sec), qint64(s.st_mtim.tv_nsec)};
}

void File::refresh()
{
    if (m_changes.empty() && stampOf(m_path) != m_stamp) {
        load();
    }
}

/// False when there is a file that cannot be read.
bool File::load()
{
    m_stamp = stampOf(m_path); // before reading: a change in between is noticed next time
    m_sections.clear();
    QFile f(m_path);
    if (!f.exists()) {
        return true;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    m_sections = parse(f.readAll());
    return true;
}

std::vector<File::Section> File::parse(const QByteArray &data)
{
    std::vector<Section> out(1); // entries before the first header
    QList<QByteArray> lines = data.split('\n');
    if (lines.last().isEmpty()) {
        lines.removeLast();
    }
    for (const QByteArray &raw : std::as_const(lines)) {
        const QByteArray line = raw.trimmed();
        if (line.startsWith('[')) {
            Section s;
            s.header = raw;
            qsizetype at = 0;
            while (at < line.size() && line[at] == '[') {
                const qsizetype end = line.indexOf(']', at);
                if (end < 0) {
                    break;
                }
                const QByteArray part = line.sliced(at + 1, end - at - 1);
                if (!part.startsWith('$')) { // [$i] is an option, not a name
                    s.path << QString::fromUtf8(unescaped(part));
                }
                at = end + 1;
            }
            s.valid = at == line.size() && !s.path.isEmpty();
            out.push_back(std::move(s));
            continue;
        }
        Line l;
        l.raw = raw;
        const qsizetype equals = line.indexOf('=');
        if (!line.startsWith('#') && equals > 0) {
            QByteArray key = line.first(equals).trimmed();
            QByteArray options;
            for (qsizetype from = key.lastIndexOf("[$"); from > 0 && key.endsWith(']'); from = key.lastIndexOf("[$")) {
                options += key.sliced(from + 2);
                key = key.first(from).trimmed();
            }
            l.entry = !options.contains('d'); // [$d] marks a deleted entry
            l.expand = options.contains('e');
            l.key = QString::fromUtf8(unescaped(key));
            l.value = unescaped(line.sliced(equals + 1).trimmed());
        }
        out.back().lines.push_back(std::move(l));
    }
    return out;
}

QByteArray File::text() const
{
    QByteArray out;
    for (const Section &s : m_sections) {
        if (!s.header.isEmpty()) {
            out += s.header + '\n';
        }
        for (const Line &l : s.lines) {
            out += l.raw + '\n';
        }
    }
    return out;
}

const File::Line *File::find(const QStringList &group, const QString &key) const
{
    const Line *found = nullptr; // the last one counts
    for (const Section &s : m_sections) {
        if (s.valid && s.path == group) {
            for (const Line &l : s.lines) {
                if (l.entry && l.key == key) {
                    found = &l;
                }
            }
        }
    }
    return found;
}

QStringList File::groupsBelow(const QStringList &parent) const
{
    QStringList out;
    for (const Section &s : m_sections) {
        if (s.valid && s.path.size() > parent.size() && startsWith(s.path, parent) && !out.contains(s.path[parent.size()]) &&
            std::any_of(s.lines.begin(), s.lines.end(), [](const Line &l) { return l.entry; })) {
            out << s.path[parent.size()];
        }
    }
    return out;
}

File::Snapshot File::snapshot() const
{
    Snapshot out;
    for (const Section &s : m_sections) {
        for (const Line &l : s.lines) {
            if (s.valid && l.entry) {
                out[s.path].insert(l.key, l.value);
            }
        }
    }
    return out;
}

void File::track(bool on)
{
    m_known = on ? std::optional(snapshot()) : std::nullopt;
}

QMap<QStringList, QStringList> File::news()
{
    QMap<QStringList, QStringList> out;
    if (!m_known) {
        return out;
    }
    refresh();
    const Snapshot now = snapshot();
    const Snapshot before = std::exchange(*m_known, now);
    const auto compare = [&out](const Snapshot &a, const Snapshot &b) {
        for (auto group = a.begin(); group != a.end(); ++group) {
            const QMap<QString, QByteArray> other = b.value(group.key());
            for (auto it = group->begin(); it != group->end(); ++it) {
                if ((!other.contains(it.key()) || other.value(it.key()) != it.value()) && !out[group.key()].contains(it.key())) {
                    out[group.key()] << it.key();
                }
            }
        }
    };
    compare(now, before);
    compare(before, now);
    out.removeIf([](auto it) { return it.value().isEmpty(); });
    return out;
}

void File::change(Change c)
{
    apply(c);
    if (m_known) {
        if (!c.key) {
            m_known->removeIf([&c](auto it) { return startsWith(it.key(), c.group); });
        } else if (c.value) {
            (*m_known)[c.group].insert(*c.key, *c.value);
        } else {
            (*m_known)[c.group].remove(*c.key);
        }
    }
    m_changes.push_back(std::move(c));
}

void File::apply(const Change &c)
{
    if (!c.key) {
        std::erase_if(m_sections, [&c](const Section &s) { return s.valid && !s.path.isEmpty() && startsWith(s.path, c.group); });
        return;
    }
    Line line;
    if (c.value) {
        line = {.raw = escaped(c.key->toUtf8(), Part::Key) + (c.expand ? "[$e]=" : "=") + escaped(*c.value, Part::Value),
                .key = *c.key,
                .value = *c.value,
                .entry = true,
                .expand = c.expand};
        if (const Line *old = find(c.group, *c.key); old && old->value == line.value && old->expand == line.expand) {
            return; // the line stays as somebody wrote it
        }
    }
    bool written = !c.value;
    Section *home = nullptr;
    for (Section &s : m_sections) {
        if (!s.valid || s.path != c.group) {
            continue;
        }
        home = &s;
        std::erase_if(s.lines, [&](Line &l) {
            if (l.key != *c.key) {
                return false;
            }
            if (written) {
                return true;
            }
            l = line;
            written = true;
            return false;
        });
    }
    if (written) {
        return;
    }
    if (!home) {
        if (m_sections.empty()) {
            m_sections.emplace_back();
        }
        std::vector<Line> &before = m_sections.back().lines;
        if ((m_sections.size() > 1 || !before.empty()) && (before.empty() || !before.back().raw.trimmed().isEmpty())) {
            before.emplace_back(); // an empty line between groups
        }
        Section s;
        for (const QString &name : c.group) {
            s.header += '[' + escaped(name.toUtf8(), Part::Group) + ']';
        }
        s.path = c.group;
        m_sections.push_back(std::move(s));
        home = &m_sections.back();
    }
    auto end = home->lines.end();
    while (end != home->lines.begin() && std::prev(end)->raw.trimmed().isEmpty()) {
        --end;
    }
    home->lines.insert(end, line);
}

bool File::sync()
{
    if (m_changes.empty()) {
        return true;
    }
    const std::vector<Change> changes = std::exchange(m_changes, {});
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QLockFile lock(m_path + u".lock"_s); // the lock KConfig takes, too
    lock.setStaleLockTime(20000);
    const bool ok = lock.tryLock(5000) && load() && [&] {
        const QByteArray before = text();
        for (const Change &c : changes) {
            apply(c);
        }
        const QByteArray after = text();
        if (after == before) {
            return true;
        }
        const bool isNew = !QFileInfo::exists(m_path);
        QSaveFile f(m_path);
        if (!f.open(QIODevice::WriteOnly)) {
            return false;
        }
        if (isNew) {
            f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        }
        f.write(after);
        return f.commit();
    }();
    if (ok) {
        m_stamp = stampOf(m_path);
    } else {
        load();
    }
    return ok;
}

// ---- Group

bool Group::exists() const
{
    for (const File::Section &s : m_file->m_sections) {
        if (s.valid && startsWith(s.path, m_path) &&
            std::any_of(s.lines.begin(), s.lines.end(), [](const File::Line &l) { return l.entry; })) {
            return true;
        }
    }
    return false;
}

QMap<QString, QString> Group::entries() const
{
    QMap<QString, QString> out;
    for (const File::Section &s : m_file->m_sections) {
        for (const File::Line &l : s.lines) {
            if (s.valid && s.path == m_path && l.entry) {
                out.insert(l.key, read(l.key, QString()));
            }
        }
    }
    return out;
}

QByteArray Group::read(const QString &key, const QByteArray &fallback) const
{
    const File::Line *l = m_file->find(m_path, key);
    return !l ? fallback : l->expand ? expanded(l->value) : l->value;
}

QString Group::read(const QString &key, const QString &fallback) const
{
    return has(key) ? QString::fromUtf8(read(key, QByteArray())) : fallback;
}

bool Group::read(const QString &key, bool fallback) const
{
    if (!has(key)) {
        return fallback;
    }
    const QByteArray value = read(key, QByteArray()).toLower();
    return value != "false" && value != "no" && value != "off" && value != "0";
}

qint64 Group::read(const QString &key, qint64 fallback) const
{
    bool ok = false;
    const qint64 value = read(key, QByteArray()).toLongLong(&ok);
    return ok ? value : fallback;
}

int Group::read(const QString &key, int fallback) const
{
    bool ok = false;
    const int value = read(key, QByteArray()).toInt(&ok);
    return ok ? value : fallback;
}

double Group::read(const QString &key, double fallback) const
{
    bool ok = false;
    const double value = read(key, QByteArray()).toDouble(&ok);
    return ok ? value : fallback;
}

QColor Group::read(const QString &key, const QColor &fallback) const
{
    const QString text = read(key, QString());
    if (!text.contains(u',')) {
        const QColor named = QColor::fromString(text);
        return named.isValid() ? named : fallback;
    }
    const QList<int> parts = read(key, QList<int>());
    if (parts.size() != 3 && parts.size() != 4) {
        return fallback;
    }
    const QColor color(parts[0], parts[1], parts[2], parts.value(3, 255));
    return color.isValid() ? color : fallback;
}

QStringList Group::read(const QString &key, const QStringList &fallback) const
{
    return has(key) ? splitList(read(key, QString())) : fallback;
}

QList<int> Group::read(const QString &key, const QList<int> &fallback) const
{
    if (!has(key)) {
        return fallback;
    }
    QList<int> out;
    for (const QString &part : read(key, QStringList())) {
        bool ok = false;
        out << part.toInt(&ok);
        if (!ok) {
            return fallback;
        }
    }
    return out;
}

void Group::write(const QString &key, const QByteArray &value)
{
    m_file->change({.group = m_path, .key = key, .value = value.isNull() ? QByteArray("") : value});
}

void Group::write(const QString &key, const QString &value)
{
    write(key, value.toUtf8());
}

void Group::write(const QString &key, bool value)
{
    write(key, QByteArray(value ? "true" : "false"));
}

void Group::write(const QString &key, int value)
{
    write(key, QByteArray::number(value));
}

void Group::write(const QString &key, qint64 value)
{
    write(key, QByteArray::number(value));
}

void Group::write(const QString &key, double value)
{
    write(key, QByteArray::number(value, 'g', QLocale::FloatingPointShortest));
}

void Group::write(const QString &key, const QColor &value)
{
    QList<int> parts{value.red(), value.green(), value.blue()};
    if (value.alpha() != 255) {
        parts << value.alpha();
    }
    write(key, value.isValid() ? parts : QList<int>());
}

void Group::write(const QString &key, const QStringList &value)
{
    write(key, joinList(value));
}

void Group::write(const QString &key, const QList<int> &value)
{
    QStringList parts;
    for (const int v : value) {
        parts << QString::number(v);
    }
    write(key, parts);
}

void Group::writePath(const QString &key, const QString &value)
{
    const QString home = QDir::homePath();
    const bool below = home.size() > 1 && (value == home || value.startsWith(home + u'/'));
    QString text = below ? value.sliced(home.size()) : value;
    text.replace(u'$', u"$$"_s);
    m_file->change({.group = m_path, .key = key, .value = ((below ? u"$HOME"_s : QString()) + text).toUtf8(), .expand = true});
}

void Group::remove(const QString &key)
{
    m_file->change({.group = m_path, .key = key, .value = {}});
}

void Group::removeAll()
{
    m_file->change({.group = m_path, .key = {}, .value = {}});
}
} // namespace tkde::config
