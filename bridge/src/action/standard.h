// The standard actions ("file_open", "options_configure", ...): the names, texts, icons and shortcuts
// that KDE's KStandardAction uses, so menus look and work as users of other programs expect.
#ifndef TINOXKDE_ACTION_STANDARD_H
#define TINOXKDE_ACTION_STANDARD_H

#include <QAction>
#include <QString>

#include <vector>

namespace tkde::action
{
struct StandardAction {
    QString name;
    QString text;
    QString toolTip;
    QString icon = {};
    QString shortcuts = {}; // portable text, "; " between alternatives
    bool checkable = false;
    QAction::MenuRole role = QAction::NoRole;
};

const std::vector<StandardAction> &standardActions();
/// The standard action with this name, or null.
const StandardAction *standardAction(const QString &name);
/// A new action with the text, icon and tool tip; the shortcuts are the caller's (they can be changed by the user).
QAction *createStandardAction(const StandardAction &from, QObject *parent);
} // namespace tkde::action

#endif // TINOXKDE_ACTION_STANDARD_H
