// The dialog that changes keyboard shortcuts.
#ifndef TINOXKDE_ACTION_SHORTCUTS_H
#define TINOXKDE_ACTION_SHORTCUTS_H

#include <QDialog>
#include <QIcon>
#include <QKeySequence>
#include <QList>

#include <functional>

class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace tkde::action
{
/// `text` without the mnemonic marker: "&Run" is "Run", "A && B" is "A & B".
QString withoutMnemonic(const QString &text);

class ShortcutsDialog : public QDialog
{
    Q_OBJECT
public:
    struct Entry {
        QString id;
        QString label;
        QIcon icon;
        QList<QKeySequence> shortcuts;
        QList<QKeySequence> defaults;
    };
    /// Gets the entries whose shortcuts were changed. Called only for OK.
    using Save = std::function<void(const QList<Entry> &)>;

    ShortcutsDialog(QList<Entry> entries, Save save, QWidget *parent);

private:
    int current() const;
    void filter(const QString &text);
    void showCurrent();
    void showRow(int index);
    void edited(int which);
    void assign(int index, int which, const QKeySequence &sequence);
    int ownerOf(const QKeySequence &sequence, int except) const;
    void restoreDefaults();

    QList<Entry> m_entries;
    QList<QList<QKeySequence>> m_before;
    QLineEdit *m_search;
    QTreeWidget *m_tree;
    QKeySequenceEdit *m_edits[2];
    QPushButton *m_default;
    QLabel *m_conflict;
    QPushButton *m_reassign;
    // the refused input, for "Reassign"
    QKeySequence m_wanted;
    int m_wantedField = 0;
};
} // namespace tkde::action

#endif // TINOXKDE_ACTION_SHORTCUTS_H
