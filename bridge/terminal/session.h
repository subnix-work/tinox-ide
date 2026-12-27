// One terminal: a program on a pseudo terminal, its screen (libvterm) and the lines that have scrolled away.
#pragma once

#include <QHash>
#include <QObject>
#include <QPoint>
#include <QSocketNotifier>
#include <QStringList>
#include <QTimer>

#include <vterm.h>

#include <deque>
#include <memory>
#include <vector>

namespace tdxterm
{
/// 0 the default, 0x01000000 | index of the palette, 0xff000000 | RGB
using Color = quint32;
constexpr Color kIndexed = 0x01000000;

enum Attribute : quint16 { Bold = 1, Italic = 2, Reverse = 4, Conceal = 8, Strike = 16, Underline = 32, DoubleUnderline = 64, CurlyUnderline = 96, UnderlineMask = 96, DoubleWidth = 128, UpperHalf = 256, LowerHalf = 512 };

struct Cell {
    /// A character, 0 for none, or from kCluster on the number of a text with several
    quint32 ch = 0;
    Color fg = 0, bg = 0;
    quint16 attributes = 0;
    /// 2 for wide characters; the cell after them has 0
    quint16 width = 1;
    bool operator==(const Cell &) const = default;
};
constexpr quint32 kCluster = 0x110000;

struct Line {
    std::vector<Cell> cells; // without the empty ones at the end
    bool wraps = false;      // goes on in the next line
};

/// Line numbers count from the first line ever, so that they stay valid while lines scroll away.
struct Place {
    qint64 line = 0;
    int column = 0;
    auto operator<=>(const Place &) const = default;
};

struct Start {
    QStringList command; // empty for the user's shell
    QString folder;
    QStringList environment; // additional NAME=value
};

class Session : public QObject
{
    Q_OBJECT
public:
    explicit Session(int limit, QObject *parent = nullptr);
    ~Session() override;

    bool start(const Start &how, QString &error);
    /// Feeds the screen as if a program had written this.
    void feed(const QByteArray &bytes);
    void resize(int columns, int rows);
    void setLimit(int lines);

    int columns() const { return m_columns; }
    int rows() const { return m_rows; }
    /// First line that is still known, and first one of the screen
    qint64 oldest() const { return m_dropped; }
    qint64 screenTop() const { return m_dropped + qint64(m_back.size()); }
    qint64 end() const { return screenTop() + m_rows; }
    Line line(qint64 number) const;
    QString text(const Cell &cell) const;

    // The view: how many lines above the end it stands
    int offset() const { return m_offset; }
    void scrollTo(int offset);
    qint64 viewTop() const { return screenTop() - m_offset; }

    // Selection: from the first place up to, not including, the second
    enum Unit { Characters, Words, Lines };
    void select(Place from, Place to, Unit unit);
    void clearSelection();
    bool hasSelection() const { return m_selected; }
    Place selectionStart() const { return m_from; }
    Place selectionEnd() const { return m_to; }
    QString selectedText() const;
    QString textBetween(Place from, Place to) const;

    /// Selects the next occurrence before (back) or after the selection; false if there is none.
    bool find(const QString &text, bool back);
    struct Link {
        QString url;
        Place from, to;
    };
    Link linkAt(Place place) const;

    // Input
    void write(const QByteArray &bytes);
    void key(VTermKey key, VTermModifier modifiers);
    void mouseMove(int row, int column, VTermModifier modifiers);
    void mouseButton(int button, bool pressed, VTermModifier modifiers);
    void focus(bool in);
    /// Whether the program wants pasted text marked, so that it does not run it line by line
    bool marksPaste();
    void paste(QString text);

    int mouseMode() const { return m_mouse; }
    bool alternate() const { return m_alternate; }
    bool cursorVisible() const { return m_cursorVisible; }
    /// 0 unless the program has chosen one
    int cursorShape() const { return m_cursorShape; }
    bool cursorBlinks() const { return m_cursorBlinks; }
    bool reversed() const { return m_reversed; }
    QPoint cursor() const { return m_cursor; } // column, row of the screen
    QString title() const { return m_title; }
    /// Name of the program in the foreground, "" for the shell itself
    QString foreground() const;
    QString folder() const;
    bool alive() const { return m_pid > 0; }

    /// What programs are told when they ask for the colours: "rgb:rrrr/gggg/bbbb"
    QByteArray foregroundAnswer, backgroundAnswer;

Q_SIGNALS:
    void changed();
    void titleChanged();
    void rang();
    void ended(int code);
    void clipboardWanted(const QString &text);

private:
    friend struct Calls;
    Cell convert(const VTermScreenCell &cell) const;
    void append(Line &line, const VTermScreenCell &cell) const;
    void push(int columns, const VTermScreenCell *cells);
    bool pop(int columns, VTermScreenCell *cells);
    void arrange(int columns, int rows);
    void rewrap(int columns, Place &one, Place &two);
    void trim();
    void check();
    void read();
    void send();
    void finish();
    Place word(Place place, bool end) const;
    /// The line as text over all its continuations, and the place of every letter
    struct Logical {
        QString text;
        std::vector<Place> places;
        qint64 first, last;
    };
    Logical logical(qint64 line) const;

    VTerm *m_terminal;
    VTermScreen *m_screen;
    int m_columns = 80, m_rows = 24;
    std::deque<Line> m_back;
    qint64 m_dropped = 0;
    int m_limit;
    int m_offset = 0;
    bool m_resizing = false, m_arranging = false;
    std::vector<Line> m_next; // what the screen shows after a change of its size

    mutable QHash<QString, quint32> m_clusters;
    mutable QStringList m_clusterTexts;

    bool m_selected = false;
    Place m_from, m_to;
    QString m_selectedText;

    int m_mouse = 0;
    bool m_alternate = false, m_cursorVisible = true, m_cursorBlinks = false, m_reversed = false;
    int m_cursorShape = 0;
    QPoint m_cursor;
    QString m_title;
    QByteArray m_titleBytes, m_oscBytes, m_clipboardBytes;
    char m_selectionBuffer[4096];

    int m_master = -1, m_process = -1;
    qint64 m_pid = 0;
    int m_code = 0;
    QByteArray m_out;
    QByteArray *m_capture = nullptr;
    std::unique_ptr<QSocketNotifier> m_readable, m_writable, m_exited;
};
} // namespace tdxterm
