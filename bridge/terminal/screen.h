// Shows a terminal: a single item that draws all cells, and takes keys and the pointer.
#pragma once

#include "session.h"

#include <QBasicTimer>
#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QRawFont>

#include <array>

class QKeyEvent;

namespace tdxterm
{
/// What programs are told when they ask for a colour: "rgb:rrrr/gggg/bbbb"
QByteArray colorAnswer(const QColor &color);

class Screen : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QString family MEMBER m_family WRITE setFamily NOTIFY lookChanged)
    Q_PROPERTY(int pixelSize MEMBER m_pixelSize WRITE setPixelSize NOTIFY lookChanged)
    /// foreground, background, cursor, selection, and palette with 16 colours
    Q_PROPERTY(QVariantMap colors MEMBER m_colors WRITE setColors NOTIFY lookChanged)
    /// "block", "underline" or "bar", unless the program chooses one
    Q_PROPERTY(QString cursorShape MEMBER m_shape WRITE setCursorShape NOTIFY lookChanged)
    Q_PROPERTY(bool cursorBlinks MEMBER m_blinks WRITE setCursorBlinks NOTIFY lookChanged)
    /// Lines above the screen, and how many of them the view has been moved up by
    Q_PROPERTY(int above READ above NOTIFY viewChanged)
    Q_PROPERTY(int offset READ offset WRITE setOffset NOTIFY viewChanged)
    Q_PROPERTY(int rows READ rows NOTIFY viewChanged)
    Q_PROPERTY(int columns READ columns NOTIFY viewChanged)
    Q_PROPERTY(bool selected READ selected NOTIFY viewChanged)
    /// The line with the cursor, for screen readers
    Q_PROPERTY(QString line READ line NOTIFY viewChanged)
    /// Smallest useful size, and that of one cell
    Q_PROPERTY(QSizeF cell READ cell NOTIFY lookChanged)
public:
    explicit Screen(QQuickItem *parent = nullptr);
    ~Screen() override;

    Session *session() const { return m_session; }
    void setSession(Session *session);
    /// Whether the program can do something with this key, so that it is not for a shortcut of the window. Combinations that
    /// terminals do not know, and function keys unless the program uses the whole screen, are left to the window.
    bool wants(const QKeyEvent *event) const;
    void setFamily(const QString &family);
    void setPixelSize(int size);
    void setColors(const QVariantMap &colors);
    void setCursorShape(const QString &shape);
    void setCursorBlinks(bool blinks);
    int above() const { return m_session && !m_session->alternate() ? int(m_session->screenTop() - m_session->oldest()) : 0; }
    int offset() const { return m_session ? m_session->offset() : 0; }
    void setOffset(int offset);
    int rows() const { return m_session ? m_session->rows() : 0; }
    int columns() const { return m_session ? m_session->columns() : 0; }
    bool selected() const { return m_session && m_session->hasSelection(); }
    QString line() const;
    QSizeF cell() const { return QSizeF(m_cell) / m_ratio; }
    Q_INVOKABLE void scrollLines(int lines) { setOffset(offset() + lines); }

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

    /// One line as it is drawn; equal ones look the same.
    struct Look {
        std::vector<Cell> cells;
        int selectedFrom = 0, selectedTo = 0;
        int linkFrom = 0, linkTo = 0;
        int cursor = -1;
        int cursorShape = 0; // 1 block, 2 underline, 3 bar, 4 frame
        QString preedit;
        int columns = 0;
        bool reversed = false; // foreground and background of the whole screen
        bool operator==(const Look &) const = default;
    };
    struct Row {
        Look look;
        QImage image;
    };

Q_SIGNALS:
    void lookChanged();
    void viewChanged();
    void menuWanted(qreal x, qreal y);
    /// The middle button: the selected text of any window
    void pasteWanted();
    /// Ctrl and a click
    void linkChosen(const QString &url);
    /// As many cells as fit, also without a terminal
    void fits(int columns, int rows);
    void colored(const QColor &foreground, const QColor &background);
    /// Ctrl and the wheel
    void zoomWanted(int steps);

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;
    void updatePolish() override;
    void geometryChange(const QRectF &now, const QRectF &before) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void componentComplete() override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseUngrabEvent() override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void timerEvent(QTimerEvent *event) override;

private:
    void answerColors();
    void changedText();
    void refont();
    void relook();
    void measure();
    void restartBlinking();
    bool blinks() const;
    int shape() const;
    void typed(const QByteArray &bytes);
    bool reports(Qt::KeyboardModifiers modifiers) const;
    QPoint cellAt(QPointF point) const;
    Place placeAt(QPointF point, bool between) const;
    void extend(QPointF point);
    void hover(QPointF point, Qt::KeyboardModifiers modifiers);

    QColor color(Color color, bool foreground) const;
    QImage draw(const Look &look) const;
    void drawCell(QPainter &painter, const Cell &cell, const QRect &where, const QColor &color) const;
    bool drawBox(QPainter &painter, quint32 ch, const QRect &where, const QColor &color) const;

    QPointer<Session> m_session;
    QString m_family = QStringLiteral("monospace");
    int m_pixelSize = 14;
    QVariantMap m_colors;
    QString m_shape = QStringLiteral("block");
    bool m_blinks = true;

    // In pixels of the screen
    double m_ratio = 1;
    QSize m_cell{8, 16};
    int m_ascent = 12, m_stroke = 1;
    std::array<QFont, 4> m_fonts; // plain, bold, italic, both
    std::array<QRawFont, 4> m_raw;
    std::array<QColor, 256> m_palette;
    QColor m_foreground, m_background, m_cursorColor, m_selection;

    std::vector<std::shared_ptr<Row>> m_rows;
    QPointF m_shift; // onto whole pixels
    bool m_dark = false; // the cursor blinks and is off now
    QBasicTimer m_blink, m_drag;
    QString m_preedit;

    bool m_selecting = false;
    Qt::MouseButtons m_reported;
    Session::Unit m_unit = Session::Characters;
    Place m_anchor;
    QPointF m_pointer, m_clicked;
    int m_clicks = 0;
    QElapsedTimer m_lastClick;
    Session::Link m_link;
    double m_wheel = 0, m_sideways = 0;
};
} // namespace tdxterm
