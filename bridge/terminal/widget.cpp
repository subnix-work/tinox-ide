#include "widget.h"

#include <QAccessibleWidget>
#include <QClipboard>
#include <QDropEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMimeData>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QUrl>

namespace tdxterm
{
/// Decides which keys belong to the terminal, and takes files that are dropped.
class TerminalScene : public QQuickWidget
{
    Q_OBJECT
public:
    explicit TerminalScene(TerminalWidget *owner) : QQuickWidget(owner), widget(owner) { setAcceptDrops(true); }
    TerminalWidget *widget;

protected:
    bool focusNextPrevChild(bool) override { return false; } // Tab belongs to the program

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ShortcutOverride) {
            // Accepted: the key comes here instead of starting a shortcut of the window.
            const auto *key = static_cast<QKeyEvent *>(event);
            event->setAccepted(widget->command(key, false) || widget->screen()->wants(key));
            return event->isAccepted();
        }
        return QQuickWidget::event(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (widget->command(event, true)) {
            event->accept();
            return;
        }
        // Not through the window of the scene: it would look for shortcuts a second time.
        QCoreApplication::sendEvent(widget->screen(), event);
    }
    void keyReleaseEvent(QKeyEvent *event) override { QCoreApplication::sendEvent(widget->screen(), event); }

    void dragEnterEvent(QDragEnterEvent *event) override { takes(event) ? event->acceptProposedAction() : event->ignore(); }
    void dragMoveEvent(QDragMoveEvent *event) override { takes(event) ? event->acceptProposedAction() : event->ignore(); }
    void dragLeaveEvent(QDragLeaveEvent *) override {}
    void dropEvent(QDropEvent *event) override
    {
        QStringList words;
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile()) { // a word that a shell takes as it is
                words.append(QLatin1Char('\'') + url.toLocalFile().replace(QLatin1Char('\''), QStringLiteral("'\\''")) + QLatin1Char('\''));
            }
        }
        if (words.isEmpty()) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        widget->pasteText(words.join(QLatin1Char(' ')) + QLatin1Char(' '));
        setFocus();
    }

private:
    bool takes(const QDropEvent *event) const { return widget->session()->alive() && event->mimeData()->hasUrls(); }
};

namespace
{
/// The lines in view for screen readers. It belongs to the scene, because that has the focus.
class TerminalAccess : public QAccessibleWidget, public QAccessibleTextInterface
{
public:
    explicit TerminalAccess(TerminalScene *scene) : QAccessibleWidget(scene, QAccessible::Terminal), m_scene(scene) {}

    void *interface_cast(QAccessible::InterfaceType type) override
    {
        return type == QAccessible::TextInterface ? static_cast<QAccessibleTextInterface *>(this) : QAccessibleWidget::interface_cast(type);
    }
    QString text(QAccessible::Text what) const override
    {
        if (what == QAccessible::Name) {
            return m_scene->widget->accessibleName();
        }
        return what == QAccessible::Value ? all() : QAccessibleWidget::text(what);
    }
    int childCount() const override { return 0; }
    QAccessible::State state() const override
    {
        QAccessible::State state = QAccessibleWidget::state();
        state.multiLine = true;
        state.selectableText = true;
        state.readOnly = !session()->alive();
        return state;
    }

    void selection(int index, int *start, int *end) const override
    {
        const bool there = index == 0 && selectionCount() == 1;
        *start = there ? offset(session()->selectionStart()) : 0;
        *end = there ? offset(session()->selectionEnd()) : 0;
    }
    int selectionCount() const override { return session()->hasSelection() ? 1 : 0; }
    void addSelection(int start, int end) override { setSelection(0, start, end); }
    void removeSelection(int) override { session()->clearSelection(); }
    void setSelection(int, int start, int end) override { session()->select(place(start), place(end), Session::Characters); }
    int cursorPosition() const override
    {
        const QPoint at = session()->cursor();
        return offset({session()->screenTop() + at.y(), at.x()});
    }
    void setCursorPosition(int) override {} // only the program moves it
    QString text(int start, int end) const override { return all().mid(start, end - start); }
    int characterCount() const override { return int(all().size()); }
    QRect characterRect(int at) const override
    {
        const Place where = place(at);
        const QSizeF cell = m_scene->widget->screen()->cell();
        const QPointF corner(where.column * cell.width(), double(where.line - session()->viewTop()) * cell.height());
        return QRect(m_scene->mapToGlobal(corner.toPoint()), cell.toSize());
    }
    int offsetAtPoint(const QPoint &point) const override
    {
        const QPoint here = m_scene->mapFromGlobal(point);
        if (!m_scene->rect().contains(here)) {
            return -1;
        }
        const QSizeF cell = m_scene->widget->screen()->cell();
        return offset({session()->viewTop() + qMin(int(here.y() / cell.height()), session()->rows() - 1), int(here.x() / cell.width())});
    }
    void scrollToSubstring(int, int) override {}
    QString attributes(int, int *start, int *end) const override
    {
        *start = 0;
        *end = characterCount();
        return {};
    }

    QString all() const
    {
        QStringList rows;
        for (int i = 0; i < session()->rows(); ++i) {
            rows.append(row(session()->viewTop() + i));
        }
        return rows.join(QLatin1Char('\n'));
    }

private:
    Session *session() const { return m_scene->widget->session(); }

    /// A line without the empty cells at its end, but at least up to the cursor. columns gets the cell of every letter.
    QString row(qint64 number, std::vector<int> *columns = nullptr) const
    {
        const Line line = session()->line(number);
        const QPoint cursor = session()->cursor();
        const int least = number == session()->screenTop() + cursor.y() ? cursor.x() : 0;
        QString out;
        for (int column = 0; column < qMax(int(line.cells.size()), least); ++column) {
            const Cell cell = column < int(line.cells.size()) ? line.cells[size_t(column)] : Cell{};
            if (cell.width == 0) {
                continue;
            }
            const QString letters = cell.ch == 0 ? QStringLiteral(" ") : session()->text(cell);
            out += letters;
            if (columns) {
                columns->insert(columns->end(), size_t(letters.size()), column);
            }
        }
        return out;
    }
    int offset(Place at) const
    {
        const qint64 top = session()->viewTop();
        int before = 0;
        for (qint64 number = top; number < qMin(at.line, top + session()->rows()); ++number) {
            before += int(row(number).size()) + 1;
        }
        if (at.line < top || at.line >= top + session()->rows()) {
            return at.line < top ? 0 : before - 1;
        }
        std::vector<int> columns;
        row(at.line, &columns);
        return before + int(std::lower_bound(columns.begin(), columns.end(), at.column) - columns.begin());
    }
    Place place(int offset) const
    {
        const qint64 top = session()->viewTop();
        for (qint64 number = top; number < top + session()->rows(); ++number) {
            std::vector<int> columns;
            const int size = int(row(number, &columns).size());
            if (offset <= size) {
                return {number, offset < size ? columns[size_t(qMax(0, offset))] : size == 0 ? 0 : columns.back() + 1};
            }
            offset -= size + 1;
        }
        return {top + session()->rows() - 1, session()->columns()};
    }

    TerminalScene *m_scene;
};

QAccessibleInterface *access(const QString &, QObject *object)
{
    auto *scene = dynamic_cast<TerminalScene *>(object);
    return scene ? new TerminalAccess(scene) : nullptr;
}
} // namespace

TerminalWidget::TerminalWidget(int limit, QWidget *parent)
    : QWidget(parent), m_session(new Session(limit, this)), m_scene(new TerminalScene(this)), m_screen(new Screen), m_bar(new QScrollBar(Qt::Vertical, this))
{
    static const bool known = (QAccessible::installFactory(access), true);
    Q_UNUSED(known)
    auto *line = new QHBoxLayout(this);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(0);
    line->addWidget(m_scene);
    line->addWidget(m_bar);

    QQuickItem *root = m_scene->quickWindow()->contentItem();
    m_screen->setParent(m_scene);
    m_screen->setParentItem(root);
    const auto fit = [this, root] { m_screen->setSize(root->size()); };
    connect(root, &QQuickItem::widthChanged, this, fit);
    connect(root, &QQuickItem::heightChanged, this, fit);
    const QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_screen->setFamily(font.family());
    m_usual = QFontInfo(font).pixelSize();
    m_screen->setPixelSize(m_usual);
    m_screen->setSession(m_session);
    m_screen->setFocus(true);
    setFocusProxy(m_scene);

    m_bar->setMaximum(0);
    m_bar->setFocusPolicy(Qt::NoFocus);
    connect(m_bar, &QScrollBar::valueChanged, this, [this](int value) { m_screen->setOffset(m_screen->above() - value); });
    connect(m_screen, &Screen::viewChanged, this, &TerminalWidget::scrollBar);
    connect(m_screen, &Screen::viewChanged, this, &TerminalWidget::tellReaders);
    connect(m_screen, &Screen::menuWanted, this, [this](qreal x, qreal y) { Q_EMIT contextMenuWanted(m_scene->mapToGlobal(QPointF(x, y).toPoint())); });
    connect(m_screen, &Screen::zoomWanted, this, &TerminalWidget::zoom);
    connect(m_screen, &Screen::pasteWanted, this, [this] { paste(true); });
    connect(m_screen, &Screen::linkChosen, this, &TerminalWidget::linkChosen);
    connect(m_session, &Session::clipboardWanted, this, [](const QString &text) { QGuiApplication::clipboard()->setText(text); });
    recolor();
}

TerminalWidget::~TerminalWidget()
{
    // The session ends first; nobody wants to hear about it any more.
    m_screen->disconnect(this);
    m_screen->setSession(nullptr);
}

/// Keys that programs in a terminal cannot use anyway; the same as in the terminal of TDX.
bool TerminalWidget::command(const QKeyEvent *event, bool run)
{
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    const int key = event->key();
    const auto act = [run](auto what) {
        if (run) {
            what();
        }
        return true;
    };
    if (held == (Qt::ControlModifier | Qt::ShiftModifier)) {
        switch (key) {
        case Qt::Key_C: return act([this] { copy(); });
        case Qt::Key_V: return act([this] { paste(); });
        case Qt::Key_A: return act([this] { selectAll(); });
        case Qt::Key_K: return act([this] { clear(); });
        case Qt::Key_F: return act([this] { Q_EMIT searchWanted(); });
        default: break;
        }
    }
    if (held & Qt::ControlModifier && !(held & Qt::AltModifier)) {
        if (key == Qt::Key_Plus || key == Qt::Key_Equal) {
            return act([this] { zoom(1); });
        }
        if (key == Qt::Key_Minus) {
            return act([this] { zoom(-1); });
        }
        if (key == Qt::Key_0) {
            return act([this] { zoom(0); });
        }
    }
    if (held == Qt::ControlModifier && key == Qt::Key_Insert) {
        return act([this] { copy(); });
    }
    if (held == Qt::ShiftModifier && key == Qt::Key_Insert) {
        return act([this] { paste(); });
    }
    if ((held == Qt::NoModifier && key == Qt::Key_Menu) || (held == Qt::ShiftModifier && key == Qt::Key_F10)) {
        return act([this] {
            const QRectF at = m_screen->inputMethodQuery(Qt::ImCursorRectangle).toRectF();
            Q_EMIT contextMenuWanted(m_scene->mapToGlobal(at.bottomLeft().toPoint()));
        });
    }
    return false;
}

void TerminalWidget::copy()
{
    if (m_session->hasSelection()) {
        QGuiApplication::clipboard()->setText(m_session->selectedText());
    }
}

void TerminalWidget::selectAll() { m_session->select({m_session->oldest(), 0}, {m_session->end() - 1, m_session->columns()}, Session::Characters); }

void TerminalWidget::clear() { m_session->feed("\x1b" "c\x1b[3J"); }

void TerminalWidget::zoom(int steps) { m_screen->setPixelSize(steps == 0 ? m_usual : qBound(6, m_screen->property("pixelSize").toInt() + steps, 60)); }

void TerminalWidget::paste(bool primary)
{
    const QString text = QGuiApplication::clipboard()->text(primary ? QClipboard::Selection : QClipboard::Clipboard);
    const bool lines = text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r'));
    if (lines && !m_session->marksPaste()) {
        Q_EMIT pasteDoubtful(text);
    } else {
        pasteText(text);
    }
}

void TerminalWidget::pasteText(const QString &text)
{
    if (!text.isEmpty()) {
        m_session->scrollTo(0);
        m_session->paste(text);
    }
}

void TerminalWidget::scrollBar()
{
    const QSignalBlocker quiet(m_bar);
    m_bar->setPageStep(qMax(1, m_screen->rows()));
    m_bar->setSingleStep(1);
    m_bar->setMaximum(m_screen->above());
    m_bar->setValue(m_screen->above() - m_screen->offset());
}

/// Screen readers want to know what is new and where the cursor is.
void TerminalWidget::tellReaders()
{
    if (!QAccessible::isActive()) {
        return;
    }
    QAccessibleInterface *access = QAccessible::queryAccessibleInterface(m_scene);
    if (!access || !access->textInterface()) {
        return;
    }
    const QString before = std::exchange(m_told, access->text(QAccessible::Value));
    if (before != m_told) {
        const qsizetype least = qMin(before.size(), m_told.size());
        qsizetype from = 0, after = 0;
        while (from < least && before[from] == m_told[from]) {
            ++from;
        }
        while (after < least - from && before[before.size() - 1 - after] == m_told[m_told.size() - 1 - after]) {
            ++after;
        }
        QAccessibleTextUpdateEvent event(m_scene, int(from), before.mid(from, before.size() - after - from), m_told.mid(from, m_told.size() - after - from));
        QAccessible::updateAccessibility(&event);
    }
    QAccessibleTextCursorEvent event(m_scene, access->textInterface()->cursorPosition());
    QAccessible::updateAccessibility(&event);
}

void TerminalWidget::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange) {
        recolor();
    }
    QWidget::changeEvent(event);
}

void TerminalWidget::setColors(const QVariantMap &colors)
{
    m_colors = colors;
    recolor();
}

void TerminalWidget::recolor()
{
    QVariantMap colors = colorsFor(palette());
    colors.insert(m_colors);
    m_scene->setClearColor(colors.value(QStringLiteral("background")).value<QColor>());
    m_screen->setColors(colors);
}

QVariantMap TerminalWidget::colorsFor(const QPalette &palette)
{
    // As in kit/qml/Theme.qml: "tdx" and "light"
    static constexpr QRgb dark[] = {0x27323a, 0xf07b72, 0x7fcf8a, 0xe8c26a, 0x74a9f7, 0xc59bf0, 0x5fd3bc, 0xc9d4d9, 0x6f858f, 0xff9e95, 0xa5e3ab, 0xf7d98a, 0x9cc4ff, 0xdab8ff, 0x8ff0dd, 0xffffff};
    static constexpr QRgb light[] = {0x1c2429, 0xb3261e, 0x1b6e2b, 0x7d5700, 0x1a56b8, 0x8430a8, 0x0b6e6e, 0x5b6b73, 0x4b5a62, 0xcf3a30, 0x24863a, 0x946800, 0x2f6fd8, 0x9c46c2, 0x148585, 0x2b363c};
    const QColor background = palette.color(QPalette::Base), text = palette.color(QPalette::Text), marked = palette.color(QPalette::Highlight);
    QVariantList colors;
    for (const QRgb one : background.lightness() < 128 ? dark : light) {
        colors.append(QColor(one));
    }
    const auto half = [](int a, int b) { return (a * 11 + b * 9) / 20; };
    const QColor selection(half(background.red(), marked.red()), half(background.green(), marked.green()), half(background.blue(), marked.blue()));
    return {{QStringLiteral("foreground"), text}, {QStringLiteral("background"), background}, {QStringLiteral("cursor"), text}, {QStringLiteral("selection"), selection}, {QStringLiteral("palette"), colors}};
}
} // namespace tdxterm

#include "widget.moc"
