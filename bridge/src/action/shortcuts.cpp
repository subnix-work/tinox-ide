#include "shortcuts.h"

#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace tkde::action
{
namespace
{
QString shown(const QList<QKeySequence> &list)
{
    return QKeySequence::listToString(list, QKeySequence::NativeText);
}

/// Two sequences get in each other's way when they are equal or one is the beginning of the other.
bool collide(const QKeySequence &a, const QKeySequence &b)
{
    return !a.isEmpty() && !b.isEmpty() && (a.matches(b) != QKeySequence::NoMatch || b.matches(a) != QKeySequence::NoMatch);
}
} // namespace

QString withoutMnemonic(const QString &text)
{
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == u'&' && i + 1 < text.size()) {
            ++i;
        }
        out += text[i];
    }
    return out;
}

ShortcutsDialog::ShortcutsDialog(QList<Entry> entries, Save save, QWidget *parent) : QDialog(parent), m_entries(std::move(entries))
{
    setObjectName(u"shortcutsDialog"_s);
    setWindowTitle(i18nc("@title:window", "Configure Keyboard Shortcuts"));
    std::sort(m_entries.begin(), m_entries.end(), [](const Entry &a, const Entry &b) { return a.label.localeAwareCompare(b.label) < 0; });
    for (const Entry &e : std::as_const(m_entries)) {
        m_before << e.shortcuts;
    }

    auto *layout = new QVBoxLayout(this);
    m_search = new QLineEdit;
    m_search->setObjectName(u"search"_s);
    m_search->setPlaceholderText(i18nc("@info:placeholder", "Search actions and shortcuts"));
    m_search->setAccessibleName(m_search->placeholderText());
    m_search->setClearButtonEnabled(true);
    layout->addWidget(m_search);

    m_tree = new QTreeWidget;
    m_tree->setObjectName(u"actions"_s);
    m_tree->setAccessibleName(i18nc("@title:column", "Action"));
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setHeaderLabels({i18nc("@title:column", "Action"), i18nc("@title:column", "Shortcut"), i18nc("@title:column", "Default")});
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &e = m_entries[i];
        auto *item = new QTreeWidgetItem(m_tree, {e.label, QString(), shown(e.defaults)});
        item->setIcon(0, e.icon);
        item->setToolTip(0, e.id);
        showRow(i);
    }
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    layout->addWidget(m_tree, 1);

    auto *form = new QFormLayout;
    const QString labels[] = {i18nc("@label:textbox", "&Shortcut:"), i18nc("@label:textbox", "&Alternative:")};
    for (int which = 0; which < 2; ++which) {
        m_edits[which] = new QKeySequenceEdit;
        m_edits[which]->setObjectName(which == 0 ? u"primary"_s : u"alternative"_s);
        m_edits[which]->setClearButtonEnabled(true);
        form->addRow(labels[which], m_edits[which]);
        connect(m_edits[which], &QKeySequenceEdit::editingFinished, this, [this, which] { edited(which); });
        // The clear button changes the sequence without finishing. Typing empties the field for a moment
        // too, before the new key is in it, so look again afterwards.
        connect(
            m_edits[which], &QKeySequenceEdit::keySequenceChanged, this,
            [this, which] {
                if (m_edits[which]->keySequence().isEmpty()) {
                    edited(which);
                }
            },
            Qt::QueuedConnection);
    }
    m_default = new QPushButton(i18nc("@action:button", "&Use Default"));
    m_default->setObjectName(u"useDefault"_s);
    m_default->setAutoDefault(false);
    form->addRow(QString(), m_default);
    layout->addLayout(form);

    auto *message = new QHBoxLayout;
    m_conflict = new QLabel;
    m_conflict->setObjectName(u"conflict"_s);
    m_conflict->setTextFormat(Qt::PlainText);
    m_conflict->setWordWrap(true);
    message->addWidget(m_conflict, 1);
    m_reassign = new QPushButton(i18nc("@action:button take the shortcut from the other action", "&Reassign"));
    m_reassign->setObjectName(u"reassign"_s);
    m_reassign->setAutoDefault(false);
    message->addWidget(m_reassign);
    layout->addLayout(message);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    layout->addWidget(buttons);

    connect(m_search, &QLineEdit::textChanged, this, &ShortcutsDialog::filter);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &ShortcutsDialog::showCurrent);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this] { m_edits[0]->setFocus(); });
    connect(m_default, &QPushButton::clicked, this, [this] {
        const int index = current();
        for (const QKeySequence &s : std::as_const(m_entries[index].defaults)) {
            for (int other = ownerOf(s, index); other >= 0; other = ownerOf(s, index)) {
                m_entries[other].shortcuts.removeIf([&s](const QKeySequence &t) { return collide(s, t); });
                showRow(other);
            }
        }
        m_entries[index].shortcuts = m_entries[index].defaults;
        showRow(index);
        showCurrent();
    });
    connect(m_reassign, &QPushButton::clicked, this, [this] {
        const int index = current();
        for (int other = ownerOf(m_wanted, index); other >= 0; other = ownerOf(m_wanted, index)) {
            m_entries[other].shortcuts.removeIf([this](const QKeySequence &t) { return collide(m_wanted, t); });
            showRow(other);
        }
        assign(index, m_wantedField, m_wanted);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        // input that is still waiting for another key counts too, unless it is refused
        for (int which = 0; which < 2; ++which) {
            edited(which);
            if (!m_conflict->text().isEmpty()) {
                return;
            }
        }
        accept();
    });
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, &ShortcutsDialog::restoreDefaults);
    connect(this, &QDialog::accepted, this, [this, save = std::move(save)] {
        QList<Entry> changed;
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries[i].shortcuts != m_before[i]) {
                changed << m_entries[i];
            }
        }
        save(changed);
    });

    m_tree->setCurrentItem(m_tree->topLevelItem(0));
    showCurrent();
    resize(720, 560);
}

int ShortcutsDialog::current() const
{
    QTreeWidgetItem *item = m_tree->currentItem();
    return item && !item->isHidden() ? m_tree->indexOfTopLevelItem(item) : -1;
}

void ShortcutsDialog::filter(const QString &text)
{
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_tree->topLevelItem(i);
        item->setHidden(!item->text(0).contains(text, Qt::CaseInsensitive) && !item->text(1).contains(text, Qt::CaseInsensitive));
    }
    if (current() < 0) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            if (!m_tree->topLevelItem(i)->isHidden()) {
                m_tree->setCurrentItem(m_tree->topLevelItem(i));
                break;
            }
        }
    }
    showCurrent();
}

void ShortcutsDialog::showRow(int index)
{
    const Entry &e = m_entries[index];
    QTreeWidgetItem *item = m_tree->topLevelItem(index);
    item->setText(1, shown(e.shortcuts));
    QFont font = m_tree->font();
    font.setBold(e.shortcuts != e.defaults); // changed ones stand out
    item->setFont(1, font);
}

void ShortcutsDialog::showCurrent()
{
    const int index = current();
    for (int which = 0; which < 2; ++which) {
        const QSignalBlocker blocker(m_edits[which]);
        m_edits[which]->setKeySequence(index < 0 ? QKeySequence() : m_entries[index].shortcuts.value(which));
        m_edits[which]->setEnabled(index >= 0);
    }
    m_default->setEnabled(index >= 0 && m_entries[index].shortcuts != m_entries[index].defaults);
    m_conflict->clear();
    m_reassign->hide();
}

int ShortcutsDialog::ownerOf(const QKeySequence &sequence, int except) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (i == except) {
            continue;
        }
        for (const QKeySequence &s : m_entries[i].shortcuts) {
            if (collide(sequence, s)) {
                return i;
            }
        }
    }
    return -1;
}

void ShortcutsDialog::edited(int which)
{
    const int index = current();
    const QKeySequence sequence = m_edits[which]->keySequence();
    if (index < 0 || sequence == m_entries[index].shortcuts.value(which)) {
        return;
    }
    const int other = ownerOf(sequence, index);
    if (other >= 0) {
        m_wanted = sequence;
        m_wantedField = which;
        m_conflict->setText(i18nc("@info %1 is a shortcut, %2 an action", "%1 is already used by “%2”.",
                                  sequence.toString(QKeySequence::NativeText), m_entries[other].label));
        m_reassign->show();
        return;
    }
    assign(index, which, sequence);
}

void ShortcutsDialog::assign(int index, int which, const QKeySequence &sequence)
{
    QList<QKeySequence> &list = m_entries[index].shortcuts;
    if (which < list.size()) {
        list[which] = sequence;
    } else {
        list << sequence;
    }
    QList<QKeySequence> clean;
    for (const QKeySequence &s : std::as_const(list)) {
        if (!s.isEmpty() && !clean.contains(s)) {
            clean << s;
        }
    }
    list = clean;
    showRow(index);
    showCurrent();
}

void ShortcutsDialog::restoreDefaults()
{
    for (int i = 0; i < m_entries.size(); ++i) {
        m_entries[i].shortcuts = m_entries[i].defaults;
        showRow(i);
    }
    showCurrent();
}
} // namespace tkde::action
