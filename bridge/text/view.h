// Draws a Document in Qt Quick and lets the user edit it. Only visible lines are laid out.
// view.cpp: options, layout, folding, painting; carets.cpp: cursors; editing.cpp; input.cpp; search.cpp;
// assist.cpp: completion, tips, signs beside the text.
#pragma once

#include "assist.h"
#include "document.h"

#include <QPointer>
#include <QQuickPaintedItem>
#include <QRegularExpression>
#include <QTextLayout>
#include <QTimer>
#include <QVariantMap>

#include <QElapsedTimer>

#include <atomic>
#include <functional>
#include <memory>

namespace tdxtext
{
/// Longer lines are shown up to here only: laying out millions of characters would block the window.
constexpr qsizetype longest = 20000;
QString oneKindOfLineEnd(QString text);

class TextView : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(QObject *document READ documentObject WRITE setDocumentObject NOTIFY documentChanged)
    Q_PROPERTY(int fontSize MEMBER m_fontSize WRITE setFontSize NOTIFY optionsChanged)
    Q_PROPERTY(bool wrap MEMBER m_wrap WRITE setWrap NOTIFY optionsChanged)
    Q_PROPERTY(bool lineNumbers MEMBER m_numbers WRITE setLineNumbers NOTIFY optionsChanged)
    /// Lines can be folded; arrows beside the text show where.
    Q_PROPERTY(bool folding MEMBER m_folding WRITE setFolding NOTIFY optionsChanged)
    /// Typing an opening bracket or a quote adds the closing one.
    Q_PROPERTY(bool closeBrackets MEMBER m_closeBrackets NOTIFY optionsChanged)
    Q_PROPERTY(bool readOnly MEMBER m_readOnly NOTIFY optionsChanged)
    /// Room for signs beside the text even if there are none.
    Q_PROPERTY(bool showMarks MEMBER m_showMarks WRITE setShowMarks NOTIFY optionsChanged)
    /// Ctrl+Space offers the words of the text, unless setCompletion() leaves this to others.
    Q_PROPERTY(bool wordCompletion MEMBER m_wordCompletion NOTIFY optionsChanged)
    /// What is chosen in the list of completions; empty if there is none.
    Q_PROPERTY(QString completion READ completion NOTIFY completionChanged)
    /// The text of the tip that is shown.
    Q_PROPERTY(QString tip READ tip NOTIFY tipChanged)
    Q_PROPERTY(int tabWidth MEMBER m_tabWidth WRITE setTabWidth NOTIFY optionsChanged)
    /// The tab key inserts spaces.
    Q_PROPERTY(bool useSpaces MEMBER m_useSpaces NOTIFY optionsChanged)
    /// Colours: background, text, dim, line, selection, match, bracket, matchMark, popup, error, warning, information, hint, breakpoint, stop, stopLine,
    /// bookmark, changed, inlineHint and the names of the styles.
    Q_PROPERTY(QVariantMap colors MEMBER m_colors WRITE setColors NOTIFY optionsChanged)

    Q_PROPERTY(int cursorLine READ cursorLine NOTIFY cursorChanged)
    Q_PROPERTY(int cursorColumn READ cursorColumn NOTIFY cursorChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY cursorChanged)
    Q_PROPERTY(QRectF cursorRectangle READ cursorRectangle NOTIFY viewChanged)
    /// Where further cursors are.
    Q_PROPERTY(QList<QRectF> moreRectangles READ moreRectangles NOTIFY viewChanged)
    Q_PROPERTY(int cursorCount READ cursorCount NOTIFY cursorChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY stateChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY stateChanged)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY viewChanged)

    /// Scrolling, as fractions of the text.
    Q_PROPERTY(qreal position READ position NOTIFY viewChanged)
    Q_PROPERTY(qreal pageSize READ pageSize NOTIFY viewChanged)
    Q_PROPERTY(qreal sidePosition READ sidePosition NOTIFY viewChanged)
    Q_PROPERTY(qreal sideSize READ sideSize NOTIFY viewChanged)

    /// {text, regex, matchCase, words}; matches are marked.
    Q_PROPERTY(QVariantMap search MEMBER m_search WRITE setSearch NOTIFY searchChanged)
    Q_PROPERTY(QString searchError READ searchError NOTIFY searchChanged)
    /// Number of matches, -1 while they are being counted.
    Q_PROPERTY(int matches MEMBER m_matches NOTIFY matchesChanged)

public:
    explicit TextView(QQuickItem *parent = nullptr);
    ~TextView() override;

    QObject *documentObject() const { return m_document; }
    void setDocumentObject(QObject *object);
    void setFontSize(int size);
    void setWrap(bool on);
    void setLineNumbers(bool on);
    void setFolding(bool on);
    void setTabWidth(int width);
    void setShowMarks(bool on);
    void setColors(const QVariantMap &colors);
    void setSearch(const QVariantMap &search);
    /// The colour of a name in Notes::setColors(); invalid if the text keeps its own.
    QColor noteColor(const QString &name) const;

    int cursorLine() const { return int(m_cursor.line) + 1; }
    int cursorColumn() const;
    int selectedCount() const;
    QRectF cursorRectangle() const { return m_cursorRectangle; }
    QList<QRectF> moreRectangles() const { return m_moreRectangles; }
    int cursorCount() const { return int(m_more.size()) + 1; }
    bool canUndo() const { return m_document && m_document->canUndo(); }
    bool canRedo() const { return m_document && m_document->canRedo(); }
    int lineCount() const { return m_document ? int(m_document->buffer().lineCount()) : 0; }
    qreal position() const;
    qreal pageSize() const;
    qreal sidePosition() const;
    qreal sideSize() const;
    QString searchError() const { return m_searchError; }

    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void cut();
    Q_INVOKABLE void copy();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void goTo(int line);
    Q_INVOKABLE void scrollTo(qreal position);
    Q_INVOKABLE void scrollSideways(qreal position);
    /// The selected text if it lies in one line, for the search field.
    Q_INVOKABLE QString selectedWords() const;
    /// Selects the next match; `stay` also takes one that begins where the selection does. False if there is none.
    Q_INVOKABLE bool find(bool backwards, bool stay = false);
    /// Replaces the selection if it is a match, and goes to the next one.
    Q_INVOKABLE bool replace(const QString &with);
    /// Returns the number of replacements.
    Q_INVOKABLE int replaceAll(const QString &with);

    /// Folds what belongs to a line (from 1), or unfolds it.
    Q_INVOKABLE void fold(int line);
    Q_INVOKABLE void foldAll();
    Q_INVOKABLE void unfoldAll();
    /// Carries out a command by name (docs/TEXT.md); false if there is none of this name.
    Q_INVOKABLE bool run(const QString &command);

    /// The main cursor comes first.
    Carets carets() const;
    void setCarets(const Carets &carets, bool showIt = true);

    /// Asks for completions while words of at least `shortest` letters or one of the triggers are typed.
    void setCompletion(bool on, const QStringList &triggers = {}, int shortest = 2);
    /// The answer to completionWanted(): CompletionItems as language servers send them. False if it comes too late.
    bool setCompletions(int request, const QJsonArray &items, bool incomplete = false);
    Q_INVOKABLE void acceptCompletion();
    /// Takes a certain one of completions().
    bool acceptCompletion(int index);
    bool isCompleting() const;
    /// The labels in the list, best first.
    QStringList completions() const;
    QString completion() const;

    /// The answer to hovered(), as HTML (see markup()). False if it comes too late.
    bool showHover(int request, const QString &html);
    /// Stays above the cursor until it leaves the line; empty: hides it.
    void showSignature(const QString &html);
    /// A tip at any place; false if that is not in sight.
    bool showTipAt(Position at, const QString &html);
    void hideTip();
    QString tip() const;
    /// What the tip says about the diagnostics at a place, as HTML.
    QString problemsAt(Position at) const { return m_document ? problems(m_document->notes().diagnosticsAt(at)) : QString(); }
    /// Words for error, warning, information and hint, so that not only the colour tells them apart.
    void setSeverityNames(const QStringList &names) { m_severities = names; }

    /// Where a place is in the view; null if it is not in sight.
    QRectF placeRectangle(Position place) const;
    Position placeAt(QPointF point) const { return m_document ? at(point) : Position(); }

    /// What an overview shows: how far down in the text, and the colour.
    QList<QPair<qreal, QColor>> overview() const;

    void paint(QPainter *painter) override;

Q_SIGNALS:
    void documentChanged();
    void optionsChanged();
    void cursorChanged();
    void stateChanged();
    void viewChanged();
    void searchChanged();
    void matchesChanged();
    void zoom(int steps);
    void menu(qreal x, qreal y);
    /// Ctrl+click on a place (from 0; `column` in UTF-16 units).
    void followed(int line, int column);
    /// The mouse rests on a place, or the user asks about the one at the cursor.
    void hovered(int request, int line, int column);
    /// A click beside a line (from 0), where breakpoints are.
    void markClicked(int line);
    /// `word` is the column where the word at the cursor begins; `trigger`: user, automatic, again.
    void completionWanted(int request, int line, int column, int word, const QString &trigger);
    void completionAccepted(const QString &label);
    void completionChanged();
    void tipChanged();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    void geometryChange(const QRectF &now, const QRectF &before) override;

private:
    struct Laid { std::unique_ptr<QTextLayout> layout; int rows = 1; bool folds = false; };
    enum class Unit { Character, Word, Line, Block };
    struct Extra : Caret { qreal goal = -1; };
    /// Hidden lines, and how many are hidden before them.
    struct Hidden { qsizetype first, last, before; };
    /// What a cursor does to the text; it then stands before the last `tail` units of the new text.
    /// If it `wraps`, the text stays selected except for its first and last unit.
    struct Change { Position from, to; QString text; qsizetype tail = 0; bool wraps = false; };
    struct Lines { qsizetype first, last; };

    const Buffer &buffer() const { return m_document->buffer(); }
    const Laid &laid(qsizetype line) const;
    qreal height(qsizetype line) const { return m_wrap ? laid(line).rows * m_row : m_row; }
    qsizetype hinted(qsizetype line, qsizetype column) const;
    qsizetype shown(qsizetype line, qsizetype column) const;
    qsizetype unshown(qsizetype line, qsizetype column) const;
    qreal margin() const;
    qreal textLeft() const { return margin() - m_left; }
    QColor color(const char *name, const char *otherwise = nullptr) const;
    void relayout();
    void measure();
    void settle();
    void scrollBy(qreal pixels);
    void reveal(bool centre = false);
    Position at(QPointF point) const;
    qsizetype lineAt(qreal y, qreal *top) const;
    QRectF rectangle(Position place, bool main) const;
    QRectF foldBox(qsizetype line, qreal y) const;
    void paintSelection(QPainter *painter, qsizetype line, qreal y, const Caret &caret, QList<QTextLayout::FormatRange> &marks) const;
    void paintArrow(QPainter *painter, qreal y, bool folded) const;

    enum class Tip { None, Documentation, Hover, Signature };
    Position wordStart() const;
    bool inWord() const;
    void askCompletion(const QString &trigger);
    QList<Completion> words() const;
    void openList();
    void filterList();
    void choose(int index);
    void closeList();
    void suggest();
    void insertAt(const Range &word, const Snippet &snippet);
    bool nextField(bool forward);
    void leaveFields();
    bool assistKey(QKeyEvent *event);
    void assistMoved();
    QString problems(const QList<Diagnostic> &list) const;
    void hoverAt(Position at, bool byMouse);
    void rest();
    void showTip(const QString &html, Tip kind);
    void placePopups();
    void paintSurface(QPainter *painter, const Popup *popup) const;
    void paintList(QPainter *painter) const;
    void decorate(qsizetype line, qsizetype size, QList<QTextLayout::FormatRange> &formats) const;
    qreal marksWidth() const;
    void paintMarks(QPainter *painter, qsizetype line, qreal y, qreal tall, const QHash<qsizetype, Severity> &worst) const;
    QList<Position> bookmarks() const;
    void nextProblem(bool forward);
    void nextMark(const QList<Position> &places, bool forward);

    void hide();
    void show(qsizetype line);
    void climb();
    qsizetype foldNear(qsizetype line) const;
    const Hidden *hiddenNear(qsizetype line) const;
    bool isHidden(qsizetype line) const;
    qsizetype next(qsizetype line) const;
    qsizetype previous(qsizetype line) const;
    qsizetype shownLine(qsizetype line) const;
    qsizetype hiddenBefore(qsizetype line) const;
    qsizetype shownCount() const;
    qsizetype shownAt(qsizetype index) const;

    Position first() const { return qMin(m_cursor, m_anchor); }
    Position last() const { return qMax(m_cursor, m_anchor); }
    void moveTo(Position to, bool select, bool keepGoal = false);
    void moveEach(bool select, const std::function<Position(const Caret &, qreal &goal)> &to, bool keepGoal = false);
    void moveRows(int rows, bool select);
    Position rows(Position from, int rows, qreal &goal) const;
    void select(Position from, Position to);
    void arrived();
    void unite();
    void restore(Position cursor, Position anchor, const Carets &more);
    Carets more() const;
    void follow(Position from, Position to, Position end);
    void toggleCaret(Position place);
    void addCaret(int rows);
    void selectBlock(QPointF to);
    void nextMatch();
    void allMatches();
    QString selectedText() const;
    Position step(Position from, bool forward) const;
    Position stepWord(Position from, bool forward) const;
    void word(Position at, Position &from, Position &to) const;
    void grow(Position to);
    bool edit(Position from, Position to, const QString &text);
    /// Changes the text at every cursor; `changes` has one for each, in the order of carets().
    void apply(QList<Change> changes, bool typing = false);
    void eachCaret(const std::function<Change(const Caret &)> &change, bool typing = false);
    void insertText(const QString &text, bool typing);
    void type(const QString &text);
    Change typed(const Caret &caret, QChar c);
    Change newLine(const Caret &caret);
    Change tab(const Caret &caret) const;
    Change backspace(const Caret &caret, bool word) const;
    /// Edits that leave the cursors where they are in the text.
    void around(const std::function<void(const std::function<void(Position, Position, const QString &)> &)> &work);
    QList<Lines> touched() const;
    void indent(bool more);
    void comment();
    void moveLines(bool up);
    void duplicate();
    void deleteLines();
    void joinLines();
    void changeCase(bool upper);
    bool commandKey(QKeyEvent *event);
    bool editKey(QKeyEvent *event);
    bool moveKey(QKeyEvent *event);
    void paste(bool primary);
    void keep();
    void count();
    QString expand(const QString &with, const QRegularExpressionMatch &match) const;

    QPointer<Document> m_document;
    Position m_cursor, m_anchor;
    QList<Extra> m_more;
    QList<QRectF> m_moreRectangles;
    bool m_editing = false; // the cursors are taken care of
    Ranges m_folds;
    QList<Hidden> m_hidden;
    Position m_from, m_to; // what a double or triple click has selected
    Unit m_unit = Unit::Character;
    bool m_dragging = false;
    QPointF m_mouse;
    qreal m_blockX = 0;
    QTimer m_drag;
    QElapsedTimer m_clicks;
    QPointF m_clickedAt;
    qreal m_goal = -1;

    qsizetype m_top = 0; // first visible line, and how much of it is above the view
    qreal m_offset = 0;
    qreal m_left = 0;
    qreal m_zoomed = 0; // rest of a zoom step of the wheel
    mutable qreal m_widest = 0;

    int m_fontSize = 14;
    bool m_wrap = true;
    bool m_numbers = true;
    bool m_folding = false;
    bool m_closeBrackets = false;
    int m_tabWidth = 4;
    bool m_useSpaces = true;
    QVariantMap m_colors;
    QFont m_font;
    qreal m_row = 18;
    qreal m_digit = 8;
    qreal m_ascent = 14;
    mutable QHash<qsizetype, std::shared_ptr<Laid>> m_laid;
    QRectF m_cursorRectangle;

    bool m_readOnly = false;
    bool m_showMarks = false;
    bool m_wordCompletion = false;
    bool m_completing = false;
    QStringList m_triggers;
    int m_shortest = 2;
    int m_request = 0;
    bool m_pending = false;
    QElapsedTimer m_asked;
    Position m_askedAt; // the cursor then
    Position m_itemsAt; // and when the list was made
    Position m_wordAt;
    bool m_incomplete = false;
    QList<Completion> m_items;
    QList<qsizetype> m_fitting; // those that fit to what is typed, best first
    int m_chosen = 0;
    int m_listTop = 0;
    Popup *m_list = nullptr;
    QList<Range> m_fields; // of a snippet
    int m_field = -1;

    Popup *m_tip = nullptr;
    QTextDocument *m_tipText = nullptr;
    Tip m_tipKind = Tip::None;
    bool m_byMouse = false; // the tip goes when the mouse does
    Position m_tipAt;
    qreal m_tipTop = 0;
    QTimer m_rest;
    QPointF m_pointer;
    int m_hover = 0;
    Position m_hoverAt;
    QString m_hoverText;
    QStringList m_severities;

    QString m_preedit;
    int m_preeditCursor = 0;
    QList<QTextLayout::FormatRange> m_preeditFormats;

    QVariantMap m_search;
    QRegularExpression m_pattern; // empty: no search
    QString m_searchError;
    int m_matches = 0;
    QList<qsizetype> m_found; // lines with matches
    QTimer m_count;
    std::shared_ptr<std::atomic_bool> m_counting;
};

/// Beside the scroll bar: where in the text the cursors, the matches and the marks are.
class TextOverview : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(tdxtext::TextView *view READ view WRITE setView NOTIFY viewChanged)
public:
    explicit TextOverview(QQuickItem *parent = nullptr);
    TextView *view() const { return m_view; }
    void setView(TextView *view);
    void paint(QPainter *painter) override;

Q_SIGNALS:
    void viewChanged();

private:
    QPointer<TextView> m_view;
};
} // namespace tdxtext
