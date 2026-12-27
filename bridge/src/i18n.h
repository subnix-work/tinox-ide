// The translations of the IDE: gettext catalogs, domain "tinox-ide", read by the C library.
//
// Tinox hands English literals to the bridge (`tr`), the bridge writes its own with `i18n*`; both are found by
// scripts/i18n-extract.py (docs/i18n.md).
#ifndef TINOXKDE_I18N_H
#define TINOXKDE_I18N_H

#include <QLocale>
#include <QString>
#include <QStringList>

#include <concepts>

class QCoreApplication;

namespace tkde
{
class Bridge;

namespace translation
{
/// Finds the catalogs and loads Qt's own translations. Once, after the application object exists.
void setup(QCoreApplication *app);

/// The translation, or the English text when there is none. `context` and `plural` may be null; with a
/// plural, `count` chooses the form.
QString lookup(const char *context, const char *text, const char *plural = nullptr, qint64 count = 0);

/// `text` with `%1`, `%2` … replaced by the arguments. What an argument contains is never replaced again; a
/// placeholder without an argument stays.
QString fill(const QString &text, const QStringList &args);

/// `i18n.translate`, for the messages Tinox assembles at run time.
void registerCommands(Bridge &bridge);

inline QString argument(const QString &value)
{
    return value;
}
QString argument(std::integral auto value)
{
    return QLocale().toString(qlonglong(value));
}
} // namespace translation

/// The translation of a static UI string; the text itself when there is none (also for data that
/// merely passes through, such as a file name, which no catalog contains).
QString tr(const QString &text);

template <class... Args>
QString i18n(const char *text, const Args &...args)
{
    return translation::fill(translation::lookup(nullptr, text), {translation::argument(args)...});
}
template <class... Args>
QString i18nc(const char *context, const char *text, const Args &...args)
{
    return translation::fill(translation::lookup(context, text), {translation::argument(args)...});
}
/// `%1` is the count.
template <class... Args>
QString i18np(const char *singular, const char *plural, std::integral auto count, const Args &...args)
{
    return translation::fill(translation::lookup(nullptr, singular, plural, count),
                             {translation::argument(count), translation::argument(args)...});
}
} // namespace tkde

#endif // TINOXKDE_I18N_H
