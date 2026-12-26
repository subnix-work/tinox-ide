// A view of a document: the widget of the TDX text component with a bar to search and replace,
// a context menu, options that the user sets, and the events that tell the logic what happens.
#ifndef TINOXKDE_EDITOR_TEXTVIEW_H
#define TINOXKDE_EDITOR_TEXTVIEW_H

#include "textdocument.h"
#include "widget.h"

#include <QPointer>
#include <QWidget>

namespace tkde
{
class Bridge;
namespace editor
{
class SearchBar;

class TextView : public QWidget
{
    Q_OBJECT
public:
    TextView(Bridge &bridge, TextDocument *document);
    ~TextView() override;

    int64_t id() const { return m_id; }
    TextDocument *document() const { return m_document; }
    tdxtext::TextView *text() const { return m_widget->view(); }

    /// "" follows the colour scheme; false if there is none of this name.
    bool setTheme(const QString &name);
    static QStringList themes();
    /// The theme's name; which of the two Breeze ones it looks like if it follows the colour scheme.
    QString theme() const;
    /// The colour of a semantic token type as this view shows it.
    QColor semanticColor(const QString &type) const;

    void setCompletion(bool on, const QStringList &triggers = {}, int shortest = 2);
    bool isCompletionOn() const { return m_completing; }
    /// Items as language servers send them; false if they come too late.
    bool setCompletions(int request, const QJsonArray &items, bool incomplete);
    int completionRequest() const { return m_request; }
    QStringList completionLabels() const { return m_labels; }

    int hoverRequest() const { return m_hover; }
    tdxtext::Position hoverPosition() const { return m_hoverAt; }

    /// The user's options, and what depends on the document.
    void applyOptions();
    /// The dialog for the options of all views.
    static void openOptions();

    QSize sizeHint() const override { return {640, 480}; }

private:
    void connectEvents();
    void addActions();
    void recolor();
    void rename();
    void openMenu(const QPoint &at);
    void askLine();
    void zoom(int steps);
    void emitEvent(const QString &type, const QJsonObject &fields);

    Bridge &m_bridge;
    int64_t m_id = 0;
    TextDocument *m_document;
    tdxtext::TextWidget *m_widget;
    SearchBar *m_search;
    QString m_theme;

    tdxtext::Caret m_told; // the last cursor and selection that were reported
    bool m_completing = false;
    int m_request = 0;
    QStringList m_labels;
    int m_hover = 0;
    tdxtext::Position m_hoverAt;
};
} // namespace editor
} // namespace tkde

#endif // TINOXKDE_EDITOR_TEXTVIEW_H
