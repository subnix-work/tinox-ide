#include "action.h"

#include "../bridge.h"
#include "../config/file.h"
#include "../i18n.h"
#include "recent.h"
#include "shortcuts.h"
#include "standard.h"
#include "tinoxkde.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QFile>
#include <QIcon>
#include <QJsonArray>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QToolBar>
#include <QToolButton>
#include <QXmlStreamReader>

#include <map>
#include <memory>
#include <set>

namespace tkde::action
{
namespace
{
QString qs(const char *s)
{
    return QString::fromLatin1(s);
}

const char DefaultShortcuts[] = "defaultShortcuts";

QList<QKeySequence> defaultShortcuts(const QAction *a)
{
    return a->property(DefaultShortcuts).value<QList<QKeySequence>>();
}

/// The actions of the application, in the order they were defined. The id is the object name.
class Actions : public QObject
{
    Q_OBJECT
public:
    explicit Actions(Bridge &bridge) : QObject(qApp), m_bridge(bridge) {}

    const QList<QAction *> &all() const { return m_all; }

    QAction *find(const QString &id) const { return m_byId.value(id); }

    void add(const QString &id, QAction *a)
    {
        a->setObjectName(id);
        m_all << a;
        m_byId.insert(id, a);
        adopt(id, a);
    }

    void remove(QAction *a)
    {
        m_all.removeOne(a);
        m_byId.remove(a->objectName());
        delete a;
    }

    /// Wires the signals every action needs; called once per new action.
    void adopt(const QString &id, QAction *a)
    {
        connect(a, &QAction::triggered, this, [this, id](bool checked) {
            QJsonObject f;
            f.insert(QStringLiteral("id"), id);
            f.insert(QStringLiteral("checked"), checked);
            m_bridge.emitEvent(QStringLiteral("action.triggered"), f);
        });
    }

    config::Group configGroup() const { return config::File::open(m_file)->group(m_group); }

    /// Recent files live next to the shortcuts, in the group RecentFiles of the same file.
    config::Group recentGroup() const { return config::File::open(m_file)->group(QStringLiteral("RecentFiles")); }

    void saveRecent(const RecentFiles *recent) const
    {
        const config::File::Ptr file = config::File::open(m_file);
        recent->write(file->group(QStringLiteral("RecentFiles")));
        file->sync();
    }

    void configure(const QString &file, const QString &group)
    {
        m_file = file;
        m_group = group;
        readShortcuts();
    }

    /// What the user chose, else the default. An entry is `name=Ctrl+R; F5` or `name=none`.
    void readShortcuts()
    {
        const config::Group g = configGroup();
        for (QAction *a : std::as_const(m_all)) {
            const QString entry = g.read(a->objectName(), QString());
            if (entry.isEmpty()) {
                a->setShortcuts(defaultShortcuts(a));
            } else if (entry == QLatin1String("none")) {
                a->setShortcuts(QList<QKeySequence>());
            } else {
                a->setShortcuts(QKeySequence::listFromString(entry, QKeySequence::PortableText));
            }
        }
    }

    /// Only what differs from the default is stored, so a new default reaches users who never changed it.
    void saveShortcuts(const QList<QAction *> &changed)
    {
        const config::File::Ptr file = config::File::open(m_file);
        config::Group g = file->group(m_group);
        for (QAction *a : changed) {
            const QList<QKeySequence> now = a->shortcuts();
            if (now == defaultShortcuts(a)) {
                g.remove(a->objectName());
            } else {
                g.write(a->objectName(),
                        now.isEmpty() ? QStringLiteral("none") : QKeySequence::listToString(now, QKeySequence::PortableText));
            }
        }
        file->sync();
    }

    std::map<QString, QActionGroup *> groups;
    std::map<QToolBar *, QList<QPointer<QAction>>> barItems; // what action.setToolBar put into each bar
    Bridge &bridge() { return m_bridge; }

private:
    Bridge &m_bridge;
    QList<QAction *> m_all;
    QHash<QString, QAction *> m_byId;
    QString m_file;
    QString m_group = QStringLiteral("Shortcuts");
};

Actions *g_actions = nullptr;

Reply invalid(const QString &message)
{
    return Reply::failure(TKDE_E_INVALID_ARG, message);
}

QKeySequence sequenceOf(const QString &text, QString &error)
{
    const QKeySequence s = QKeySequence::fromString(text, QKeySequence::PortableText);
    bool unknownKey = false;
    for (int i = 0; i < s.count(); ++i) {
        unknownKey = unknownKey || s[i].key() == Qt::Key_unknown;
    }
    if ((s.isEmpty() || unknownKey) && !text.isEmpty()) {
        error = QStringLiteral("'%1' is not a key sequence (examples: Ctrl+O, Ctrl+K, Ctrl+P, F5, Ctrl+Shift+F)").arg(text);
    }
    return s;
}

QList<QKeySequence> sequencesOf(const QJsonValue &v, QString &error)
{
    QList<QKeySequence> list;
    const QJsonArray a = v.isArray() ? v.toArray() : QJsonArray{v};
    for (const QJsonValue &s : a) {
        if (!s.isString()) {
            error = QStringLiteral("shortcuts are strings like \"Ctrl+O\"");
            return {};
        }
        const QKeySequence seq = sequenceOf(s.toString(), error);
        if (!error.isEmpty()) {
            return {};
        }
        if (!seq.isEmpty()) {
            list << seq;
        }
    }
    return list;
}

/// Another action that already uses one of the sequences, or null.
QAction *conflictWith(QAction *self, const QList<QKeySequence> &sequences)
{
    for (QAction *other : g_actions->all()) {
        if (other == self) {
            continue;
        }
        for (const QKeySequence &mine : sequences) {
            for (const QKeySequence &theirs : other->shortcuts()) {
                if (mine == theirs) {
                    return other;
                }
            }
        }
    }
    return nullptr;
}

QJsonArray shortcutList(QAction *a)
{
    QJsonArray l;
    for (const QKeySequence &s : a->shortcuts()) {
        l.append(s.toString(QKeySequence::PortableText));
    }
    return l;
}

QJsonObject describe(QAction *a)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), a->objectName());
    o.insert(QStringLiteral("text"), a->text());
    o.insert(QStringLiteral("label"), withoutMnemonic(a->text()));
    o.insert(QStringLiteral("icon"), a->icon().name());
    o.insert(QStringLiteral("shortcut"), a->shortcut().toString(QKeySequence::PortableText));
    o.insert(QStringLiteral("shortcuts"), shortcutList(a));
    QStringList defaults;
    for (const QKeySequence &s : defaultShortcuts(a)) {
        defaults << s.toString(QKeySequence::PortableText);
    }
    o.insert(QStringLiteral("defaultShortcut"), defaults.join(QLatin1String(", ")));
    o.insert(QStringLiteral("enabled"), a->isEnabled());
    o.insert(QStringLiteral("visible"), a->isVisible());
    o.insert(QStringLiteral("checkable"), a->isCheckable());
    o.insert(QStringLiteral("checked"), a->isChecked());
    o.insert(QStringLiteral("toolTip"), a->toolTip());
    o.insert(QStringLiteral("group"), a->actionGroup() ? a->actionGroup()->objectName() : QString());
    o.insert(QStringLiteral("standard"), standardAction(a->objectName()) != nullptr);
    return o;
}

// ---- define / set

struct Descriptor {
    QString id;
    bool standard = false;
    QJsonObject fields;
};

bool parseDescriptors(const QJsonValue &v, std::vector<Descriptor> &out, QString &error)
{
    static const std::set<QString> known{qs("id"),        qs("standard"),  qs("text"),     qs("icon"),    qs("shortcut"),
                                         qs("shortcuts"), qs("checkable"), qs("checked"),  qs("enabled"), qs("visible"),
                                         qs("group"),     qs("toolTip"),   qs("statusTip")};
    if (!v.isArray()) {
        error = QStringLiteral("\"actions\" must be an array of descriptors");
        return false;
    }
    std::set<QString> seen;
    int n = 0;
    for (const QJsonValue &item : v.toArray()) {
        const QJsonObject o = item.toObject();
        Descriptor d;
        d.id = o.value(QStringLiteral("id")).toString();
        if (d.id.isEmpty()) {
            error = QStringLiteral("action %1 has no string \"id\"").arg(n);
            return false;
        }
        if (!seen.insert(d.id).second) {
            error = QStringLiteral("action id '%1' appears twice").arg(d.id);
            return false;
        }
        d.standard = o.value(QStringLiteral("standard")).toBool();
        if (d.standard && !standardAction(d.id)) {
            error =
                QStringLiteral("'%1' is not a standard action name (file_open, file_save, file_quit, options_configure, edit_find, ...)")
                    .arg(d.id);
            return false;
        }
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (known.count(it.key()) == 0) {
                error = QStringLiteral("action '%1': unknown field '%2'").arg(d.id, it.key());
                return false;
            }
        }
        for (const char *name : {"text", "icon", "group", "toolTip", "statusTip", "shortcut"}) {
            if (o.contains(qs(name)) && !o.value(qs(name)).isString()) {
                error = QStringLiteral("action '%1': \"%2\" must be a string").arg(d.id, qs(name));
                return false;
            }
        }
        for (const char *name : {"checkable", "checked", "enabled", "visible", "standard"}) {
            if (o.contains(qs(name)) && !o.value(qs(name)).isBool()) {
                error = QStringLiteral("action '%1': \"%2\" must be a boolean").arg(d.id, qs(name));
                return false;
            }
        }
        QString shortcutError;
        if (o.contains(QStringLiteral("shortcut"))) {
            sequenceOf(o.value(QStringLiteral("shortcut")).toString(), shortcutError);
        }
        if (o.contains(QStringLiteral("shortcuts"))) {
            sequencesOf(o.value(QStringLiteral("shortcuts")), shortcutError);
        }
        if (!shortcutError.isEmpty()) {
            error = QStringLiteral("action '%1': %2").arg(d.id, shortcutError);
            return false;
        }
        d.fields = o;
        out.push_back(std::move(d));
        ++n;
    }
    return true;
}

void applyFields(QAction *a, const QJsonObject &o)
{
    if (o.contains(QStringLiteral("text"))) {
        a->setText(tr(o.value(QStringLiteral("text")).toString()));
    }
    if (o.contains(QStringLiteral("icon"))) {
        const QString icon = o.value(QStringLiteral("icon")).toString();
        a->setIcon(icon.isEmpty() ? QIcon() : QIcon::fromTheme(icon));
    }
    if (o.contains(QStringLiteral("toolTip"))) {
        a->setToolTip(tr(o.value(QStringLiteral("toolTip")).toString()));
    }
    if (o.contains(QStringLiteral("statusTip"))) {
        a->setStatusTip(tr(o.value(QStringLiteral("statusTip")).toString()));
    }
    if (o.contains(QStringLiteral("checkable"))) {
        a->setCheckable(o.value(QStringLiteral("checkable")).toBool());
    }
    if (o.contains(QStringLiteral("checked"))) {
        QSignalBlocker blocker(a); // a state pushed by the logic is not a user action
        a->setChecked(o.value(QStringLiteral("checked")).toBool());
    }
    if (o.contains(QStringLiteral("enabled"))) {
        a->setEnabled(o.value(QStringLiteral("enabled")).toBool());
    }
    if (o.contains(QStringLiteral("visible"))) {
        a->setVisible(o.value(QStringLiteral("visible")).toBool());
    }
    if (o.contains(QStringLiteral("group"))) {
        const QString group = o.value(QStringLiteral("group")).toString();
        if (group.isEmpty()) {
            a->setActionGroup(nullptr);
        } else {
            QActionGroup *&g = g_actions->groups[group];
            if (!g) {
                g = new QActionGroup(g_actions);
                g->setObjectName(group);
                g->setExclusive(true);
            }
            a->setCheckable(true);
            a->setActionGroup(g);
        }
    }
}

Reply define(Bridge &, const QJsonObject &cmd)
{
    std::vector<Descriptor> list;
    QString error;
    if (!parseDescriptors(cmd.value(QStringLiteral("actions")), list, error)) {
        return invalid(error);
    }
    // a default shortcut is a default: it may not take a shortcut another action already has
    for (const Descriptor &d : list) {
        QAction *existing = g_actions->find(d.id);
        if (existing && d.standard != (standardAction(d.id) != nullptr) && d.fields.contains(QStringLiteral("standard"))) {
            return invalid(QStringLiteral("action '%1' exists with a different kind: remove it first").arg(d.id));
        }
    }
    for (const Descriptor &d : list) {
        QAction *a = g_actions->find(d.id);
        const bool created = !a;
        if (created) {
            if (d.standard) {
                const StandardAction &standard = *standardAction(d.id);
                if (d.id == QLatin1String("file_open_recent")) {
                    auto *recent = new RecentFiles(g_actions);
                    recent->setText(standard.text);
                    recent->setIcon(QIcon::fromTheme(standard.icon));
                    recent->setToolTip(standard.toolTip);
                    recent->read(g_actions->recentGroup());
                    QObject::connect(recent, &RecentFiles::cleared, g_actions, [recent] { g_actions->saveRecent(recent); });
                    QObject::connect(recent, &RecentFiles::selected, g_actions, [id = d.id](const QUrl &url) {
                        QJsonObject f;
                        f.insert(QStringLiteral("id"), id);
                        f.insert(QStringLiteral("url"), url.isLocalFile() ? url.toLocalFile() : url.toString());
                        g_actions->bridge().emitEvent(QStringLiteral("action.recentSelected"), f);
                    });
                    a = recent;
                } else {
                    a = createStandardAction(standard, g_actions);
                }
                a->setProperty(DefaultShortcuts,
                               QVariant::fromValue(QKeySequence::listFromString(standard.shortcuts, QKeySequence::PortableText)));
            } else {
                a = new QAction(g_actions);
            }
            g_actions->add(d.id, a);
        }
        applyFields(a, d.fields);
        QString ignored;
        QList<QKeySequence> shortcuts;
        if (d.fields.contains(QStringLiteral("shortcuts"))) {
            shortcuts = sequencesOf(d.fields.value(QStringLiteral("shortcuts")), ignored);
        } else if (d.fields.contains(QStringLiteral("shortcut"))) {
            shortcuts = sequencesOf(d.fields.value(QStringLiteral("shortcut")), ignored);
        }
        if (d.fields.contains(QStringLiteral("shortcut")) || d.fields.contains(QStringLiteral("shortcuts"))) {
            a->setProperty(DefaultShortcuts, QVariant::fromValue(shortcuts));
        }
    }
    g_actions->readShortcuts(); // what the user changed earlier wins over the defaults
    QJsonObject f;
    f.insert(QStringLiteral("count"), int(list.size()));
    return Reply::success(f);
}

QAction *actionOf(const QJsonObject &cmd, Reply &fail)
{
    const QString id = cmd.value(QStringLiteral("id")).toString();
    QAction *a = id.isEmpty() ? nullptr : g_actions->find(id);
    if (!a) {
        fail =
            Reply::failure(id.isEmpty() ? TKDE_E_INVALID_ARG : TKDE_E_NOT_FOUND,
                           id.isEmpty() ? QStringLiteral("this command needs an action \"id\"") : QStringLiteral("no action '%1'").arg(id));
    }
    return a;
}

Reply set(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    QAction *a = actionOf(cmd, fail);
    if (!a) {
        return fail;
    }
    QJsonObject fields = cmd;
    fields.remove(QStringLiteral("cmd"));
    fields.remove(QStringLiteral("req"));
    fields.remove(QStringLiteral("id"));
    for (const char *forbidden : {"standard", "shortcut", "shortcuts"}) {
        if (fields.contains(qs(forbidden))) {
            return invalid(QStringLiteral("action.set does not change '%1' (shortcuts: action.setShortcut)").arg(qs(forbidden)));
        }
    }
    std::vector<Descriptor> list;
    QString error;
    fields.insert(QStringLiteral("id"), a->objectName());
    if (!parseDescriptors(QJsonArray{fields}, list, error)) {
        return invalid(error);
    }
    fields.remove(QStringLiteral("id"));
    applyFields(a, fields);
    return Reply::success();
}

Reply remove(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    QAction *a = actionOf(cmd, fail);
    if (!a) {
        return fail;
    }
    g_actions->remove(a);
    return Reply::success();
}

Reply list(Bridge &, const QJsonObject &)
{
    QJsonArray all;
    for (QAction *a : g_actions->all()) {
        all.append(describe(a));
    }
    QJsonObject f;
    f.insert(QStringLiteral("actions"), all);
    return Reply::success(f);
}

Reply trigger(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    QAction *a = actionOf(cmd, fail);
    if (!a) {
        return fail;
    }
    if (!a->isEnabled()) {
        return Reply::failure(TKDE_E_FAILED, QStringLiteral("action '%1' is disabled").arg(a->objectName()));
    }
    a->trigger();
    return Reply::success();
}

Reply setShortcut(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    QAction *a = actionOf(cmd, fail);
    if (!a) {
        return fail;
    }
    QString error;
    QList<QKeySequence> sequences;
    if (cmd.value(QStringLiteral("shortcuts")).isNull() || !cmd.contains(QStringLiteral("shortcuts"))) {
        sequences = defaultShortcuts(a); // back to the default
    } else {
        sequences = sequencesOf(cmd.value(QStringLiteral("shortcuts")), error);
        if (!error.isEmpty()) {
            return invalid(error);
        }
    }
    if (QAction *other = conflictWith(a, sequences)) {
        return Reply::failure(TKDE_E_INVALID_ARG, QStringLiteral("that shortcut is already used by '%1'").arg(other->objectName()));
    }
    a->setShortcuts(sequences);
    g_actions->saveShortcuts({a});
    QJsonObject f;
    f.insert(QStringLiteral("id"), a->objectName());
    f.insert(QStringLiteral("shortcuts"), shortcutList(a));
    g_actions->bridge().emitEvent(QStringLiteral("action.shortcutChanged"), f);
    return Reply::success(f);
}

RecentFiles *recentOf(const QJsonObject &cmd, Reply &fail)
{
    QAction *a = actionOf(cmd, fail);
    if (!a) {
        return nullptr;
    }
    auto *r = qobject_cast<RecentFiles *>(a);
    if (!r) {
        fail = Reply::failure(
            TKDE_E_INVALID_ARG,
            QStringLiteral("'%1' is not the recent-files action (define \"file_open_recent\" with standard:true)").arg(a->objectName()));
    }
    return r;
}

Reply recentAdd(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    RecentFiles *r = recentOf(cmd, fail);
    if (!r) {
        return fail;
    }
    const QString text = cmd.value(QStringLiteral("url")).toString();
    if (text.isEmpty()) {
        return invalid(QStringLiteral("\"url\" is a path or a URL"));
    }
    const QUrl url = QUrl::fromUserInput(text, QString(), QUrl::AssumeLocalFile);
    r->add(url, cmd.value(QStringLiteral("name")).toString());
    g_actions->saveRecent(r);
    return Reply::success();
}

Reply recentList(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    RecentFiles *r = recentOf(cmd, fail);
    if (!r) {
        return fail;
    }
    QJsonArray urls;
    for (const QUrl &u : r->urls()) {
        urls.append(u.isLocalFile() ? u.toLocalFile() : u.toString());
    }
    QJsonObject f;
    f.insert(QStringLiteral("urls"), urls);
    return Reply::success(f);
}

Reply recentClear(Bridge &, const QJsonObject &cmd)
{
    Reply fail;
    RecentFiles *r = recentOf(cmd, fail);
    if (!r) {
        return fail;
    }
    r->clear();
    g_actions->saveRecent(r);
    return Reply::success();
}

Reply configure(Bridge &, const QJsonObject &cmd)
{
    g_actions->configure(cmd.value(QStringLiteral("file")).toString(),
                         cmd.value(QStringLiteral("group")).toString(QStringLiteral("Shortcuts")));
    return Reply::success();
}

// ---- menus and toolbars from a description

bool checkItems(const QJsonValue &items, QString &error, int depth = 0)
{
    if (!items.isArray()) {
        error = QStringLiteral("\"items\" must be an array");
        return false;
    }
    if (depth > 8) {
        error = QStringLiteral("menus nested deeper than 8 levels");
        return false;
    }
    for (const QJsonValue &i : items.toArray()) {
        if (i.isString()) {
            if (i.toString() != QLatin1String("-") && !g_actions->find(i.toString())) {
                error = QStringLiteral("no action '%1' (define it first)").arg(i.toString());
                return false;
            }
        } else if (i.isObject() && i.toObject().contains(QStringLiteral("menu"))) {
            const QJsonObject m = i.toObject().value(QStringLiteral("menu")).toObject();
            if (m.value(QStringLiteral("title")).toString().isEmpty()) {
                error = QStringLiteral("a submenu needs a \"title\"");
                return false;
            }
            if (!checkItems(m.value(QStringLiteral("items")), error, depth + 1)) {
                return false;
            }
        } else if (i.isObject() && i.toObject().contains(QStringLiteral("section"))) {
            continue;
        } else {
            error = QStringLiteral("an item is an action id, \"-\", {\"section\":title} or {\"menu\":{title,items}}");
            return false;
        }
    }
    return true;
}

void fillMenu(QMenu *menu, const QJsonArray &items)
{
    for (const QJsonValue &i : items) {
        if (i.isString()) {
            if (i.toString() == QLatin1String("-")) {
                menu->addSeparator();
            } else {
                menu->addAction(g_actions->find(i.toString()));
            }
        } else if (i.toObject().contains(QStringLiteral("section"))) {
            menu->addSection(tr(i.toObject().value(QStringLiteral("section")).toString()));
        } else {
            const QJsonObject m = i.toObject().value(QStringLiteral("menu")).toObject();
            QMenu *sub = menu->addMenu(tr(m.value(QStringLiteral("title")).toString()));
            sub->setObjectName(m.value(QStringLiteral("id")).toString());
            const QString icon = m.value(QStringLiteral("icon")).toString();
            if (!icon.isEmpty()) {
                sub->setIcon(QIcon::fromTheme(icon));
            }
            fillMenu(sub, m.value(QStringLiteral("items")).toArray());
        }
    }
}

QWidget *widgetOf(Bridge &b, const QJsonObject &cmd, Reply &fail)
{
    const QJsonValue t = cmd.value(QStringLiteral("target"));
    QObject *o = t.isDouble() ? b.object(int64_t(t.toDouble())) : nullptr;
    // a mounted widget tree stands for its root widget
    if (o && o->property("tkdeRoot").isValid()) {
        o = o->property("tkdeRoot").value<QWidget *>();
    }
    auto *w = qobject_cast<QWidget *>(o);
    if (!w) {
        fail = Reply::failure(t.isDouble() ? TKDE_E_NOT_FOUND : TKDE_E_INVALID_ARG,
                              QStringLiteral("this command needs the \"target\" id of a widget"));
    }
    return w;
}

bool checkMenus(const QJsonArray &menus, QString &error)
{
    for (const QJsonValue &m : menus) {
        if (m.toObject().value(QStringLiteral("title")).toString().isEmpty()) {
            error = QStringLiteral("every menu needs a \"title\" such as \"&File\"");
            return false;
        }
        if (!checkItems(m.toObject().value(QStringLiteral("items")), error)) {
            return false;
        }
    }
    return true;
}

void fillMenuBar(QMenuBar *bar, const QJsonArray &menus)
{
    for (QMenu *old : bar->findChildren<QMenu *>(QString(), Qt::FindDirectChildrenOnly)) {
        delete old;
    }
    bar->clear();
    for (const QJsonValue &mv : menus) {
        const QJsonObject m = mv.toObject();
        QMenu *menu = bar->addMenu(tr(m.value(QStringLiteral("title")).toString()));
        menu->setObjectName(m.value(QStringLiteral("id")).toString());
        fillMenu(menu, m.value(QStringLiteral("items")).toArray());
    }
}

Reply setMenuBar(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    QWidget *w = widgetOf(b, cmd, fail);
    if (!w) {
        return fail;
    }
    auto *window = qobject_cast<QMainWindow *>(w);
    if (!window) {
        return invalid(QStringLiteral("action.setMenuBar needs a QMainWindow"));
    }
    const QJsonValue menus = cmd.value(QStringLiteral("menus"));
    if (!menus.isArray()) {
        return invalid(QStringLiteral("\"menus\" must be an array of {title, items}"));
    }
    QString error;
    if (!checkMenus(menus.toArray(), error)) {
        return invalid(error);
    }
    fillMenuBar(window->menuBar(), menus.toArray());
    return Reply::success();
}

/// Replaces what this function put into the bar earlier: widgets the widget tree put there stay.
void fillToolBar(QToolBar *bar, const QJsonArray &items)
{
    QList<QPointer<QAction>> &mine = g_actions->barItems[bar];
    for (const QPointer<QAction> &a : mine) {
        if (a) {
            bar->removeAction(a);
            if (a->isSeparator()) {
                delete a;
            }
        }
    }
    mine.clear();
    for (const QJsonValue &i : items) {
        QAction *a = i.toString() == QLatin1String("-") ? bar->addSeparator() : g_actions->find(i.toString());
        if (i.toString() != QLatin1String("-")) {
            bar->addAction(a);
            if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(a)); button && a->menu()) {
                button->setPopupMode(QToolButton::InstantPopup); // the action itself does nothing
            }
        }
        mine.append(a);
    }
}

Reply setToolBar(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    QWidget *w = widgetOf(b, cmd, fail);
    if (!w) {
        return fail;
    }
    auto *bar = qobject_cast<QToolBar *>(w);
    if (!bar) {
        return invalid(QStringLiteral("action.setToolBar needs a QToolBar node"));
    }
    QString error;
    if (!checkItems(cmd.value(QStringLiteral("items")), error)) {
        return invalid(error);
    }
    for (const QJsonValue &i : cmd.value(QStringLiteral("items")).toArray()) {
        if (!i.isString()) {
            return invalid(QStringLiteral("toolbars take action ids and \"-\" only"));
        }
    }
    fillToolBar(bar, cmd.value(QStringLiteral("items")).toArray());
    return Reply::success();
}

Reply setContextMenu(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    QWidget *w = widgetOf(b, cmd, fail);
    if (!w) {
        return fail;
    }
    QString error;
    if (!checkItems(cmd.value(QStringLiteral("items")), error)) {
        return invalid(error);
    }
    for (QAction *a : w->actions()) {
        w->removeAction(a);
    }
    for (const QJsonValue &i : cmd.value(QStringLiteral("items")).toArray()) {
        if (!i.isString()) {
            return invalid(QStringLiteral("context menus take action ids and \"-\" here"));
        }
        if (i.toString() == QLatin1String("-")) {
            QAction *sep = new QAction(w);
            sep->setSeparator(true);
            w->addAction(sep);
        } else {
            w->addAction(g_actions->find(i.toString()));
        }
    }
    w->setContextMenuPolicy(Qt::ActionsContextMenu);
    return Reply::success();
}

/// Shows a context menu of actions at a global position. Not modal: the menu is gone when an entry
/// is chosen or the user clicks elsewhere, and the chosen action raises `action.triggered`.
Reply popup(Bridge &b, const QJsonObject &cmd)
{
    QString error;
    if (!checkItems(cmd.value(QStringLiteral("items")), error)) {
        return invalid(error);
    }
    if (!cmd.value(QStringLiteral("x")).isDouble() || !cmd.value(QStringLiteral("y")).isDouble()) {
        return invalid(QStringLiteral("action.popup needs the global position \"x\" and \"y\""));
    }
    auto *menu = new QMenu;
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // the menu goes away only after the chosen action was triggered, so this event is always the later one
    QObject::connect(menu, &QObject::destroyed, qApp, [&b] { b.emitEvent(QStringLiteral("action.popupClosed")); });
    fillMenu(menu, cmd.value(QStringLiteral("items")).toArray());
    menu->popup(QPoint(cmd.value(QStringLiteral("x")).toInt(), cmd.value(QStringLiteral("y")).toInt()));
    return Reply::success();
}

/// The part of the KXmlGui format that describes menus and tool bars, as the descriptions of
/// action.setMenuBar and action.setToolBar. Other elements are skipped.
class UiFile
{
public:
    struct ToolBar {
        QString name;
        QString title;
        QJsonArray items;
    };
    QJsonArray menus;
    std::vector<ToolBar> toolBars;

    /// False with `error` set when the text is not such a description.
    bool parse(const QByteArray &xml, QString &error)
    {
        m_xml.addData(xml);
        if (m_xml.readNextStartElement() && !is("gui") && !is("kpartgui")) {
            m_xml.raiseError(QStringLiteral("the root element must be <gui>"));
        }
        while (m_xml.readNextStartElement()) {
            if (is("menubar")) {
                while (m_xml.readNextStartElement()) {
                    if (is("menu")) {
                        menus.append(menu(0));
                    } else {
                        m_xml.skipCurrentElement();
                    }
                }
            } else if (is("toolbar")) {
                ToolBar bar;
                bar.name = attribute("name");
                bar.items = children(bar.title, 0);
                toolBars.push_back(std::move(bar));
            } else {
                m_xml.skipCurrentElement();
            }
        }
        if (m_xml.hasError()) {
            error = QStringLiteral("line %1: %2").arg(m_xml.lineNumber()).arg(m_xml.errorString());
        }
        return !m_xml.hasError();
    }

private:
    bool is(const char *name) const { return m_xml.name().compare(QLatin1String(name), Qt::CaseInsensitive) == 0; }
    QString attribute(const char *name) const { return m_xml.attributes().value(QLatin1String(name)).toString(); }

    QJsonObject menu(int depth)
    {
        QJsonObject o;
        o.insert(QStringLiteral("id"), attribute("name"));
        o.insert(QStringLiteral("icon"), attribute("icon"));
        QString title;
        o.insert(QStringLiteral("items"), children(title, depth));
        o.insert(QStringLiteral("title"), title);
        return o;
    }

    QJsonArray children(QString &title, int depth)
    {
        QJsonArray items;
        if (depth > 8) {
            m_xml.raiseError(QStringLiteral("menus nested deeper than 8 levels"));
        }
        while (m_xml.readNextStartElement()) {
            if (is("text")) {
                title = m_xml.readElementText(QXmlStreamReader::SkipChildElements);
            } else if (is("menu")) {
                items.append(QJsonObject{{QStringLiteral("menu"), menu(depth + 1)}});
            } else {
                if (is("action")) {
                    items.append(attribute("name"));
                } else if (is("separator")) {
                    items.append(QStringLiteral("-"));
                } else if (is("title")) {
                    items.append(QJsonObject{{QStringLiteral("section"), m_xml.readElementText(QXmlStreamReader::SkipChildElements)}});
                    continue;
                }
                m_xml.skipCurrentElement();
            }
        }
        return items;
    }

    QXmlStreamReader m_xml;
};

/// A .rc file (or XML text) builds menus and toolbars of a window from the same actions.
Reply loadUi(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    QWidget *w = widgetOf(b, cmd, fail);
    if (!w) {
        return fail;
    }
    auto *window = qobject_cast<QMainWindow *>(w);
    if (!window) {
        return invalid(QStringLiteral("action.loadUi needs a QMainWindow"));
    }
    const QString file = cmd.value(QStringLiteral("file")).toString();
    const QString xml = cmd.value(QStringLiteral("xml")).toString();
    if (file.isEmpty() == xml.isEmpty()) {
        return invalid(QStringLiteral("action.loadUi needs either \"file\" (a path to an .rc) or \"xml\""));
    }
    if (window->property("tkdeUiLoaded").isValid()) {
        return invalid(QStringLiteral("this window already has a loaded UI description"));
    }
    QByteArray text = xml.toUtf8();
    if (!file.isEmpty()) {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly)) {
            return Reply::failure(TKDE_E_NOT_FOUND, QStringLiteral("cannot read '%1': %2").arg(file, f.errorString()));
        }
        text = f.readAll();
    }
    UiFile ui;
    QString error;
    if (!ui.parse(text, error) || !checkMenus(ui.menus, error)) {
        return invalid(error);
    }
    for (const UiFile::ToolBar &t : ui.toolBars) {
        if (!checkItems(t.items, error)) {
            return invalid(error);
        }
        for (const QJsonValue &i : t.items) {
            if (!i.isString()) {
                return invalid(QStringLiteral("toolbars take actions and separators only"));
            }
        }
    }
    fillMenuBar(window->menuBar(), ui.menus);
    for (const UiFile::ToolBar &t : ui.toolBars) {
        auto *bar = new QToolBar(tr(t.title), window);
        bar->setObjectName(t.name);
        window->addToolBar(bar);
        fillToolBar(bar, t.items);
    }
    window->setProperty("tkdeUiLoaded", true);
    return Reply::success();
}

Reply showShortcutsDialog(Bridge &b, const QJsonObject &cmd)
{
    QWidget *parent = nullptr;
    if (cmd.contains(QStringLiteral("parent"))) {
        Reply fail;
        QJsonObject probe;
        probe.insert(QStringLiteral("target"), cmd.value(QStringLiteral("parent")));
        parent = widgetOf(b, probe, fail);
        if (!parent) {
            return fail;
        }
    }
    QList<ShortcutsDialog::Entry> entries;
    for (QAction *a : g_actions->all()) {
        entries << ShortcutsDialog::Entry{a->objectName(), withoutMnemonic(a->text()), a->icon(), a->shortcuts(), defaultShortcuts(a)};
    }
    auto *dialog = new ShortcutsDialog(
        std::move(entries),
        [](const QList<ShortcutsDialog::Entry> &changed) {
            QList<QAction *> actions;
            for (const ShortcutsDialog::Entry &e : changed) {
                if (QAction *a = g_actions->find(e.id)) { // it may be gone by now
                    a->setShortcuts(e.shortcuts);
                    actions << a;
                }
            }
            g_actions->saveShortcuts(actions);
            g_actions->bridge().emitEvent(QStringLiteral("action.shortcutsSaved"));
        },
        parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open(); // not exec(): the event loop must keep serving commands
    return Reply::success();
}

// ---- test hooks

QJsonArray menuStructure(const QList<QAction *> &actions)
{
    QJsonArray out;
    for (QAction *a : actions) {
        if (a->isSeparator()) {
            out.append(a->text().isEmpty() ? QStringLiteral("-") : QStringLiteral("--%1--").arg(a->text()));
        } else if (QMenu *m = a->menu()) {
            QJsonObject o;
            o.insert(QStringLiteral("menu"), m->title());
            o.insert(QStringLiteral("items"), menuStructure(m->actions()));
            out.append(o);
        } else {
            out.append(a->objectName());
        }
    }
    return out;
}

Reply debugMenus(Bridge &b, const QJsonObject &cmd)
{
    Reply fail;
    QWidget *w = widgetOf(b, cmd, fail);
    if (!w) {
        return fail;
    }
    QJsonObject f;
    if (auto *window = qobject_cast<QMainWindow *>(w)) {
        f.insert(QStringLiteral("menus"), menuStructure(window->menuBar()->actions()));
        QJsonArray bars;
        for (QToolBar *t : window->findChildren<QToolBar *>(QString(), Qt::FindDirectChildrenOnly)) {
            QJsonObject o;
            o.insert(QStringLiteral("name"), t->objectName());
            o.insert(QStringLiteral("items"), menuStructure(t->actions()));
            bars.append(o);
        }
        f.insert(QStringLiteral("toolBars"), bars);
    } else {
        f.insert(QStringLiteral("items"), menuStructure(w->actions()));
        f.insert(QStringLiteral("policy"), int(w->contextMenuPolicy()));
    }
    return Reply::success(f);
}
} // namespace

void registerCommands(Bridge &bridge)
{
    bridge.addNamespace(QStringLiteral("action"));
    g_actions = new Actions(bridge);
    auto reg = [&bridge](const char *name, Reply (*fn)(Bridge &, const QJsonObject &)) {
        bridge.registerCommand(qs(name), [&bridge, fn](const QJsonObject &cmd) { return fn(bridge, cmd); });
    };
    reg("action.configure", configure);
    reg("action.define", define);
    reg("action.set", set);
    reg("action.remove", remove);
    reg("action.list", list);
    reg("action.trigger", trigger);
    reg("action.setShortcut", setShortcut);
    reg("action.recentAdd", recentAdd);
    reg("action.recentList", recentList);
    reg("action.recentClear", recentClear);
    reg("action.setMenuBar", setMenuBar);
    reg("action.setToolBar", setToolBar);
    reg("action.setContextMenu", setContextMenu);
    reg("action.popup", popup);
    reg("action.loadUi", loadUi);
    reg("action.showShortcutsDialog", showShortcutsDialog);
    if (bridge.debugCommandsEnabled()) {
        reg("action.debug.menus", debugMenus);
    }
}
} // namespace tkde::action

#include "action.moc"
