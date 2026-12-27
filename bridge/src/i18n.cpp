#include "i18n.h"

#include "bridge.h"
#include "tinoxkde.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QStandardPaths>
#include <QTranslator>

#include <libintl.h>

using namespace Qt::StringLiterals;

namespace tkde
{
namespace translation
{
namespace
{
constexpr char kDomain[] = "tinox-ide";

/// The directory with the catalogs: the first `locale` below the data directories that has one.
QString catalogs()
{
    const QStringList dirs = QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, u"locale"_s, QStandardPaths::LocateDirectory);
    for (const QString &dir : dirs) {
        const QStringList languages = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &language : languages) {
            if (QFile::exists(dir + u'/' + language + u"/LC_MESSAGES/"_s + QLatin1StringView(kDomain) + u".mo"_s)) {
                return dir;
            }
        }
    }
    return {};
}

/// The texts of Qt itself: the buttons of its dialogs, the names of keys.
void loadQt(QCoreApplication *app)
{
    const QString dir = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
    for (const QString &language : QLocale::system().uiLanguages()) {
        const QString name = QString(language).replace(u'-', u'_');
        if (name == u"en" || name.startsWith(u"en_") || name == u"C") {
            return; // Qt is written in English; a language further down the list must not win
        }
        auto *qt = new QTranslator(app);
        if (qt->load(u"qtbase_"_s + name, dir)) {
            app->installTranslator(qt);
            return;
        }
        delete qt;
    }
}

/// {text, context?, plural?, n?, args?} gives {text}: `%1`.. are replaced by the arguments; with a plural form
/// `%1` is the count `n` and the arguments start at `%2`.
Reply translate(const QJsonObject &cmd)
{
    const QJsonValue text = cmd.value(u"text"_s);
    if (!text.isString() || text.toString().isEmpty()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"i18n.translate needs a non-empty \"text\""_s);
    }
    const QByteArray singular = text.toString().toUtf8();
    const QByteArray context = cmd.value(u"context"_s).toString().toUtf8();
    const QByteArray plural = cmd.value(u"plural"_s).toString().toUtf8();
    const QJsonValue count = cmd.value(u"n"_s);
    if (!plural.isEmpty() && !count.isDouble()) {
        return Reply::failure(TKDE_E_INVALID_ARG, u"a plural form needs the count \"n\""_s);
    }
    QStringList args;
    if (!plural.isEmpty()) {
        args << argument(count.toInteger());
    }
    for (const QJsonValue &arg : cmd.value(u"args"_s).toArray()) {
        args << arg.toString();
    }
    const QString found = lookup(context.isEmpty() ? nullptr : context.constData(), singular.constData(),
                                 plural.isEmpty() ? nullptr : plural.constData(), count.toInteger());
    return Reply::success({{u"text"_s, fill(found, args)}});
}
} // namespace

void setup(QCoreApplication *app)
{
    // Qt has called setlocale(LC_ALL, "") for the application object; gettext reads LANGUAGE itself
    if (const QString dir = catalogs(); !dir.isEmpty()) {
        ::bindtextdomain(kDomain, QFile::encodeName(dir).constData());
    }
    ::bind_textdomain_codeset(kDomain, "UTF-8");
    loadQt(app);
}

QString lookup(const char *context, const char *text, const char *plural, qint64 count)
{
    // a message in a context is stored as "context\004text"
    const QByteArray joined = context ? QByteArray(context) + '\004' + text : QByteArray();
    const char *key = context ? joined.constData() : text;
    const char *found = plural ? ::dngettext(kDomain, key, plural, static_cast<unsigned long>(qAbs(count))) : ::dgettext(kDomain, key);
    return QString::fromUtf8(found == key ? text : found);
}

QString fill(const QString &text, const QStringList &args)
{
    if (args.isEmpty()) {
        return text;
    }
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == u'%') {
            qsizetype end = i + 1;
            while (end < text.size() && end < i + 3 && text[end] >= u'0' && text[end] <= u'9') {
                ++end;
            }
            const int number = QStringView(text).sliced(i + 1, end - i - 1).toInt();
            if (number >= 1 && number <= args.size()) {
                out += args[number - 1];
                i = end - 1;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

void registerCommands(Bridge &bridge)
{
    bridge.addNamespace(u"i18n"_s);
    bridge.registerCommand(u"i18n.translate"_s, [](const QJsonObject &cmd) { return translate(cmd); });
}
} // namespace translation

QString tr(const QString &text)
{
    // the empty text is the header of a catalog
    return text.isEmpty() ? text : translation::lookup(nullptr, text.toUtf8().constData());
}
} // namespace tkde
