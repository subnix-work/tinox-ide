// "Open Recent": an action with a menu of the files opened last.
#ifndef TINOXKDE_ACTION_RECENT_H
#define TINOXKDE_ACTION_RECENT_H

#include "../config/file.h"

#include <QAction>
#include <QList>
#include <QMenu>
#include <QUrl>

#include <memory>

namespace tkde::action
{
class RecentFiles : public QAction
{
    Q_OBJECT
public:
    static constexpr int MaxEntries = 10;

    explicit RecentFiles(QObject *parent);
    ~RecentFiles() override;

    /// Puts a file first. Files in the temporary directory are not remembered.
    void add(const QUrl &url, const QString &name);
    void clear();
    /// Newest first.
    QList<QUrl> urls() const;

    /// The caller syncs the file after write(). Entries File1, Name1, File2, ... with 1 the oldest. Local files that are gone are left out.
    void read(const config::Group &group);
    void write(config::Group group) const;

Q_SIGNALS:
    void selected(const QUrl &url);
    /// The user emptied the list from the menu.
    void cleared();

private:
    struct Entry {
        QUrl url;
        QString name;
    };
    void rebuild();

    std::unique_ptr<QMenu> m_menu;
    QList<Entry> m_entries;
};
} // namespace tkde::action

#endif // TINOXKDE_ACTION_RECENT_H
