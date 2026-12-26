#include "recent.h"

#include <KConfigGroup>
#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace tkde::action
{
RecentFiles::RecentFiles(QObject *parent) : QAction(parent), m_menu(std::make_unique<QMenu>())
{
    setMenu(m_menu.get());
    rebuild();
}

RecentFiles::~RecentFiles()
{
    setMenu(static_cast<QMenu *>(nullptr));
}

void RecentFiles::add(const QUrl &url, const QString &name)
{
    if (url.isLocalFile() && url.toLocalFile().startsWith(QDir::tempPath() + u'/')) {
        return;
    }
    m_entries.removeIf([&url](const Entry &e) { return e.url == url; });
    m_entries.prepend({url, name.isEmpty() ? url.fileName() : name});
    if (m_entries.size() > MaxEntries) {
        m_entries.resize(MaxEntries);
    }
    rebuild();
}

void RecentFiles::clear()
{
    m_entries.clear();
    rebuild();
}

QList<QUrl> RecentFiles::urls() const
{
    QList<QUrl> out;
    for (const Entry &e : m_entries) {
        out << e.url;
    }
    return out;
}

void RecentFiles::read(const KConfigGroup &group)
{
    m_entries.clear();
    for (int i = 1; i <= MaxEntries; ++i) {
        const QString file = group.readPathEntry(u"File%1"_s.arg(i), QString());
        if (file.isEmpty()) {
            continue;
        }
        const QUrl url = QUrl::fromUserInput(file, QString(), QUrl::AssumeLocalFile);
        if (url.isLocalFile() && !QFileInfo::exists(url.toLocalFile())) {
            continue;
        }
        m_entries.removeIf([&url](const Entry &e) { return e.url == url; });
        m_entries.prepend({url, group.readPathEntry(u"Name%1"_s.arg(i), url.fileName())});
    }
    rebuild();
}

void RecentFiles::write(KConfigGroup group) const
{
    group.deleteGroup();
    int i = int(m_entries.size());
    for (const Entry &e : m_entries) {
        group.writePathEntry(u"File%1"_s.arg(i), e.url.isLocalFile() ? e.url.toLocalFile() : e.url.toString());
        group.writePathEntry(u"Name%1"_s.arg(i), e.name);
        --i;
    }
    group.sync();
}

void RecentFiles::rebuild()
{
    m_menu->clear();
    for (const Entry &e : std::as_const(m_entries)) {
        QString text = u"%1 [%2]"_s.arg(e.name, e.url.toDisplayString(QUrl::PreferLocalFile));
        QAction *entry = m_menu->addAction(text.replace(u'&', u"&&"_s));
        // queued: the receiver may add the file again, which deletes this entry
        connect(entry, &QAction::triggered, this, [this, url = e.url] { Q_EMIT selected(url); }, Qt::QueuedConnection);
    }
    if (!m_entries.isEmpty()) {
        m_menu->addSeparator();
        QAction *empty = m_menu->addAction(i18nc("@action the list of recent files", "&Clear List"));
        connect(
            empty, &QAction::triggered, this,
            [this] {
                clear();
                Q_EMIT cleared();
            },
            Qt::QueuedConnection);
    }
    m_menu->setEnabled(!m_entries.isEmpty());
}
} // namespace tkde::action
