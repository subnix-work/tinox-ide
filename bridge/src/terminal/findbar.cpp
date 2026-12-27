#include "findbar.h"

#include <KLocalizedString>

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

using namespace Qt::StringLiterals;

namespace tkde::terminal
{
FindBar::FindBar(tdxterm::Session *session, QWidget *parent)
    : QWidget(parent), m_session(session), m_text(new QLineEdit), m_result(new QLabel)
{
    auto *line = new QHBoxLayout(this);
    line->setContentsMargins(6, 4, 6, 4);
    line->setSpacing(4);
    m_text->setPlaceholderText(i18n("Find"));
    m_text->setAccessibleName(i18n("Find"));
    m_text->setClearButtonEnabled(true);
    line->addWidget(m_text, 1);
    const auto button = [this, line](const QString &text, const QString &icon) {
        auto *out = new QToolButton;
        out->setText(text);
        out->setIcon(QIcon::fromTheme(icon));
        out->setAutoRaise(true);
        out->setToolTip(text);
        out->setAccessibleName(text);
        out->setFocusPolicy(Qt::TabFocus);
        line->addWidget(out);
        return out;
    };
    connect(button(i18n("Previous match"), u"go-up-search"_s), &QToolButton::clicked, this, [this] { find(true); });
    connect(button(i18n("Next match"), u"go-down-search"_s), &QToolButton::clicked, this, [this] { find(false); });
    line->addWidget(m_result);
    connect(button(i18n("Close the search bar"), u"dialog-close"_s), &QToolButton::clicked, this, &FindBar::close);
    connect(m_text, &QLineEdit::textChanged, m_result, &QLabel::clear);
    hide();
}

void FindBar::open()
{
    const QString selected = m_session->selectedText();
    if (!selected.isEmpty() && !selected.contains(u'\n')) {
        m_text->setText(selected);
    }
    show();
    m_text->setFocus();
    m_text->selectAll();
}

void FindBar::find(bool back)
{
    const bool found = m_session->find(m_text->text(), back);
    if (!found) {
        m_session->clearSelection();
    }
    m_result->setText(found || m_text->text().isEmpty() ? QString() : i18n("Not found"));
}

void FindBar::close()
{
    hide();
    Q_EMIT closed();
}

/// What was printed last is usually looked for: Enter goes up, Shift+Enter down.
void FindBar::keyPressEvent(QKeyEvent *event)
{
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    switch (event->key()) {
    case Qt::Key_Escape:
        close();
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        find(!shift);
        break;
    case Qt::Key_F3:
        find(shift);
        break;
    default:
        QWidget::keyPressEvent(event);
    }
}
} // namespace tkde::terminal
