#include "searchbar.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
QToolButton *button(const QString &text, const QString &icon, const QString &tip = {})
{
    auto *out = new QToolButton;
    out->setText(text);
    out->setIcon(QIcon::fromTheme(icon));
    out->setToolButtonStyle(out->icon().isNull() || tip.isEmpty() ? Qt::ToolButtonTextOnly : Qt::ToolButtonIconOnly);
    out->setAutoRaise(true);
    out->setToolTip(tip);
    out->setAccessibleName(text);
    out->setFocusPolicy(Qt::TabFocus);
    return out;
}
} // namespace

SearchBar::SearchBar(tdxtext::TextView *text, QWidget *parent)
    : QWidget(parent), m_text(text), m_find(new QLineEdit), m_with(new QLineEdit), m_count(new QLabel),
      m_case(new QCheckBox(i18n("Match case"))), m_words(new QCheckBox(i18n("Whole words"))),
      m_regex(new QCheckBox(i18n("Regular expression")))
{
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(6, 4, 6, 4);
    grid->setSpacing(4);
    const auto row = [](std::initializer_list<QWidget *> widgets) {
        auto *line = new QHBoxLayout;
        line->setSpacing(4);
        for (QWidget *widget : widgets) {
            line->addWidget(widget);
        }
        return line;
    };
    auto *previous = button(i18n("Previous match"), u"go-up-search"_s, i18n("Previous match (Shift+F3)"));
    auto *following = button(i18n("Next match"), u"go-down-search"_s, i18n("Next match (F3)"));
    auto *leave = button(i18n("Close the search bar"), u"dialog-close"_s, i18n("Close (Esc)"));
    auto *one = button(i18n("Replace"), {});
    auto *all = button(i18n("Replace All"), {});
    m_find->setPlaceholderText(i18n("Find"));
    m_find->setAccessibleName(i18n("Find"));
    m_find->setClearButtonEnabled(true);
    m_find->setMinimumWidth(130); // not less than a word, however narrow the view
    m_with->setPlaceholderText(i18n("Replace with"));
    m_with->setAccessibleName(i18n("Replace with"));

    grid->addWidget(m_find, 0, 0);
    grid->addLayout(row({previous, following, m_count}), 0, 1);
    grid->addLayout(row({m_case, m_words, m_regex}), 0, 2);
    grid->addWidget(leave, 0, 3);
    grid->addWidget(m_with, 1, 0);
    grid->addLayout(row({one, all}), 1, 1, Qt::AlignLeft);
    grid->setColumnStretch(0, 1);
    m_replaceParts = {m_with, one, all};

    connect(m_find, &QLineEdit::textChanged, this, [this] {
        search();
        m_text->find(false, true);
    });
    for (QCheckBox *box : {m_case, m_words, m_regex}) {
        connect(box, &QCheckBox::toggled, this, &SearchBar::search);
    }
    connect(previous, &QToolButton::clicked, this, [this] { next(true); });
    connect(following, &QToolButton::clicked, this, [this] { next(false); });
    connect(leave, &QToolButton::clicked, this, &SearchBar::close);
    connect(one, &QToolButton::clicked, this, [this] { m_text->replace(m_with->text()); });
    connect(all, &QToolButton::clicked, this, [this] {
        const int count = m_text->replaceAll(m_with->text());
        m_count->setText(i18np("1 replacement", "%1 replacements", count));
    });
    connect(m_text, &tdxtext::TextView::matchesChanged, this, &SearchBar::showCount);
    connect(m_text, &tdxtext::TextView::searchChanged, this, &SearchBar::showCount);
    hide();
}

void SearchBar::open(bool replacing)
{
    const QString selected = m_text->selectedWords();
    setReplacing(replacing);
    show();
    if (!selected.isEmpty()) {
        m_find->setText(selected);
    }
    search();
    m_find->selectAll();
    m_find->setFocus();
}

void SearchBar::setReplacing(bool on)
{
    for (QWidget *part : std::as_const(m_replaceParts)) {
        part->setVisible(on);
    }
}

void SearchBar::next(bool backwards)
{
    if (m_find->text().isEmpty()) {
        open(false);
        return;
    }
    search(); // it may have been closed
    m_text->find(backwards);
}

void SearchBar::close()
{
    hide();
    m_text->setSearch({});
    Q_EMIT closed();
}

void SearchBar::search()
{
    const QVariantMap wanted{{u"text"_s, m_find->text()},
                             {u"regex"_s, m_regex->isChecked()},
                             {u"matchCase"_s, m_case->isChecked()},
                             {u"words"_s, m_words->isChecked()}};
    if (m_text->property("search").toMap() != wanted) {
        m_text->setSearch(wanted);
    }
}

void SearchBar::showCount()
{
    const int count = m_text->property("matches").toInt();
    const bool searching = !m_find->text().isEmpty();
    m_count->setText(!m_text->searchError().isEmpty() ? m_text->searchError()
                     : !searching || count < 0        ? QString()
                     : count == 0                     ? i18n("Not found")
                                                      : i18np("1 match", "%1 matches", count));
}

void SearchBar::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_with->hasFocus()) {
            m_text->replace(m_with->text());
        } else {
            next(event->modifiers().testFlag(Qt::ShiftModifier));
        }
    } else {
        QWidget::keyPressEvent(event);
    }
}
} // namespace tkde::editor
