#include "file.h"

#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>
#include <QtEndian>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace tdxtext
{
namespace
{
constexpr qint64 largest = qint64(1) << 30;
const QByteArray bom8 = QByteArrayLiteral("\xEF\xBB\xBF");
const QByteArray bom16le = QByteArrayLiteral("\xFF\xFE");
const QByteArray bom16be = QByteArrayLiteral("\xFE\xFF");

QString explain(int error) { return QString::fromLocal8Bit(std::strerror(error)); }

QString code(int error)
{
    switch (error) {
    case ENOENT: return QStringLiteral("missing");
    case EACCES: case EPERM: case EROFS: return QStringLiteral("denied");
    case EISDIR: return QStringLiteral("folder");
    case ENOSPC: case EDQUOT: return QStringLiteral("space");
    default: return QStringLiteral("failed");
    }
}

QString stampOf(const struct stat &info)
{
    return QStringLiteral("%1.%2:%3:%4").arg(info.st_mtim.tv_sec).arg(info.st_mtim.tv_nsec).arg(info.st_size).arg(info.st_ino);
}

QString detect(const QByteArray &data)
{
    if (data.startsWith(bom8)) {
        return QStringLiteral("utf-8-bom");
    }
    const bool even = data.size() % 2 == 0;
    if (even && data.startsWith(bom16le)) {
        return QStringLiteral("utf-16le-bom");
    }
    if (even && data.startsWith(bom16be)) {
        return QStringLiteral("utf-16be-bom");
    }
    if (data.contains('\0')) {
        // Western text in UTF-16 has a zero in nearly every pair, always on the same side.
        const qsizetype sample = qMin<qsizetype>(data.size(), 65536);
        qsizetype zeros[2] = {0, 0};
        for (qsizetype i = 0; i < sample; ++i) {
            zeros[i % 2] += data.at(i) == '\0';
        }
        if (even && zeros[1] * 5 > sample && zeros[0] == 0) {
            return QStringLiteral("utf-16le");
        }
        if (even && zeros[0] * 5 > sample && zeros[1] == 0) {
            return QStringLiteral("utf-16be");
        }
        return {}; // not text
    }
    return data.isValidUtf8() ? QStringLiteral("utf-8") : QStringLiteral("iso-8859-1");
}

QString decode(const QByteArray &data, const QString &encoding)
{
    if (encoding.startsWith(QLatin1String("utf-16"))) {
        const qsizetype skip = encoding.endsWith(QLatin1String("-bom")) ? 2 : 0;
        QString out((data.size() - skip) / 2, Qt::Uninitialized);
        // Unit by unit: a decoder would replace what is not valid.
        if (encoding.startsWith(QLatin1String("utf-16le"))) {
            qFromLittleEndian<char16_t>(data.constData() + skip, out.size(), out.data());
        } else {
            qFromBigEndian<char16_t>(data.constData() + skip, out.size(), out.data());
        }
        return out;
    }
    if (encoding == QLatin1String("iso-8859-1")) {
        return QString::fromLatin1(data);
    }
    // With this flag a byte order mark inside the text stays a character.
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInitialBom);
    return decoder.decode(QByteArrayView(data).sliced(encoding == QLatin1String("utf-8-bom") ? 3 : 0));
}

QJsonObject indentation(const QList<QString> &lines)
{
    int tabs = 0;
    int steps[9] = {};
    qsizetype before = 0;
    for (qsizetype i = 0; i < qMin<qsizetype>(lines.size(), 5000); ++i) {
        const QString &line = lines.at(i);
        qsizetype spaces = 0;
        while (spaces < line.size() && line.at(spaces) == QLatin1Char(' ')) {
            ++spaces;
        }
        if (spaces == line.size()) {
            continue;
        }
        if (line.at(0) == QLatin1Char('\t')) {
            ++tabs;
            continue;
        }
        if (spaces > before && spaces - before <= 8) {
            ++steps[spaces - before];
        }
        before = spaces;
    }
    return {{QStringLiteral("tabs"), tabs}, {QStringLiteral("two"), steps[2]}, {QStringLiteral("four"), steps[4]}, {QStringLiteral("eight"), steps[8]}};
}

/// A temporary file that disappears unless it is put into place.
class Temporary
{
public:
    explicit Temporary(const QByteArray &target) : m_name(target + ".XXXXXX") { fd = ::mkostemp(m_name.data(), O_CLOEXEC); }
    ~Temporary()
    {
        if (fd >= 0) {
            ::close(fd);
            if (!m_placed) {
                ::unlink(m_name.constData());
            }
        }
    }
    Temporary(const Temporary &) = delete;
    Temporary &operator=(const Temporary &) = delete;
    bool write(const QByteArray &data)
    {
        for (qsizetype done = 0; done < data.size();) {
            const ssize_t count = ::write(fd, data.constData() + done, size_t(data.size() - done));
            if (count < 0 && errno != EINTR) {
                return false;
            }
            done += qMax<ssize_t>(count, 0);
        }
        return true;
    }
    bool place(const QByteArray &target)
    {
        m_placed = ::rename(m_name.constData(), target.constData()) == 0;
        return m_placed;
    }
    int fd = -1;

private:
    QByteArray m_name;
    bool m_placed = false;
};

// Extended attributes include access control lists; what cannot be copied is not worth refusing to save.
void copyAttributes(const QByteArray &from, int to)
{
    QByteArray names(65536, Qt::Uninitialized);
    const ssize_t size = ::listxattr(from.constData(), names.data(), size_t(names.size()));
    names.truncate(qMax<ssize_t>(size, 0));
    for (const QByteArray &name : names.split('\0')) {
        QByteArray value(65536, Qt::Uninitialized);
        const ssize_t length = name.isEmpty() ? -1 : ::getxattr(from.constData(), name.constData(), value.data(), size_t(value.size()));
        if (length >= 0) {
            (void)!::fsetxattr(to, name.constData(), value.constData(), size_t(length), 0);
        }
    }
}
} // namespace

QString stampOf(const QString &path)
{
    struct stat info {};
    return ::stat(QFile::encodeName(path).constData(), &info) == 0 ? stampOf(info) : QString();
}

bool encode(QStringView text, const QString &encoding, QByteArray &out)
{
    if (encoding.startsWith(QLatin1String("utf-16"))) {
        const qsizetype start = out.size();
        out.resize(start + text.size() * 2);
        if (encoding.startsWith(QLatin1String("utf-16le"))) {
            qToLittleEndian<char16_t>(text.utf16(), text.size(), out.data() + start);
        } else {
            qToBigEndian<char16_t>(text.utf16(), text.size(), out.data() + start);
        }
        return true;
    }
    if (encoding == QLatin1String("iso-8859-1")) {
        for (const QChar c : text) {
            if (c.unicode() > 0xff) {
                return false;
            }
        }
        out += text.toLatin1();
        return true;
    }
    if (!text.isValidUtf16()) {
        return false;
    }
    out += text.toUtf8();
    return true;
}

Loaded load(const QString &path, const Format *known)
{
    Loaded out;
    const auto fail = [&out](const QString &error, const QString &message) {
        out.error = error;
        out.message = message;
        return out;
    };
    // Not blocking: a pipe has no writer to wait for.
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        return fail(code(errno), explain(errno));
    }
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return fail(QStringLiteral("failed"), file.errorString());
    }
    struct stat info {};
    if (::fstat(fd, &info) != 0) {
        return fail(code(errno), explain(errno));
    }
    if (S_ISDIR(info.st_mode)) {
        return fail(QStringLiteral("folder"), explain(EISDIR));
    }
    if (!S_ISREG(info.st_mode)) {
        return fail(QStringLiteral("binary"), {});
    }
    if (info.st_size > largest) {
        return fail(QStringLiteral("large"), {});
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return fail(QStringLiteral("failed"), file.errorString());
    }
    out.stamp = stampOf(info);
    out.realPath = QFileInfo(path).canonicalFilePath();
    if (known) {
        out.format = *known;
    } else {
        out.format.encoding = detect(data);
        if (out.format.encoding.isEmpty()) {
            return fail(QStringLiteral("binary"), {});
        }
    }
    const QString text = decode(data, out.format.encoding);
    const bool open = !known || known->lineEnd.isEmpty();
    // Old Macs ended lines with a carriage return alone.
    const bool mac = known && !open ? known->lineEnd == QLatin1String("cr") : text.contains(QLatin1Char('\r')) && !text.contains(QLatin1Char('\n'));
    const QChar lineEnd = QLatin1Char(mac ? '\r' : '\n');
    if (open) {
        out.format.lineEnd = mac ? QStringLiteral("cr") : QStringLiteral("lf");
    }
    QList<QString> lines;
    lines.reserve(text.count(lineEnd) + 1);
    qsizetype returns = 0;
    for (qsizetype start = 0;;) {
        const qsizetype next = text.indexOf(lineEnd, start);
        lines.append(text.mid(start, next < 0 ? -1 : next - start));
        if (next < 0) {
            break;
        }
        returns += lines.last().endsWith(QLatin1Char('\r'));
        start = next + 1;
    }
    if (open && returns > 0) {
        const bool all = returns == lines.size() - 1;
        out.format.lineEnd = all ? QStringLiteral("crlf") : QStringLiteral("mixed");
        for (qsizetype i = 0; all && i < lines.size() - 1; ++i) {
            lines[i].chop(1);
        }
    }
    out.indentation = indentation(lines);
    out.text = Buffer(std::move(lines));
    return out;
}

Saved save(const Buffer &text, const QString &path, const Format &format, const QString &stamp, bool secret)
{
    Saved out;
    const auto fail = [&out](const QString &error, const QString &message) {
        out.error = error;
        out.message = message;
        return out;
    };
    const QFileInfo target(path);
    // Follow symbolic links, also one whose target does not exist yet.
    QString real = target.canonicalFilePath();
    if (real.isEmpty()) {
        real = target.isSymLink() ? target.symLinkTarget() : target.absoluteFilePath();
    }
    const QByteArray name = QFile::encodeName(real);
    struct stat old {};
    const bool exists = ::stat(name.constData(), &old) == 0;
    if (exists && !S_ISREG(old.st_mode)) {
        return fail(QStringLiteral("failed"), explain(S_ISDIR(old.st_mode) ? EISDIR : EINVAL));
    }
    if (exists && !stamp.isEmpty() && stampOf(old) != stamp) {
        out.stamp = stampOf(old);
        return fail(QStringLiteral("changed"), {});
    }
    if (exists && ::access(name.constData(), W_OK) != 0) {
        return fail(code(errno), explain(errno)); // a rename would replace a read-only file, too
    }
    Temporary file(name);
    if (file.fd < 0) {
        return fail(code(errno), explain(errno));
    }
    if (exists) {
        if (old.st_uid != ::geteuid() && ::fchown(file.fd, old.st_uid, old.st_gid) != 0) {
            return fail(QStringLiteral("owner"), {});
        }
        if (old.st_uid == ::geteuid()) {
            (void)!::fchown(file.fd, uid_t(-1), old.st_gid);
        }
        copyAttributes(name, file.fd);
    }
    // It can only be read by setting it, so once is enough.
    static const mode_t mask = [] {
        const mode_t now = ::umask(077);
        ::umask(now);
        return now;
    }();
    if (::fchmod(file.fd, exists ? old.st_mode & 07777 : secret ? 0600 : 0666 & ~mask) != 0) {
        return fail(code(errno), explain(errno));
    }
    QByteArray data;
    if (format.encoding.endsWith(QLatin1String("-bom"))) {
        data = format.encoding.startsWith(QLatin1String("utf-8")) ? bom8 : format.encoding.startsWith(QLatin1String("utf-16le")) ? bom16le : bom16be;
    }
    const QString lineEnd = format.lineEnd == QLatin1String("crlf") ? QStringLiteral("\r\n") : format.lineEnd == QLatin1String("cr") ? QStringLiteral("\r") : QStringLiteral("\n");
    for (qsizetype i = 0; i < text.lineCount(); ++i) {
        if ((i > 0 && !encode(lineEnd, format.encoding, data)) || !encode(text.line(i), format.encoding, data)) {
            return fail(QStringLiteral("encoding"), QString::number(i + 1));
        }
        if (data.size() > 1 << 20) {
            if (!file.write(data)) {
                return fail(code(errno), explain(errno));
            }
            data.clear();
        }
    }
    struct stat info {};
    if (!file.write(data) || ::fsync(file.fd) != 0 || ::fstat(file.fd, &info) != 0 || !file.place(name)) {
        return fail(code(errno), explain(errno));
    }
    const int folder = ::open(QFile::encodeName(QFileInfo(real).absolutePath()).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (folder >= 0) {
        ::fsync(folder);
        ::close(folder);
    }
    out.realPath = real;
    out.stamp = stampOf(info);
    return out;
}
} // namespace tdxtext
