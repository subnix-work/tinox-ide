// The view for programs made with Qt Widgets (Tinox IDE): TextView in a QQuickWidget, with a cursor, scroll bars,
// an overview and what screen readers need, in the colours of the palette.
#pragma once

#include "view.h"

#include <QWidget>

class QQuickWidget;
class QScrollBar;

namespace tdxtext
{
class TextWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TextWidget(Document *document = nullptr, QWidget *parent = nullptr);

    /// Everything else is up to the view: cursors, options, commands, completion, tips.
    TextView *view() const { return m_view; }
    void setDocument(Document *document) { m_view->setDocumentObject(document); }

    /// Colours that replace those made from the palette; the names are in TextView::colors and Style.
    void setColors(const QVariantMap &colors);
    /// Colours for a light or a dark palette.
    static QVariantMap colorsFor(const QPalette &palette);

    QSize sizeHint() const override { return {640, 480}; }

Q_SIGNALS:
    void focusChanged(bool focused);
    void contextMenuWanted(const QPoint &globalPosition);

protected:
    void changeEvent(QEvent *event) override;

private:
    void recolor();
    void scrollBars();
    void tellCursor();
    void listen();

    QQuickWidget *m_scene;
    TextView *m_view;
    TextOverview *m_overview;
    QScrollBar *m_down;
    QScrollBar *m_across;
    QVariantMap m_colors;
    QMetaObject::Connection m_edits;
};
} // namespace tdxtext
