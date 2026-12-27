#include "session.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <cerrno>
#include <csignal>
#include <thread>
#include <fcntl.h>
#include <linux/close_range.h>
#include <pty.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace tdxterm
{
namespace
{
constexpr int kMostColumns = 1000, kMostRows = 500;
constexpr int kMostClusters = 20000;
constexpr qsizetype kMostClipboard = 1 << 20;

bool blank(const Cell &cell) { return cell.ch == 0 && cell.width == 1 && cell.bg == 0 && !(cell.attributes & (Reverse | UnderlineMask | Strike | DoubleWidth)); }

/// Fragments of one text; true once it is complete.
bool collect(QByteArray &into, const VTermStringFragment &part, qsizetype most)
{
    if (part.initial) {
        into.clear();
    }
    if (into.size() + qsizetype(part.len) <= most) {
        into.append(part.str, qsizetype(part.len));
    }
    return part.final;
}
} // namespace

struct Calls {
    static Session *self(void *user) { return static_cast<Session *>(user); }
    static int damage(VTermRect, void *) { return 1; }
    static int moveCursor(VTermPos now, VTermPos, int visible, void *user)
    {
        self(user)->m_cursor = QPoint(now.col, now.row);
        self(user)->m_cursorVisible = visible;
        return 1;
    }
    static int property(VTermProp property, VTermValue *value, void *user)
    {
        Session *s = self(user);
        switch (property) {
        case VTERM_PROP_CURSORVISIBLE: s->m_cursorVisible = value->boolean; break;
        case VTERM_PROP_CURSORBLINK: s->m_cursorBlinks = value->boolean; break;
        case VTERM_PROP_CURSORSHAPE: s->m_cursorShape = value->number; break;
        case VTERM_PROP_ALTSCREEN:
            s->m_alternate = value->boolean;
            s->m_offset = 0;
            break;
        case VTERM_PROP_REVERSE: s->m_reversed = value->boolean; break;
        case VTERM_PROP_MOUSE: s->m_mouse = value->number; break;
        case VTERM_PROP_TITLE:
            if (collect(s->m_titleBytes, value->string, 1000)) {
                QString title = QString::fromUtf8(s->m_titleBytes).simplified();
                title.truncate(200);
                if (title != s->m_title) {
                    s->m_title = title;
                    Q_EMIT s->titleChanged();
                }
            }
            break;
        default: break;
        }
        return 1;
    }
    static int bell(void *user)
    {
        Q_EMIT self(user)->rang();
        return 1;
    }
    static int push(int columns, const VTermScreenCell *cells, void *user)
    {
        self(user)->push(columns, cells);
        return 1;
    }
    static int pop(int columns, VTermScreenCell *cells, void *user) { return self(user)->pop(columns, cells); }
    static int clear(void *user)
    {
        Session *s = self(user);
        s->m_dropped += qint64(s->m_back.size());
        s->m_back.clear();
        s->m_offset = 0;
        return 1;
    }
    static void output(const char *bytes, size_t size, void *user)
    {
        Session *s = self(user);
        if (s->m_capture) {
            s->m_capture->append(bytes, qsizetype(size));
        } else {
            s->write(QByteArray(bytes, qsizetype(size)));
        }
    }
    static int osc(int command, VTermStringFragment part, void *user)
    {
        Session *s = self(user);
        if (command != 10 && command != 11) {
            return 0;
        }
        const QByteArray &answer = command == 10 ? s->foregroundAnswer : s->backgroundAnswer;
        if (collect(s->m_oscBytes, part, 100) && s->m_oscBytes == "?" && !answer.isEmpty()) {
            s->write("\x1b]" + QByteArray::number(command) + ';' + answer + "\x1b\\");
        }
        return 1;
    }
    static int setClipboard(VTermSelectionMask mask, VTermStringFragment part, void *user)
    {
        Session *s = self(user);
        if (collect(s->m_clipboardBytes, part, kMostClipboard) && (mask & VTERM_SELECTION_CLIPBOARD) && !s->m_clipboardBytes.isEmpty()) {
            Q_EMIT s->clipboardWanted(QString::fromUtf8(s->m_clipboardBytes));
        }
        return 1;
    }
    /// Programs may write the clipboard, but never read it.
    static int askClipboard(VTermSelectionMask, void *) { return 0; }
};

Session::Session(int limit, QObject *parent) : QObject(parent), m_limit(limit)
{
    static const VTermScreenCallbacks callbacks{Calls::damage, nullptr, Calls::moveCursor, Calls::property, Calls::bell, nullptr, Calls::push, Calls::pop, Calls::clear};
    static const VTermStateFallbacks fallbacks{nullptr, nullptr, Calls::osc, nullptr, nullptr, nullptr, nullptr};
    static const VTermSelectionCallbacks selection{Calls::setClipboard, Calls::askClipboard};
    m_terminal = vterm_new(m_rows, m_columns);
    vterm_set_utf8(m_terminal, 1);
    vterm_output_set_callback(m_terminal, Calls::output, this);
    m_screen = vterm_obtain_screen(m_terminal);
    vterm_screen_set_callbacks(m_screen, &callbacks, this);
    vterm_screen_set_unrecognised_fallbacks(m_screen, &fallbacks, this);
    vterm_state_set_selection_callbacks(vterm_obtain_state(m_terminal), &selection, this, m_selectionBuffer, sizeof m_selectionBuffer);
    vterm_screen_enable_altscreen(m_screen, 1);
    // libvterm can break lines again itself, but loses track of the cursor at times (0.3.3).
    vterm_screen_enable_reflow(m_screen, false);
    vterm_screen_set_damage_merge(m_screen, VTERM_DAMAGE_SCROLL);
    vterm_screen_reset(m_screen, 1);
    m_cursorShape = 0; // the reset reports its own idea of one
    m_cursorBlinks = false;
}

Session::~Session()
{
    m_readable.reset();
    m_writable.reset();
    m_exited.reset();
    if (m_pid > 0) {
        // As when a real terminal is unplugged. What ignores it goes on, as programs under nohup expect.
        kill(-pid_t(m_pid), SIGHUP);
        const int group = m_master >= 0 ? tcgetpgrp(m_master) : -1;
        if (group > 1 && group != m_pid) {
            kill(-group, SIGHUP);
        }
        kill(pid_t(m_pid), SIGCONT);
        // Whoever ends later is taken care of by a waiting thread, so that no dead process remains.
        if (waitpid(pid_t(m_pid), nullptr, WNOHANG) == 0) {
            std::thread([pid = pid_t(m_pid)] { waitpid(pid, nullptr, 0); }).detach();
        }
    }
    if (m_master >= 0) {
        close(m_master);
    }
    if (m_process >= 0) {
        close(m_process);
    }
    vterm_free(m_terminal);
}

// ---- the program

bool Session::start(const Start &how, QString &error)
{
    QByteArrayList words;
    for (const QString &word : how.command) {
        words.append(QFile::encodeName(word));
    }
    if (words.isEmpty()) {
        QByteArray shell = qgetenv("SHELL");
        if (shell.isEmpty() || access(shell.constData(), X_OK) != 0) {
            const passwd *user = getpwuid(getuid());
            shell = user && user->pw_shell && access(user->pw_shell, X_OK) == 0 ? QByteArray(user->pw_shell) : QByteArrayLiteral("/bin/sh");
        }
        words.append(shell);
    }
    QByteArrayList environment;
    for (char **entry = environ; *entry; ++entry) {
        const QByteArray name = QByteArray(*entry).split('=').constFirst();
        if (!QByteArrayList{"TERM", "COLORTERM", "TERM_PROGRAM", "TERM_PROGRAM_VERSION", "COLUMNS", "LINES", "WINDOWID", "XDG_ACTIVATION_TOKEN", "DESKTOP_STARTUP_ID"}.contains(name)) {
            environment.append(*entry);
        }
    }
    environment << "TERM=xterm-256color" << "COLORTERM=truecolor" << "TERM_PROGRAM=tdx-terminal";
    for (const QString &entry : how.environment) {
        environment.append(entry.toUtf8());
    }
    // Everything is made ready before the fork: afterwards only a few functions are allowed.
    std::vector<char *> argv, envp;
    for (QByteArray &word : words) {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);
    for (QByteArray &entry : environment) {
        envp.push_back(entry.data());
    }
    envp.push_back(nullptr);
    const QByteArray folder = QFile::encodeName(how.folder), home = qgetenv("HOME");

    winsize size{};
    size.ws_col = ushort(m_columns);
    size.ws_row = ushort(m_rows);
    int slave = -1;
    if (openpty(&m_master, &slave, nullptr, nullptr, &size) != 0) {
        error = QString::fromLocal8Bit(strerror(errno));
        return false;
    }
    fcntl(m_master, F_SETFD, FD_CLOEXEC);
    fcntl(m_master, F_SETFL, O_NONBLOCK);
    int report[2];
    if (pipe2(report, O_CLOEXEC) != 0) {
        error = QString::fromLocal8Bit(strerror(errno));
        close(slave);
        return false;
    }
    const pid_t child = fork();
    if (child == 0) {
        for (int number = 1; number < NSIG; ++number) {
            signal(number, SIG_DFL);
        }
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        setsid();
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
        if ((folder.isEmpty() || chdir(folder.constData()) != 0) && !folder.isEmpty() && (home.isEmpty() || chdir(home.constData()) != 0)) {
            [[maybe_unused]] const int root = chdir("/");
        }
        execvpe(argv[0], argv.data(), envp.data());
        const int reason = errno;
        [[maybe_unused]] const ssize_t told = ::write(report[1], &reason, sizeof reason);
        _exit(127);
    }
    const int forkError = errno;
    close(slave);
    close(report[1]);
    int reason = 0;
    const bool failed = child > 0 && ::read(report[0], &reason, sizeof reason) == sizeof reason;
    close(report[0]);
    if (child < 0 || failed) {
        error = QString::fromLocal8Bit(strerror(child < 0 ? forkError : reason));
        if (failed) {
            waitpid(child, nullptr, 0);
        }
        return false;
    }
    m_pid = child;
    m_process = int(syscall(SYS_pidfd_open, child, 0)); // the function is not declared for C++ in glibc 2.42
    m_readable = std::make_unique<QSocketNotifier>(m_master, QSocketNotifier::Read);
    connect(m_readable.get(), &QSocketNotifier::activated, this, &Session::read);
    m_writable = std::make_unique<QSocketNotifier>(m_master, QSocketNotifier::Write);
    m_writable->setEnabled(false);
    connect(m_writable.get(), &QSocketNotifier::activated, this, &Session::send);
    m_exited = std::make_unique<QSocketNotifier>(m_process, QSocketNotifier::Read);
    connect(m_exited.get(), &QSocketNotifier::activated, this, &Session::finish);
    return true;
}

void Session::read()
{
    // However much there is to read, the interface gets its turn again after a few milliseconds.
    static char buffer[65536];
    QElapsedTimer timer;
    timer.start();
    bool any = false;
    while (timer.elapsed() < 8) {
        const ssize_t size = ::read(m_master, buffer, sizeof buffer);
        if (size <= 0) {
            if (size == 0 || (errno != EAGAIN && errno != EINTR)) {
                m_readable->setEnabled(false); // nobody has the terminal open any more
            }
            break;
        }
        any = true;
        vterm_input_write(m_terminal, buffer, size_t(size));
    }
    if (any) {
        vterm_screen_flush_damage(m_screen);
        check();
        Q_EMIT changed();
    }
}

void Session::finish()
{
    m_exited->setEnabled(false);
    int status = 0;
    if (waitpid(pid_t(m_pid), &status, WNOHANG) == m_pid) {
        m_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    m_pid = 0;
    // What it wrote last is still on its way; a program in the background may go on writing, that is not waited for.
    for (int i = 0; i < 20 && m_readable->isEnabled(); ++i) {
        const qsizetype before = m_dropped + qint64(m_back.size());
        read();
        if (m_dropped + qint64(m_back.size()) == before && i > 0) {
            break;
        }
    }
    m_readable->setEnabled(false);
    m_writable->setEnabled(false);
    Q_EMIT ended(m_code);
}

void Session::feed(const QByteArray &bytes)
{
    vterm_input_write(m_terminal, bytes.constData(), size_t(bytes.size()));
    vterm_screen_flush_damage(m_screen);
    check();
    Q_EMIT changed();
}

void Session::write(const QByteArray &bytes)
{
    if (m_master < 0 || m_pid <= 0) {
        return;
    }
    m_out.append(bytes);
    send();
}

void Session::send()
{
    while (!m_out.isEmpty()) {
        const ssize_t size = ::write(m_master, m_out.constData(), size_t(m_out.size()));
        if (size <= 0) {
            break;
        }
        m_out.remove(0, size);
    }
    if (m_writable) {
        m_writable->setEnabled(!m_out.isEmpty());
    }
}

QString Session::foreground() const
{
    if (m_pid <= 0 || m_master < 0) {
        return {};
    }
    const int group = tcgetpgrp(m_master);
    if (group <= 1 || group == m_pid) {
        return {};
    }
    QFile name(QStringLiteral("/proc/%1/comm").arg(group));
    return name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed() : QString();
}

QString Session::folder() const
{
    return m_pid > 0 ? QFile::symLinkTarget(QStringLiteral("/proc/%1/cwd").arg(m_pid)) : QString();
}

// ---- lines

Cell Session::convert(const VTermScreenCell &from) const
{
    const auto color = [](const VTermColor &c, bool isDefault) -> Color {
        return isDefault ? 0 : VTERM_COLOR_IS_INDEXED(&c) ? kIndexed | c.indexed.idx : 0xff000000u | uint(c.rgb.red) << 16 | uint(c.rgb.green) << 8 | c.rgb.blue;
    };
    Cell cell;
    cell.fg = color(from.fg, VTERM_COLOR_IS_DEFAULT_FG(&from.fg));
    cell.bg = color(from.bg, VTERM_COLOR_IS_DEFAULT_BG(&from.bg));
    const VTermScreenCellAttrs &a = from.attrs;
    // When the whole screen is reversed, libvterm reports it with every cell; here it is a matter of drawing.
    cell.attributes = quint16((a.bold ? Bold : 0) | (a.italic ? Italic : 0) | (bool(a.reverse) != m_reversed ? Reverse : 0) | (a.conceal ? Conceal : 0) | (a.strike ? Strike : 0) | a.underline * Underline
                              | (a.dwl ? DoubleWidth : 0) | (a.dhl == 1 ? UpperHalf : a.dhl == 2 ? LowerHalf : 0));
    if (from.chars[0] == uint32_t(-1)) { // the second half of a wide character
        cell.width = 0;
        return cell;
    }
    cell.width = quint16(qMax(1, int(from.width)));
    cell.ch = from.chars[0];
    if (from.chars[0] != 0 && from.chars[1] != 0) {
        int count = 0;
        while (count < VTERM_MAX_CHARS_PER_CELL && from.chars[count] != 0) {
            ++count;
        }
        const QString text = QString::fromUcs4(reinterpret_cast<const char32_t *>(from.chars), count);
        const auto it = m_clusters.constFind(text);
        if (it != m_clusters.cend()) {
            cell.ch = *it;
        } else if (m_clusterTexts.size() < kMostClusters) {
            cell.ch = kCluster + quint32(m_clusterTexts.size());
            m_clusters.insert(text, cell.ch);
            m_clusterTexts.append(text);
        }
    }
    return cell;
}

void Session::append(Line &line, const VTermScreenCell &from) const
{
    Cell cell = convert(from);
    if (cell.width == 0 && !line.cells.empty()) {
        // libvterm leaves the look of the second half open when it takes lines back after a change of the size.
        const Cell &first = line.cells.back();
        cell.fg = first.fg;
        cell.bg = first.bg;
        cell.attributes = first.attributes;
    }
    line.cells.push_back(cell);
}

QString Session::text(const Cell &cell) const
{
    if (cell.ch >= kCluster) {
        return m_clusterTexts.value(qsizetype(cell.ch - kCluster));
    }
    const char32_t ch = cell.ch;
    return ch == 0 ? QString() : QString::fromUcs4(&ch, 1);
}

Line Session::line(qint64 number) const
{
    if (number < m_dropped || number >= end()) {
        return {};
    }
    if (number < screenTop()) {
        return m_back[size_t(number - m_dropped)];
    }
    const int row = int(number - screenTop());
    Line out;
    out.cells.reserve(size_t(m_columns));
    for (int column = 0; column < m_columns; ++column) {
        VTermScreenCell cell;
        vterm_screen_get_cell(m_screen, {row, column}, &cell);
        append(out, cell);
    }
    out.wraps = row + 1 < m_rows && vterm_state_get_lineinfo(vterm_obtain_state(m_terminal), row + 1)->continuation;
    if (!out.wraps) {
        while (!out.cells.empty() && blank(out.cells.back())) {
            out.cells.pop_back();
        }
    }
    return out;
}

void Session::push(int columns, const VTermScreenCell *cells)
{
    if (m_arranging) {
        return;
    }
    Line line;
    line.cells.reserve(size_t(columns));
    for (int i = 0; i < columns; ++i) {
        append(line, cells[i]);
    }
    // The state has moved on already: what was the second line is the first one now.
    line.wraps = !m_resizing && vterm_state_get_lineinfo(vterm_obtain_state(m_terminal), 0)->continuation;
    if (!line.wraps) {
        while (!line.cells.empty() && blank(line.cells.back())) {
            line.cells.pop_back();
        }
        line.cells.shrink_to_fit();
    }
    m_back.push_back(std::move(line));
    if (m_offset > 0) {
        ++m_offset; // whoever reads further up is not disturbed by new lines
    }
    trim();
}

void Session::trim()
{
    while (int(m_back.size()) > m_limit) {
        m_back.pop_front();
        ++m_dropped;
    }
    m_offset = qMin(m_offset, int(m_back.size()));
}

bool Session::pop(int columns, VTermScreenCell *cells)
{
    Line line;
    if (m_arranging) { // from the last line of the new screen up to the first
        if (!m_next.empty()) {
            line = std::move(m_next.back());
            m_next.pop_back();
        }
    } else {
        if (m_back.empty()) {
            return false;
        }
        line = std::move(m_back.back());
        m_back.pop_back();
        m_offset = qMin(m_offset, int(m_back.size()));
    }
    const VTermState *state = vterm_obtain_state(m_terminal);
    VTermColor fg, bg;
    vterm_state_get_default_colors(state, &fg, &bg);
    fg.type |= VTERM_COLOR_DEFAULT_FG;
    bg.type |= VTERM_COLOR_DEFAULT_BG;
    const auto color = [](Color from, const VTermColor &usual) {
        VTermColor to = usual;
        if (from >> 24 == 0xff) {
            vterm_color_rgb(&to, uint8_t(from >> 16), uint8_t(from >> 8), uint8_t(from));
        } else if (from != 0) {
            vterm_color_indexed(&to, uint8_t(from));
        }
        return to;
    };
    for (int i = 0; i < columns; ++i) {
        const Cell from = i < int(line.cells.size()) ? line.cells[size_t(i)] : Cell{};
        VTermScreenCell &to = cells[i];
        to = {};
        const QList<uint> letters = text(from).toUcs4();
        for (int n = 0; n < letters.size() && n < VTERM_MAX_CHARS_PER_CELL; ++n) {
            to.chars[n] = letters[n];
        }
        to.width = char(from.width == 2 && i + 1 < columns ? 2 : 1);
        if (from.width == 0) {
            to.chars[0] = uint32_t(-1);
        }
        to.attrs.bold = bool(from.attributes & Bold);
        to.attrs.italic = bool(from.attributes & Italic);
        to.attrs.reverse = bool(from.attributes & Reverse) != m_reversed;
        to.attrs.conceal = bool(from.attributes & Conceal);
        to.attrs.strike = bool(from.attributes & Strike);
        to.attrs.underline = (from.attributes & UnderlineMask) / Underline;
        to.fg = color(from.fg, fg);
        to.bg = color(from.bg, bg);
    }
    return true;
}

void Session::resize(int columns, int rows)
{
    columns = qBound(2, columns, kMostColumns);
    rows = qBound(1, rows, kMostRows);
    if (columns == m_columns && rows == m_rows) {
        return;
    }
    if (m_readable && m_readable->isEnabled()) {
        read(); // so that the resizing hardly ever comes in the middle of an escape sequence
    }
    clearSelection();
    if (m_alternate) {
        // Programs that use the whole screen draw it again themselves.
        if (columns != m_columns) {
            Place none;
            rewrap(columns, none, none);
        }
        m_resizing = true;
        vterm_set_size(m_terminal, rows, columns);
        m_resizing = false;
    } else {
        arrange(columns, rows);
    }
    m_columns = columns;
    m_rows = rows;
    vterm_screen_flush_damage(m_screen);
    if (m_master >= 0) {
        winsize size{};
        size.ws_col = ushort(columns);
        size.ws_row = ushort(rows);
        ioctl(m_master, TIOCSWINSZ, &size);
    }
    Q_EMIT changed();
}

/// Gives the screen another size and breaks all lines again, so that nothing disappears in a narrower window.
void Session::arrange(int columns, int rows)
{
    // The screen joins the lines that have scrolled away …
    std::vector<Line> screen;
    int used = m_cursor.y() + 1;
    for (int row = 0; row < m_rows; ++row) {
        screen.push_back(line(screenTop() + row));
        if (!screen.back().cells.empty()) {
            used = qMax(used, row + 1);
        }
    }
    const bool full = used == m_rows;
    screen.resize(size_t(used));
    std::vector<Cell> &there = screen[size_t(m_cursor.y())].cells;
    if (int(there.size()) <= m_cursor.x()) {
        there.resize(size_t(m_cursor.x()) + 1);
    }
    Place top{screenTop(), 0}, cursor{screenTop() + m_cursor.y(), m_cursor.x()};
    for (Line &row : screen) {
        m_back.push_back(std::move(row));
    }
    rewrap(columns, top, cursor);
    // … and what belongs to the new one is taken from their end.
    const qint64 end = m_dropped + qint64(m_back.size());
    qint64 first = full || end - top.line > rows ? end - rows : top.line;
    first = qMax(m_dropped, qMin(first, cursor.line));
    m_next.assign(std::make_move_iterator(m_back.begin() + qptrdiff(first - m_dropped)), std::make_move_iterator(m_back.end()));
    m_back.resize(size_t(first - m_dropped));
    m_next.resize(size_t(rows)); // empty ones below, or what does not fit
    std::vector<bool> wraps;
    for (const Line &row : m_next) {
        wraps.push_back(row.wraps);
    }
    // libvterm has no function to fill the screen, but asks for lines when it grows: it shrinks to one line, grows by the
    // new number, and the one it had, which is the last one now, is emptied and dropped.
    m_arranging = true;
    vterm_set_size(m_terminal, 1, columns);
    vterm_set_size(m_terminal, rows + 1, columns);
    const QByteArray place = "\x1b[" + QByteArray::number(rows + 1) + ";1H\x1b[2K\x1b[" + QByteArray::number(cursor.line - first + 1) + ';' + QByteArray::number(cursor.column + 1) + 'H';
    vterm_input_write(m_terminal, place.constData(), size_t(place.size()));
    vterm_set_size(m_terminal, rows, columns);
    m_arranging = false;
    m_next.clear();
    // Which lines belong together is known to libvterm, but not taken over by it when lines come back.
    for (int row = 1; row < rows; ++row) {
        const_cast<VTermLineInfo *>(vterm_state_get_lineinfo(vterm_obtain_state(m_terminal), row))->continuation = wraps[size_t(row) - 1];
    }
    trim();
}

/// Breaks the lines that have scrolled away again. The two places go along.
void Session::rewrap(int columns, Place &one, Place &two)
{
    std::deque<Line> old;
    old.swap(m_back);
    // Numbers change; old ones must not point to something else.
    const qint64 before = m_dropped;
    m_dropped += qint64(old.size()) + 1;
    Place places[] = {one, two}, moved[] = {{m_dropped, 0}, {m_dropped, 0}};
    for (size_t i = 0; i < old.size();) {
        std::vector<Cell> cells;
        size_t marks[] = {SIZE_MAX, SIZE_MAX};
        bool wraps = true;
        while (wraps && i < old.size()) {
            for (int n = 0; n < 2; ++n) {
                if (places[n].line == before + qint64(i)) {
                    marks[n] = cells.size() + size_t(places[n].column);
                }
            }
            wraps = old[i].wraps;
            if (cells.empty()) {
                cells = std::move(old[i].cells);
            } else {
                cells.insert(cells.end(), old[i].cells.begin(), old[i].cells.end());
            }
            ++i;
        }
        size_t at = 0;
        do {
            size_t end = qMin(cells.size(), at + size_t(columns));
            if (end < cells.size() && cells[end].width == 0 && end > at + 1) {
                --end; // a wide character is not cut in half
            }
            for (int n = 0; n < 2; ++n) {
                if (marks[n] != SIZE_MAX && marks[n] >= at && (marks[n] < end || end == cells.size())) {
                    moved[n] = {m_dropped + qint64(m_back.size()), qMin(int(marks[n] - at), columns - 1)};
                }
            }
            m_back.push_back({std::vector<Cell>(cells.begin() + qptrdiff(at), cells.begin() + qptrdiff(end)), end < cells.size() || wraps});
            at = end;
        } while (at < cells.size());
    }
    one = moved[0];
    two = moved[1];
}

void Session::setLimit(int lines)
{
    m_limit = qBound(0, lines, 1000000);
    trim();
    Q_EMIT changed();
}

void Session::scrollTo(int offset)
{
    offset = qBound(0, offset, m_alternate ? 0 : int(m_back.size()));
    if (offset != m_offset) {
        m_offset = offset;
        Q_EMIT changed();
    }
}

// ---- selection, search, links

Session::Logical Session::logical(qint64 number) const
{
    Logical out{{}, {}, number, number};
    while (out.first > oldest() && number - out.first < 200 && line(out.first - 1).wraps) {
        --out.first;
    }
    for (out.last = out.first;; ++out.last) {
        const Line part = line(out.last);
        for (size_t column = 0; column < part.cells.size(); ++column) {
            const Cell &cell = part.cells[column];
            if (cell.width == 0) {
                continue;
            }
            const QString letters = cell.ch == 0 ? QStringLiteral(" ") : text(cell);
            out.text += letters;
            out.places.insert(out.places.end(), size_t(letters.size()), Place{out.last, int(column)});
        }
        if (!part.wraps || out.last + 1 >= end() || out.last - out.first > 400) {
            break;
        }
    }
    out.places.push_back({out.last, int(line(out.last).cells.size())});
    return out;
}

Place Session::word(Place place, bool atEnd) const
{
    const Logical whole = logical(place.line);
    const auto part = [](QChar c) { return c.isLetterOrNumber() || c.isSurrogate() || c.isMark() || QStringLiteral("_-./~+%@:?=&#").contains(c); };
    qsizetype at = 0;
    while (at + 1 < qsizetype(whole.places.size()) && whole.places[size_t(at) + 1] <= place) {
        ++at;
    }
    if (at >= whole.text.size()) {
        return atEnd ? Place{place.line, m_columns} : place;
    }
    qsizetype from = at, to = at + 1;
    if (part(whole.text[at])) {
        while (from > 0 && part(whole.text[from - 1])) {
            --from;
        }
        while (to < whole.text.size() && part(whole.text[to])) {
            ++to;
        }
    }
    return atEnd ? (to < whole.text.size() ? whole.places[size_t(to)] : whole.places.back()) : whole.places[size_t(from)];
}

void Session::select(Place from, Place to, Unit unit)
{
    if (to < from) {
        std::swap(from, to);
    }
    from.line = qBound(oldest(), from.line, end() - 1);
    to.line = qBound(oldest(), to.line, end() - 1);
    if (unit == Words) {
        from = word(from, false);
        to = qMax(to, word(to, true));
    } else if (unit == Lines) {
        from = {logical(from.line).first, 0};
        to = {logical(to.line).last, m_columns};
    } else {
        // Wide characters are selected as a whole.
        const auto half = [this](Place p) { const Line l = line(p.line); return p.column > 0 && p.column < int(l.cells.size()) && l.cells[size_t(p.column)].width == 0; };
        from.column -= half(from) ? 1 : 0;
        to.column += half(to) ? 1 : 0;
    }
    m_from = from;
    m_to = to;
    m_selected = from < to;
    m_selectedText = m_selected ? textBetween(from, to) : QString();
    Q_EMIT changed();
}

void Session::clearSelection()
{
    if (m_selected) {
        m_selected = false;
        m_selectedText.clear();
        Q_EMIT changed();
    }
}

QString Session::selectedText() const { return m_selectedText; }

QString Session::textBetween(Place from, Place to) const
{
    QString out;
    for (qint64 number = qMax(from.line, oldest()); number <= to.line && number < end(); ++number) {
        const Line part = line(number);
        const int first = number == from.line ? from.column : 0;
        const int last = number == to.line ? qMin(to.column, int(part.cells.size())) : int(part.cells.size());
        QString row;
        for (int column = first; column < last; ++column) {
            const Cell &cell = part.cells[size_t(column)];
            if (cell.width != 0) {
                row += cell.ch == 0 ? QStringLiteral(" ") : text(cell);
            }
        }
        if (!part.wraps) {
            while (row.endsWith(QLatin1Char(' '))) {
                row.chop(1);
            }
        }
        out += row;
        if (!part.wraps && number < to.line) {
            out += QLatin1Char('\n');
        }
    }
    return out;
}

/// Something else may stand where the selection was.
void Session::check()
{
    if (m_selected && (m_from.line < oldest() || (m_to.line >= screenTop() && m_to.line - m_from.line < 500 && textBetween(m_from, m_to) != m_selectedText))) {
        m_selected = false;
        m_selectedText.clear();
    }
}

bool Session::find(const QString &wanted, bool back)
{
    if (wanted.isEmpty()) {
        return false;
    }
    const Place begin = m_selected ? (back ? m_from : m_to) : back ? Place{end(), 0} : Place{viewTop(), 0};
    const auto take = [&](const Logical &whole, qsizetype at) {
        select(whole.places[size_t(at)], whole.places[size_t(at + wanted.size())], Characters);
        // Into the middle of the window, unless it can be seen already
        if (m_from.line < viewTop() || m_from.line >= viewTop() + m_rows) {
            scrollTo(int(screenTop() - m_from.line) + m_rows / 2);
        }
        return true;
    };
    // Once around, from the selection on
    for (const bool again : {false, true}) {
        qint64 number = again ? (back ? end() - 1 : oldest()) : qBound(oldest(), begin.line, end() - 1);
        while (number >= oldest() && number < end()) {
            const Logical whole = logical(number);
            qsizetype at = back ? whole.text.lastIndexOf(wanted, -1, Qt::CaseInsensitive) : whole.text.indexOf(wanted, 0, Qt::CaseInsensitive);
            while (at >= 0) {
                const bool passed = !again && (back ? whole.places[size_t(at + wanted.size())] > begin : whole.places[size_t(at)] < begin);
                if (!passed) {
                    return take(whole, at);
                }
                at = back ? (at == 0 ? -1 : whole.text.lastIndexOf(wanted, at - 1, Qt::CaseInsensitive)) : whole.text.indexOf(wanted, at + 1, Qt::CaseInsensitive);
            }
            number = back ? whole.first - 1 : whole.last + 1;
        }
    }
    return false;
}

Session::Link Session::linkAt(Place place) const
{
    static const QRegularExpression pattern(QStringLiteral(R"((?:https?|ftp|file)://[^\s<>"'`{}|\\^\x{2500}-\x{259f}]+|mailto:[^\s<>"'`]+@[^\s<>"'`]+)"));
    if (place.line < oldest() || place.line >= end()) {
        return {};
    }
    const Logical whole = logical(place.line);
    auto matches = pattern.globalMatch(whole.text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        QString url = match.captured();
        // Punctuation after it belongs to the sentence, a bracket only if it was opened inside.
        while (!url.isEmpty() && (QStringLiteral(".,;:!?").contains(url.back()) || (url.back() == QLatin1Char(')') && url.count(QLatin1Char('(')) < url.count(QLatin1Char(')')))
                                  || (url.back() == QLatin1Char(']') && url.count(QLatin1Char('[')) < url.count(QLatin1Char(']'))))) {
            url.chop(1);
        }
        const Place from = whole.places[size_t(match.capturedStart())], to = whole.places[size_t(match.capturedStart() + url.size())];
        if (from <= place && place < to) {
            return {url, from, to};
        }
    }
    return {};
}

// ---- input

void Session::key(VTermKey key, VTermModifier modifiers) { vterm_keyboard_key(m_terminal, key, modifiers); }
void Session::mouseMove(int row, int column, VTermModifier modifiers) { vterm_mouse_move(m_terminal, row, column, modifiers); }
void Session::mouseButton(int button, bool pressed, VTermModifier modifiers) { vterm_mouse_button(m_terminal, button, pressed, modifiers); }

void Session::focus(bool in)
{
    VTermState *state = vterm_obtain_state(m_terminal);
    in ? vterm_state_focus_in(state) : vterm_state_focus_out(state);
}

bool Session::marksPaste()
{
    QByteArray mark;
    m_capture = &mark;
    vterm_keyboard_start_paste(m_terminal);
    m_capture = nullptr;
    return !mark.isEmpty();
}

void Session::paste(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\n'), QLatin1Char('\r'));
    // Control characters could end the mark or act as keys.
    text.removeIf([](QChar c) { return (c.unicode() < 0x20 && c != QLatin1Char('\r') && c != QLatin1Char('\t')) || (c.unicode() >= 0x7f && c.unicode() < 0xa0); });
    vterm_keyboard_start_paste(m_terminal);
    write(text.toUtf8());
    vterm_keyboard_end_paste(m_terminal);
}
} // namespace tdxterm
