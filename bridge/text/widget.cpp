#include "widget.h"

#include <QAccessibleWidget>
#include <QEvent>
#include <QGridLayout>
#include <QGuiApplication>
#include <QPainter>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyleHints>

namespace tdxtext
{
/// The tab key belongs to the text.
class Scene : public QQuickWidget
{
    Q_OBJECT
public:
    using QQuickWidget::QQuickWidget;
    TextView *view = nullptr;

protected:
    bool focusNextPrevChild(bool) override { return false; }
};

namespace
{
constexpr int steps = 1000000; // of a scroll bar

/// The text for screen readers. It belongs to the scene, because that has the focus.
class TextAccess : public QAccessibleWidget, public QAccessibleTextInterface, public QAccessibleEditableTextInterface
{
public:
    explicit TextAccess(Scene *scene) : QAccessibleWidget(scene, QAccessible::EditableText), m_scene(scene) {}

    void *interface_cast(QAccessible::InterfaceType type) override
    {
        if (type == QAccessible::TextInterface) {
            return static_cast<QAccessibleTextInterface *>(this);
        }
        if (type == QAccessible::EditableTextInterface && !m_scene->view->property("readOnly").toBool()) {
            return static_cast<QAccessibleEditableTextInterface *>(this);
        }
        return QAccessibleWidget::interface_cast(type);
    }
    QString text(QAccessible::Text what) const override
    {
        if (what == QAccessible::Name && m_scene->parentWidget()) {
            return m_scene->parentWidget()->accessibleName();
        }
        return what == QAccessible::Value ? text(0, characterCount()) : QAccessibleWidget::text(what);
    }
    int childCount() const override { return 0; }
    QAccessible::State state() const override
    {
        QAccessible::State state = QAccessibleWidget::state();
        state.multiLine = true;
        state.selectableText = true;
        // not one expression: clang cannot compile a choice between two bit-fields
        if (m_scene->view->property("readOnly").toBool()) {
            state.readOnly = true;
        } else {
            state.editable = true;
        }
        return state;
    }

    void selection(int index, int *start, int *end) const override
    {
        const Caret caret = m_scene->view->carets().value(index);
        *start = index < selectionCount() ? offset(caret.first()) : 0;
        *end = index < selectionCount() ? offset(caret.last()) : 0;
    }
    int selectionCount() const override
    {
        const Carets carets = m_scene->view->carets();
        return int(std::count_if(carets.begin(), carets.end(), [](const Caret &caret) { return !caret.empty(); }));
    }
    void addSelection(int start, int end) override { setSelection(0, start, end); }
    void removeSelection(int) override { setCursorPosition(cursorPosition()); }
    void setSelection(int, int start, int end) override { put({{place(end), place(start)}}); }
    int cursorPosition() const override { return offset(m_scene->view->carets().value(0).cursor); }
    void setCursorPosition(int at) override { put({{place(at), place(at)}}); }

    QString text(int start, int end) const override { return document() && start < end ? document()->buffer().text(place(start), place(end)) : QString(); }
    int characterCount() const override { return document() ? offset(document()->buffer().end()) : 0; }
    /// Lines are asked for all the time; the rest is left to Qt, which reads the whole text for it.
    QString textAtOffset(int at, QAccessible::TextBoundaryType boundary, int *start, int *end) const override
    {
        if (boundary != QAccessible::LineBoundary || !document()) {
            return QAccessibleTextInterface::textAtOffset(at, boundary, start, end);
        }
        const Buffer &buffer = document()->buffer();
        const qsizetype line = place(at < 0 ? cursorPosition() : at).line;
        const Position next = line + 1 < buffer.lineCount() ? Position{line + 1, 0} : buffer.end();
        *start = offset({line, 0});
        *end = offset(next);
        return buffer.text({line, 0}, next);
    }
    QRect characterRect(int at) const override
    {
        const QRectF found = m_scene->view->placeRectangle(place(at));
        const QRectF next = m_scene->view->placeRectangle(place(at + 1));
        const qreal wide = next.isNull() || next.y() != found.y() ? found.height() / 2 : next.x() - found.x();
        return found.isNull() ? QRect() : QRect(m_scene->mapToGlobal(found.topLeft().toPoint()), QSize(qMax(1, int(wide)), int(found.height())));
    }
    int offsetAtPoint(const QPoint &point) const override
    {
        const Position near = m_scene->view->placeAt(m_scene->mapFromGlobal(point)); // the gap between two characters
        const int at = offset(near);
        const QRect after = characterRect(at);
        return near.column > 0 && !after.isNull() && point.x() < after.x() ? at - 1 : at;
    }
    void scrollToSubstring(int start, int) override { m_scene->view->goTo(int(place(start).line) + 1); }
    QString attributes(int, int *start, int *end) const override
    {
        *start = 0;
        *end = characterCount();
        return {};
    }

    void deleteText(int start, int end) override { replaceText(start, end, {}); }
    void insertText(int at, const QString &text) override { replaceText(at, at, text); }
    void replaceText(int start, int end, const QString &text) override
    {
        if (document() && !m_scene->view->property("readOnly").toBool()) {
            document()->begin(m_scene->view->carets());
            const Position last = document()->replace(place(start), place(end), oneKindOfLineEnd(text));
            document()->end(last);
            put({{last, last}});
        }
    }

    int offset(Position at) const { return document() ? int(qMin<qsizetype>(document()->buffer().distance({}, at), INT_MAX)) : 0; }

private:
    Document *document() const { return qobject_cast<Document *>(m_scene->view->documentObject()); }
    void put(const Carets &carets) { m_scene->view->setCarets(carets); }
    Position place(int offset) const
    {
        if (!document() || offset <= 0) {
            return {};
        }
        // Halving is quick enough: a distance is counted by blocks of lines.
        const Buffer &buffer = document()->buffer();
        qsizetype low = 0;
        qsizetype high = buffer.lineCount() - 1;
        while (low < high) {
            const qsizetype middle = (low + high + 1) / 2;
            if (buffer.distance({}, {middle, 0}) <= offset) {
                low = middle;
            } else {
                high = middle - 1;
            }
        }
        return buffer.clamp({low, offset - buffer.distance({}, {low, 0})});
    }

    Scene *m_scene;
};

QAccessibleInterface *access(const QString &, QObject *object)
{
    auto *scene = dynamic_cast<Scene *>(object);
    return scene && scene->view ? new TextAccess(scene) : nullptr;
}

/// The cursors, which blink.
class CursorItem : public QQuickPaintedItem
{
public:
    explicit CursorItem(TextView *view) : QQuickPaintedItem(view), m_view(view)
    {
        setZ(5);
        m_blink.setInterval(qMax(0, QGuiApplication::styleHints()->cursorFlashTime() / 2));
        connect(&m_blink, &QTimer::timeout, this, [this] {
            m_lit = !m_lit;
            update();
        });
        connect(view, &TextView::viewChanged, this, &CursorItem::show);
        connect(view, &TextView::activeFocusChanged, this, &CursorItem::show);
        connect(view, &QQuickItem::widthChanged, this, &CursorItem::fit);
        connect(view, &QQuickItem::heightChanged, this, &CursorItem::fit);
    }
    void paint(QPainter *painter) override
    {
        if (!m_lit || !m_view->hasActiveFocus()) {
            return;
        }
        const QColor colour = m_view->property("colors").toMap().value(QStringLiteral("cursor")).value<QColor>();
        painter->fillRect(m_view->cursorRectangle(), colour);
        for (const QRectF &more : m_view->moreRectangles()) {
            painter->fillRect(more, colour);
        }
    }

private:
    void fit() { setSize(m_view->size()); }
    void show()
    {
        m_lit = true;
        if (m_view->hasActiveFocus() && m_blink.interval() > 0) {
            m_blink.start();
        } else {
            m_blink.stop();
        }
        update();
    }

    TextView *m_view;
    QTimer m_blink;
    bool m_lit = true;
};
} // namespace

TextWidget::TextWidget(Document *document, QWidget *parent)
    : QWidget(parent), m_scene(new Scene(this)), m_view(new TextView), m_overview(new TextOverview), m_down(new QScrollBar(Qt::Vertical, this)), m_across(new QScrollBar(Qt::Horizontal, this))
{
    static const bool known = (QAccessible::installFactory(access), true);
    Q_UNUSED(known)
    static_cast<Scene *>(m_scene)->view = m_view;
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(0);
    grid->addWidget(m_scene, 0, 0);
    grid->addWidget(m_down, 0, 1);
    grid->addWidget(m_across, 1, 0);

    QQuickItem *root = m_scene->quickWindow()->contentItem();
    m_view->setParent(m_scene);
    m_view->setParentItem(root);
    m_overview->setParent(m_scene);
    m_overview->setParentItem(root);
    m_overview->setView(m_view);
    new CursorItem(m_view);
    const auto fit = [this, root] {
        constexpr qreal strip = 6;
        m_view->setSize({root->width() - strip, root->height()});
        m_overview->setPosition({root->width() - strip, 0});
        m_overview->setSize({strip, root->height()});
    };
    connect(root, &QQuickItem::widthChanged, this, fit);
    connect(root, &QQuickItem::heightChanged, this, fit);
    setFocusProxy(m_scene);
    m_view->setFocus(true);

    for (QScrollBar *bar : {m_down, m_across}) {
        bar->setMaximum(0);
        bar->setFocusPolicy(Qt::NoFocus);
    }
    connect(m_down, &QScrollBar::valueChanged, this, [this](int value) { m_view->scrollTo(qreal(value) / steps); });
    connect(m_across, &QScrollBar::valueChanged, this, [this](int value) { m_view->scrollSideways(qreal(value) / steps); });
    connect(m_view, &TextView::viewChanged, this, &TextWidget::scrollBars);
    connect(m_view, &QQuickItem::activeFocusChanged, this, &TextWidget::focusChanged);
    connect(m_view, &TextView::menu, this, [this](qreal x, qreal y) { Q_EMIT contextMenuWanted(m_scene->mapToGlobal(QPointF(x, y).toPoint())); });
    connect(m_view, &TextView::cursorChanged, this, [this] {
        if (QAccessible::isActive()) {
            tellCursor();
        }
    });
    connect(m_view, &TextView::documentChanged, this, &TextWidget::listen);
    recolor();
    setDocument(document);
}

/// Screen readers want to know what is typed and where the cursor is.
void TextWidget::tellCursor()
{
    if (QAccessibleInterface *access = QAccessible::queryAccessibleInterface(m_scene); access && access->textInterface()) {
        QAccessibleTextInterface *text = access->textInterface();
        int start = 0;
        int end = 0;
        text->selection(0, &start, &end);
        QAccessibleTextSelectionEvent event(m_scene, start, end);
        event.setCursorPosition(text->cursorPosition());
        QAccessible::updateAccessibility(&event);
    }
}

void TextWidget::listen()
{
    disconnect(m_edits);
    if (auto *document = qobject_cast<Document *>(m_view->documentObject())) {
        m_edits = connect(document, &Document::edited, this, [this, document](Position from, Position, Position, const QString &text) {
            if (QAccessible::isActive()) {
                const int at = int(document->buffer().distance({}, from));
                QAccessibleTextInsertEvent event(m_scene, at, text);
                QAccessible::updateAccessibility(&event);
            }
        });
    }
}

void TextWidget::scrollBars()
{
    const auto set = [](QScrollBar *bar, qreal position, qreal page) {
        const QSignalBlocker quiet(bar);
        bar->setPageStep(qMax(1, int(page * steps)));
        bar->setSingleStep(qMax(1, int(page * steps / 20)));
        bar->setMaximum(page >= 1 ? 0 : steps - bar->pageStep());
        bar->setValue(int(position * steps));
    };
    set(m_down, m_view->position(), m_view->pageSize());
    set(m_across, m_view->sidePosition(), m_view->sideSize());
    m_across->setVisible(m_view->sideSize() < 1);
}

void TextWidget::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange) {
        recolor();
    }
    QWidget::changeEvent(event);
}

void TextWidget::setColors(const QVariantMap &colors)
{
    m_colors = colors;
    recolor();
}

void TextWidget::recolor()
{
    QVariantMap colors = colorsFor(palette());
    colors.insert(m_colors);
    m_scene->setClearColor(colors.value(QStringLiteral("background")).value<QColor>());
    m_view->setColors(colors);
    m_overview->update();
}

QVariantMap TextWidget::colorsFor(const QPalette &palette)
{
    const QColor background = palette.color(QPalette::Base);
    const QColor text = palette.color(QPalette::Text);
    const bool dark = background.lightness() < 128;
    const auto mix = [](const QColor &a, const QColor &b, double share) {
        return QColor::fromRgbF(float(a.redF() * (1 - share) + b.redF() * share), float(a.greenF() * (1 - share) + b.greenF() * share), float(a.blueF() * (1 - share) + b.blueF() * share));
    };
    QVariantMap out{{QStringLiteral("background"), background}, {QStringLiteral("text"), text}, {QStringLiteral("cursor"), text}, {QStringLiteral("dim"), mix(background, text, 0.55)}, {QStringLiteral("line"), mix(background, text, 0.06)}, {QStringLiteral("popup"), mix(background, text, 0.08)}, {QStringLiteral("selection"), mix(background, palette.color(QPalette::Highlight), 0.45)}};
    struct Named { const char *name; QRgb dark, light; };
    static const Named names[] = {
        {"match", 0x5b4a1e, 0xffe58f}, {"matchMark", 0xd9a93f, 0xb07d00}, {"bracket", 0x3d5f3a, 0xbfe3b9},
        {"comment", 0x8a9ba3, 0x5f6b71}, {"string", 0xa5d6a7, 0x1b6e2b}, {"number", 0xf6c177, 0x8a4b00}, {"keyword", 0x82b1ff, 0x1a4fb0}, {"type", 0x5fd3bc, 0x0b6e5c},
        {"function", 0xe2c08d, 0x6f4b00}, {"key", 0x90caf9, 0x1a5f8f}, {"heading", 0xffab91, 0xa03c14}, {"added", 0xa5d6a7, 0x24863a}, {"removed", 0xff8a80, 0xb3261e},
        {"error", 0xff8a80, 0xb3261e}, {"warning", 0xf6c177, 0x9a5b00}, {"information", 0x90caf9, 0x1a5f8f}, {"hint", 0x8fa3ac, 0x5f6b71},
        {"breakpoint", 0xe05561, 0xc62f3b}, {"stop", 0xf6c177, 0x9a5b00}, {"stopLine", 0x3a3420, 0xfff1c9}, {"bookmark", 0x5fd3bc, 0x0b6e5c}, {"changed", 0x90caf9, 0x2f6fd8}};
    for (const Named &one : names) {
        out.insert(QLatin1String(one.name), QColor(dark ? one.dark : one.light));
    }
    return out;
}
} // namespace tdxtext

#include "widget.moc"
