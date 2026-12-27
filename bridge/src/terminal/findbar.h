// The bar below the terminal to search in its lines, also those that have scrolled away.
#ifndef TINOXKDE_TERMINAL_FINDBAR_H
#define TINOXKDE_TERMINAL_FINDBAR_H

#include "session.h"

#include <QWidget>

class QLabel;
class QLineEdit;

namespace tkde::terminal
{
class FindBar : public QWidget
{
    Q_OBJECT
public:
    explicit FindBar(tdxterm::Session *session, QWidget *parent);

    /// Shows the bar; a selection within one line becomes the search text.
    void open();

Q_SIGNALS:
    void closed();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void find(bool back);
    void close();

    tdxterm::Session *m_session;
    QLineEdit *m_text;
    QLabel *m_result;
};
} // namespace tkde::terminal

#endif // TINOXKDE_TERMINAL_FINDBAR_H
