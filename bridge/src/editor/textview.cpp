#include "textview.h"

#include "../bridge.h"
#include "options.h"
#include "positions.h"
#include "searchbar.h"

#include <KLocalizedString>

#include <QAction>
#include <QApplication>
#include <QInputDialog>
#include <QMenu>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace tkde::editor
{
namespace
{
struct Theme {
    const char *name;
    QRgb background, text, highlight;
};
// The colours of the syntax are made for a light or a dark background (TextWidget::colorsFor).
constexpr Theme all[] = {{"Breeze Light", 0xffffff, 0x232629, 0x3daee9},        {"Breeze Dark", 0x1b1e20, 0xfcfcfc, 0x3daee9},
                         {"High Contrast Light", 0xffffff, 0x000000, 0x1a4fb0}, {"High Contrast Dark", 0x000000, 0xffffff, 0x82b1ff},
                         {"Solarized Light", 0xfdf6e3, 0x586e75, 0x268bd2},     {"Solarized Dark", 0x002b36, 0xadbcbc, 0x268bd2}};

QPalette paletteOf(const Theme &theme)
{
    QPalette out;
    out.setColor(QPalette::Base, QColor(theme.background));
    out.setColor(QPalette::Text, QColor(theme.text));
    out.setColor(QPalette::Highlight, QColor(theme.highlight));
    return out;
}
} // namespace

TextView::TextView(Bridge &bridge, TextDocument *document)
    : m_bridge(bridge), m_document(document), m_widget(new tdxtext::TextWidget(document)), m_search(new SearchBar(m_widget->view(), this))
{
    document->views.append(this);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(m_widget, 1);
    column->addWidget(m_search);
    setFocusProxy(m_widget);

    text()->setShowMarks(true);
    text()->setSeverityNames({i18nc("a problem in the code", "error"), i18nc("a problem in the code", "warning"),
                              i18nc("a problem in the code", "information"), i18nc("a problem in the code", "hint")});
    applyOptions();
    recolor();
    rename();
    connect(document, &TextDocument::pathChanged, this, &TextView::rename);
    connect(document, &TextDocument::semanticColorsChanged, this, &TextView::recolor);
    connect(m_search, &SearchBar::closed, m_widget, qOverload<>(&QWidget::setFocus));
    connect(m_widget, &tdxtext::TextWidget::contextMenuWanted, this, &TextView::openMenu);
    connect(text(), &tdxtext::TextView::zoom, this, &TextView::zoom);
    addActions();
    connectEvents();
    m_id = bridge.registerObject(this);
}

TextView::~TextView()
{
    m_document->views.removeOne(this);
}

void TextView::emitEvent(const QString &type, const QJsonObject &fields)
{
    m_bridge.emitEvent(type, fields, m_id);
}

/// A screen reader announces the file the view shows, also after a rename or save as.
void TextView::rename()
{
    const QString name = i18nc("accessible name of the text editor, %1 is the file name", "Editor: %1", m_document->name());
    setAccessibleName(name);
    m_widget->setAccessibleName(name);
}

// -------------------------------------------------------------------- events

void TextView::connectEvents()
{
    using View = tdxtext::TextView;
    connect(text(), &View::cursorChanged, this, [this] {
        const tdxtext::Caret now = text()->carets().first();
        const tdxtext::Caret before = std::exchange(m_told, now);
        if (now.cursor != before.cursor) {
            emitEvent(u"editor.cursorMoved"_s, {{u"position"_s, toJson(now.cursor)}});
        }
        if (now.empty() ? !before.empty() : now.first() != before.first() || now.last() != before.last()) {
            emitEvent(u"editor.selectionChanged"_s, {{u"range"_s, now.empty() ? QJsonValue() : toJson(now.first(), now.last())}});
        }
    });
    connect(m_widget, &tdxtext::TextWidget::focusChanged, this,
            [this](bool focused) { emitEvent(u"editor.focusChanged"_s, {{u"focused"_s, focused}}); });
    connect(text(), &View::markClicked, this, [this](int line) { m_document->toggleBreakpoint(line); });
    connect(text(), &View::followed, this, [this](int line, int column) {
        emitEvent(u"editor.definitionRequested"_s, {{u"position"_s, toJson(Position{line, column})}});
    });
    connect(text(), &View::hovered, this, [this](int request, int line, int column) {
        m_hover = request;
        m_hoverAt = {line, column};
        emitEvent(u"editor.hoverRequested"_s, {{u"req"_s, request}, {u"position"_s, toJson(m_hoverAt)}});
    });
    connect(text(), &View::completionWanted, this, [this](int request, int line, int column, int word, const QString &trigger) {
        m_request = request;
        m_labels.clear();
        const Position start{line, word};
        const Position cursor{line, column};
        emitEvent(u"editor.completionRequested"_s, {{u"req"_s, request},
                                                    {u"position"_s, toJson(cursor)},
                                                    {u"word"_s, toJson(start, cursor)},
                                                    {u"wordText"_s, m_document->buffer().text(start, cursor)},
                                                    {u"trigger"_s, trigger}});
    });
    connect(text(), &View::completionAccepted, this,
            [this](const QString &label) { emitEvent(u"editor.completionAccepted"_s, {{u"label"_s, label}}); });
}

void TextView::setCompletion(bool on, const QStringList &triggers, int shortest)
{
    m_completing = on;
    m_labels.clear();
    text()->setCompletion(on, triggers, qMax(1, shortest));
}

bool TextView::setCompletions(int request, const QJsonArray &items, bool incomplete)
{
    if (!text()->setCompletions(request, items, incomplete)) {
        return false;
    }
    m_labels.clear();
    for (const QJsonValue &item : items) {
        m_labels << item["label"_L1].toString();
    }
    return true;
}

// -------------------------------------------------------------------- looks

QStringList TextView::themes()
{
    QStringList names;
    for (const Theme &theme : all) {
        names << QLatin1String(theme.name);
    }
    return names;
}

QString TextView::theme() const
{
    return !m_theme.isEmpty() ? m_theme : palette().color(QPalette::Base).lightness() < 128 ? u"Breeze Dark"_s : u"Breeze Light"_s;
}

bool TextView::setTheme(const QString &name)
{
    if (!name.isEmpty() && !themes().contains(name)) {
        return false;
    }
    m_theme = name;
    recolor();
    return true;
}

void TextView::recolor()
{
    QVariantMap colors;
    for (const Theme &theme : all) {
        if (m_theme == QLatin1String(theme.name)) {
            colors = tdxtext::TextWidget::colorsFor(paletteOf(theme));
        }
    }
    colors.insert(m_document->semanticColors);
    m_widget->setColors(colors);
}

QColor TextView::semanticColor(const QString &type) const
{
    const QColor own = m_document->semanticColors.value(u"semantic."_s + type).value<QColor>();
    const QColor found = own.isValid() ? own : text()->noteColor(type);
    return found.isValid() ? found : text()->noteColor(u"text"_s);
}

void TextView::applyOptions()
{
    const Options &options = Options::current();
    text()->setFontSize(options.fontSize > 0 ? options.fontSize : Options::standardFontSize());
    text()->setWrap(options.wrap);
    text()->setLineNumbers(options.lineNumbers);
    text()->setFolding(options.folding);
    text()->setTabWidth(m_document->indentation() > 0 ? m_document->indentation() : options.tabWidth);
    text()->setProperty("closeBrackets", options.closeBrackets);
    text()->setProperty("useSpaces", m_document->indentation() > 0 || (options.useSpaces && !m_document->usesTabs()));
    text()->setProperty("readOnly", m_document->isReadOnly());
}

void TextView::openOptions()
{
    Options::configure(QApplication::activeWindow());
}

void TextView::zoom(int steps)
{
    Options &options = Options::current();
    const int now = options.fontSize > 0 ? options.fontSize : Options::standardFontSize();
    options.fontSize = steps == 0 ? 0 : qBound(6, now + steps, 72);
    options.write();
}

// -------------------------------------------------------------------- actions

void TextView::addActions()
{
    const auto add = [this](const char *name, const QString &title, const QString &icon, const QList<QKeySequence> &keys, auto &&run) {
        auto *action = new QAction(QIcon::fromTheme(icon), title, this);
        action->setObjectName(QLatin1String(name));
        action->setShortcuts(keys);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(action, &QAction::triggered, this, run);
        addAction(action);
    };
    add("find", i18nc("search in the text", "&Find…"), u"edit-find"_s, {QKeySequence(Qt::CTRL | Qt::Key_F)},
        [this] { m_search->open(false); });
    add("replace", i18nc("search and replace in the text", "&Replace…"), u"edit-find-replace"_s,
        {QKeySequence(Qt::CTRL | Qt::Key_R), QKeySequence(Qt::CTRL | Qt::Key_H)}, [this] { m_search->open(!m_document->isReadOnly()); });
    add("findNext", i18n("Next match"), u"go-down-search"_s, {QKeySequence(Qt::Key_F3)}, [this] { m_search->next(false); });
    add("findPrevious", i18n("Previous match"), u"go-up-search"_s, {QKeySequence(Qt::SHIFT | Qt::Key_F3)},
        [this] { m_search->next(true); });
    add("line", i18n("Go to &Line…"), u"go-jump"_s, {QKeySequence(Qt::CTRL | Qt::Key_G)}, [this] { askLine(); });
    add("larger", i18n("Larger Text"), u"zoom-in"_s,
        QKeySequence::keyBindings(QKeySequence::ZoomIn) << QKeySequence(Qt::CTRL | Qt::Key_Equal), [this] { zoom(1); });
    add("smaller", i18n("Smaller Text"), u"zoom-out"_s, QKeySequence::keyBindings(QKeySequence::ZoomOut), [this] { zoom(-1); });
    add("standardSize", i18n("Standard Text Size"), u"zoom-original"_s, {QKeySequence(Qt::CTRL | Qt::Key_0)}, [this] { zoom(0); });
}

void TextView::openMenu(const QPoint &at)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const bool writable = !m_document->isReadOnly();
    const bool selected = text()->selectedCount() > 0;
    const auto add = [&](const QString &title, const QString &icon, const QString &command, bool on, const QKeySequence &keys = {}) {
        QAction *action = menu->addAction(QIcon::fromTheme(icon), title, this, [this, command] { text()->run(command); });
        action->setShortcut(keys); // only shown; the text takes the key itself
        action->setEnabled(on);
    };
    add(i18n("&Undo"), u"edit-undo"_s, u"undo"_s, writable && text()->canUndo(), QKeySequence::Undo);
    add(i18n("Re&do"), u"edit-redo"_s, u"redo"_s, writable && text()->canRedo(), QKeySequence::Redo);
    menu->addSeparator();
    add(i18n("Cu&t"), u"edit-cut"_s, u"cut"_s, writable && selected, QKeySequence::Cut);
    add(i18n("&Copy"), u"edit-copy"_s, u"copy"_s, selected, QKeySequence::Copy);
    add(i18n("&Paste"), u"edit-paste"_s, u"paste"_s, writable, QKeySequence::Paste);
    add(i18n("Select &All"), u"edit-select-all"_s, u"selectAll"_s, true, QKeySequence::SelectAll);
    menu->addSeparator();
    for (const char *name : {"find", "replace", "line"}) {
        menu->addAction(findChild<QAction *>(QLatin1String(name), Qt::FindDirectChildrenOnly));
    }
    menu->addSeparator();
    add(i18n("Toggle Co&mment"), {}, u"comment"_s, writable && !m_document->language().isPlain(), QKeySequence(Qt::CTRL | Qt::Key_Slash));
    add(i18n("Fold All"), {}, u"foldAll"_s, true);
    add(i18n("Unfold All"), {}, u"unfoldAll"_s, true);
    menu->popup(at);
}

void TextView::askLine()
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setInputMode(QInputDialog::IntInput);
    dialog->setWindowTitle(i18n("Go to Line"));
    dialog->setLabelText(i18n("Line (1 to %1):", text()->lineCount()));
    dialog->setIntRange(1, text()->lineCount());
    dialog->setIntValue(text()->cursorLine());
    connect(dialog, &QInputDialog::intValueSelected, this, [this](int line) { text()->goTo(line); });
    dialog->open();
}
} // namespace tkde::editor
