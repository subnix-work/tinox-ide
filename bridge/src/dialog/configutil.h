// Helpers shared by the config commands and the settings dialog.
#ifndef TINOXKDE_CONFIGUTIL_H
#define TINOXKDE_CONFIGUTIL_H

#include "../config/file.h"

#include <QJsonValue>
#include <QString>
#include <QVariant>

namespace tkde::config
{
/// "Editor/Fonts" is the group Fonts inside the group Editor.
Group groupOf(const File::Ptr &config, const QString &path);
/// Stores a value fromJson() returned.
void writeValue(Group &g, const QString &key, const QVariant &value);
/// `type` is string, bool, int, double, stringList or color; "" takes it from the JSON value.
QVariant fromJson(const QJsonValue &v, const QString &type, QString &error);
QJsonValue toJson(const Group &g, const QString &key, const QString &type, const QJsonValue &def);
} // namespace tkde::config

#endif // TINOXKDE_CONFIGUTIL_H
