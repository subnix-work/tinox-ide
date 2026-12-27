// The terminal for programs made with Qt Widgets (Tinox IDE): Screen in a QQuickWidget, with a scroll bar, keys for the
// clipboard and what screen readers need, in the colours of the palette.
#pragma once

#include "screen.h"

#include <QWidget>

class QQuickWidget;
class QScrollBar;

namespace tdxterm
{
class TerminalWidget : public QWidget
{
    Q_OBJECT
public:
    /// limit: how many lines are kept that have scrolled away
    explicit TerminalWidget(int limit = 10000, QWidget *parent = nullptr);
    ~TerminalWidget() override;

    /// The program, its text, selection and search
    Session *session() const { return m_session; }
    /// Font, cursor and colours
    Screen *screen() const { return m_screen; }

    /// Colours that replace those made from the palette; the names are in Screen::colors.
    void setColors(const QVariantMap &colors);
    static QVariantMap colorsFor(const QPalette &palette);

    void copy();
    void selectAll();
    void clear();
    /// By steps of one pixel; 0 goes back to the size it had first.
    void zoom(int steps);
    /// Text that would run line by line at once is not pasted but reported with pasteDoubtful().
    void paste(bool primary = false);
    /// Pastes in any case.
    void pasteText(const QString &text);

    QSize sizeHint() const override { return {640, 320}; }

Q_SIGNALS:
    void contextMenuWanted(const QPoint &globalPosition);
    void pasteDoubtful(const QString &text);
    /// Ctrl and a click; programs can print any address, so look at it before opening it.
    void linkChosen(const QString &url);
    /// Ctrl+Shift+F
    void searchWanted();

protected:
    void changeEvent(QEvent *event) override;

private:
    friend class TerminalScene;
    bool command(const QKeyEvent *event, bool run);
    void recolor();
    void scrollBar();
    void tellReaders();

    Session *m_session;
    class TerminalScene *m_scene;
    Screen *m_screen;
    QScrollBar *m_bar;
    QVariantMap m_colors;
    QString m_told;
    int m_usual = 0;
};
} // namespace tdxterm
