// The bar below a text to search and replace in it.
#ifndef TINOXKDE_EDITOR_SEARCHBAR_H
#define TINOXKDE_EDITOR_SEARCHBAR_H

#include "view.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;

namespace tkde::editor
{
class SearchBar : public QWidget
{
    Q_OBJECT
public:
    explicit SearchBar(tdxtext::TextView *text, QWidget *parent);

    /// Shows the bar; what is selected becomes the search text.
    void open(bool replacing);
    void next(bool backwards);

Q_SIGNALS:
    void closed();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void close();
    void search();
    void showCount();
    void setReplacing(bool on);

    tdxtext::TextView *m_text;
    QLineEdit *m_find;
    QLineEdit *m_with;
    QLabel *m_count;
    QCheckBox *m_case;
    QCheckBox *m_words;
    QCheckBox *m_regex;
    QList<QWidget *> m_replaceParts;
};
} // namespace tkde::editor

#endif // TINOXKDE_EDITOR_SEARCHBAR_H
