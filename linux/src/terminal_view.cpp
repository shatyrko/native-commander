#include "terminal_view.h"

#include "clipboard.h"
#include "files_outside.h"
#include "latin_key.h"
#include "terminal_colors.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFontDatabase>
#include <QFuture>
#include <QGlyphRun>
#include <QMimeData>
#include <QPainterPath>
#include <QPromise>
#include <QScrollBar>
#include <QThreadPool>
#include <QToolTip>

#include <cmath>
#include <cstring>
#include <utility>

using namespace Qt::StringLiterals;

namespace {

/// Half a picture at 60 Hz: more often than any screen shows it is a waste.
constexpr int pauseTime = 7;
constexpr int sideSpace = 10;
/// How long the menu waits for what is under the pointer.
constexpr int menuPatience = 120;

const quint8 *bytes(const QByteArray &text) {
    return reinterpret_cast<const quint8 *>(text.constData());
}

/// Takes what the core gives away.
QByteArray taken(NcBytes given) {
    const QByteArray copy(reinterpret_cast<const char *>(given.data),
                          static_cast<qsizetype>(given.length));
    nc_bytes_free(given);
    return copy;
}

QByteArray copied(const quint8 *data, size_t length) {
    return {reinterpret_cast<const char *>(data), static_cast<qsizetype>(length)};
}

quint8 heldBy(Qt::KeyboardModifiers modifiers) {
    int held = 0;
    held |= modifiers & Qt::ShiftModifier ? NC_HELD_SHIFT : 0;
    held |= modifiers & Qt::AltModifier ? NC_HELD_ALT : 0;
    held |= modifiers & Qt::ControlModifier ? NC_HELD_CTRL : 0;
    return static_cast<quint8>(held);
}

/// A key that writes no letter, or -1.
int plainKey(int key) {
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return NC_KEY_ENTER;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return NC_KEY_TAB;
    case Qt::Key_Backspace:
        return NC_KEY_BACKSPACE;
    case Qt::Key_Escape:
        return NC_KEY_ESCAPE;
    case Qt::Key_Up:
        return NC_KEY_UP;
    case Qt::Key_Down:
        return NC_KEY_DOWN;
    case Qt::Key_Right:
        return NC_KEY_RIGHT;
    case Qt::Key_Left:
        return NC_KEY_LEFT;
    case Qt::Key_Home:
        return NC_KEY_HOME;
    case Qt::Key_End:
        return NC_KEY_END;
    case Qt::Key_PageUp:
        return NC_KEY_PAGE_UP;
    case Qt::Key_PageDown:
        return NC_KEY_PAGE_DOWN;
    case Qt::Key_Insert:
        return NC_KEY_INSERT;
    case Qt::Key_Delete:
        return NC_KEY_DELETE;
    default:
        return key >= Qt::Key_F1 && key <= Qt::Key_F20 ? NC_KEY_F + 1 + key - Qt::Key_F1 : -1;
    }
}

/// Icons of the fonts for programmers. They are often wider than a letter.
bool isPrivate(quint32 text) {
    return (text >= 0xe000 && text <= 0xf8ff) || text >= 0xf0000;
}

} // namespace

TerminalView::TerminalView(const QByteArray &folder, const TerminalChoice &choice, QWidget *parent)
    : QAbstractScrollArea(parent), m_choice(choice) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setAcceptDrops(true);
    setAccessibleName(tr("Terminal"));
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setMouseTracking(true);
    viewport()->setCursor(Qt::IBeamCursor);
    new ThinScrollBar(this);

    m_pause.setSingleShot(true);
    m_pause.setInterval(pauseTime);
    connect(&m_pause, &QTimer::timeout, this, [this] {
        if (m_signal)
            m_signal->setEnabled(true);
    });
    m_resize.setSingleShot(true);
    m_resize.setInterval(30);
    connect(&m_resize, &QTimer::timeout, this, &TerminalView::resizeTerminal);
    m_drag.setInterval(40);
    connect(&m_drag, &QTimer::timeout, this, &TerminalView::dragSelection);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_filling || !m_terminal)
            return;
        nc_terminal_scroll_to(m_terminal.get(),
                              static_cast<quint32>(verticalScrollBar()->maximum() - value));
        refresh();
    });
    connect(&Theme::the(), &Theme::changed, this, &TerminalView::looksChanged);
    measure();

    const QByteArray shell = QFile::encodeName(choice.shell);
    NcTerminalStart start{};
    start.folder = bytes(folder);
    start.folder_length = static_cast<size_t>(folder.size());
    start.program = bytes(shell);
    start.program_length = static_cast<size_t>(shell.size());
    start.size = {80, 24, static_cast<quint16>(qRound(m_cellWidth)),
                  static_cast<quint16>(qRound(m_cellHeight))};
    start.history = static_cast<quint32>(choice.history);
    start.palette = terminalPalette();
    NcError error;
    m_terminal.reset(nc_terminal_open(&start, &error));
    if (!m_terminal) {
        m_problem = QString::fromUtf8(error.message);
        return;
    }
    m_signal = std::make_unique<QSocketNotifier>(nc_terminal_signal(m_terminal.get()),
                                                 QSocketNotifier::Read);
    connect(m_signal.get(), &QSocketNotifier::activated, this, &TerminalView::refresh);
}

TerminalView::~TerminalView() {
    // It watches something that belongs to the terminal.
    m_signal.reset();
}

void TerminalView::setChoice(const TerminalChoice &choice) {
    m_choice = choice;
    looksChanged();
}

void TerminalView::looksChanged() {
    measure();
    if (m_terminal) {
        const NcPalette palette = terminalPalette();
        nc_terminal_set_palette(m_terminal.get(), &palette);
        resizeTerminal();
        refresh();
    }
    viewport()->update();
}

// ---- Measures ----

/// To a whole number of the pixels of the screen, which are smaller than those of the window on
/// many screens.
double TerminalView::aligned(double length) const {
    return std::round(length * m_ratio) / m_ratio;
}

void TerminalView::measure() {
    m_ratio = devicePixelRatioF();
    QFont font = monoFont(m_choice.fontSize);
    if (!m_choice.font.isEmpty())
        font.setFamilies({m_choice.font, font.family()});
    font.setStyleHint(QFont::Monospace, QFont::PreferAntialias);
    font.setKerning(false);
    for (int index = 0; index < 4; ++index) {
        Face &face = m_faces[index];
        face.font = font;
        face.font.setBold(index & 1);
        face.font.setItalic(index & 2);
        face.raw = QRawFont::fromFont(face.font);
        face.glyphs.clear();
    }
    const QFontMetricsF metrics(font);
    const double pixel = 1 / m_ratio;
    m_cellWidth = qMax(pixel, aligned(metrics.horizontalAdvance(u'0')));
    // A little air between the lines, as in the lists.
    const double height = metrics.ascent() + metrics.descent();
    m_cellHeight = std::ceil(height * 1.12 * m_ratio) / m_ratio;
    m_baseline = aligned(metrics.ascent() + (m_cellHeight - height) / 2);
    m_line = qMax(pixel, aligned(m_cellHeight / 17));
}

void TerminalView::resizeTerminal() {
    if (!m_terminal || !isVisible())
        return;
    const QSize room = viewport()->size() - QSize(2 * px(sideSpace), 0);
    const auto fitting = [](double length, double cell) {
        return static_cast<quint16>(qBound(1.0, std::floor(length / cell), 2000.0));
    };
    nc_terminal_resize(m_terminal.get(),
                       {fitting(room.width(), m_cellWidth), fitting(room.height(), m_cellHeight),
                        static_cast<quint16>(qRound(m_cellWidth)),
                        static_cast<quint16>(qRound(m_cellHeight))});
    refresh();
}

void TerminalView::resizeEvent(QResizeEvent *) {
    // The first size at once, so that the first prompt is written for it.
    if (m_cells.isEmpty())
        resizeTerminal();
    else
        m_resize.start();
}

void TerminalView::scrollContentsBy(int, int) {
    // The core moves what is seen.
}

QRectF TerminalView::cellRect(int column, int row, int cells) const {
    return {px(sideSpace) + column * m_cellWidth, row * m_cellHeight, cells * m_cellWidth,
            m_cellHeight};
}

TerminalView::Spot TerminalView::spotAt(const QPointF &position) const {
    const double x = qMax(0.0, (position.x() - px(sideSpace)) / m_cellWidth);
    const double y = qMax(0.0, position.y() / m_cellHeight);
    const auto column = static_cast<quint32>(qMin(x, qMax(0.0, m_screen.columns - 0.01)));
    const auto row = static_cast<quint32>(qMin(y, qMax(0.0, m_screen.rows - 0.01)));
    return {column, row, x - column >= 0.5};
}

// ---- What is new ----

void TerminalView::refresh() {
    NcScreen screen;
    if (!m_terminal || !nc_terminal_screen(m_terminal.get(), &screen))
        return;
    bool anythingNew = screen.scrolled != m_screen.scrolled;
    m_signal->setEnabled(false);
    m_pause.start();
    const auto count = static_cast<qsizetype>(screen.columns) * screen.rows;
    const bool same = screen.columns == m_screen.columns && screen.rows == m_screen.rows &&
                      screen.background == m_screen.background && m_cells.size() == count;
    if (!same) {
        anythingNew = true;
        viewport()->update();
    } else {
        const auto columns = static_cast<qsizetype>(screen.columns);
        for (int row = 0; row < static_cast<int>(screen.rows); ++row) {
            const NcCell *now = screen.cells + row * columns;
            const NcCell *before = m_cells.constData() + row * columns;
            const bool changed =
                std::memcmp(now, before, static_cast<size_t>(columns) * sizeof(NcCell)) != 0 ||
                std::any_of(now, now + columns,
                            [](const NcCell &cell) { return cell.flags & NC_CELL_JOINED; });
            if (changed)
                updateRow(row);
            anythingNew = anythingNew || changed;
        }
        if (screen.cursor != m_screen.cursor || screen.cursor_row != m_screen.cursor_row ||
            screen.cursor_column != m_screen.cursor_column ||
            screen.cursor_color != m_screen.cursor_color) {
            updateRow(static_cast<int>(m_screen.cursor_row));
            updateRow(static_cast<int>(screen.cursor_row));
            updateMicroFocus();
        }
    }
    m_cells.resize(count);
    std::copy_n(screen.cells, count, m_cells.data());
    m_screen = screen;
    m_screen.cells = nullptr;

    m_filling = true;
    QScrollBar *bar = verticalScrollBar();
    bar->setPageStep(static_cast<int>(screen.rows));
    bar->setRange(0, static_cast<int>(screen.history));
    bar->setValue(static_cast<int>(screen.history - screen.scrolled));
    m_filling = false;
    // What is under the pointer may be something else now.
    if (anythingNew)
        dropLink();

    const QByteArray wanted = taken(nc_terminal_take_copied(m_terminal.get()));
    if (!wanted.isEmpty())
        QGuiApplication::clipboard()->setText(QString::fromUtf8(wanted));
    emit changed();
}

TerminalView::State TerminalView::state() const {
    State state;
    NcTerminalStatus status;
    if (!m_terminal || !nc_terminal_status(m_terminal.get(), &status)) {
        state.ended = true;
        state.exitCode = -1;
        return state;
    }
    state.title = QString::fromUtf8(copied(status.title, status.title_length));
    state.program = QString::fromUtf8(copied(status.program, status.program_length));
    state.folder = copied(status.folder, status.folder_length);
    state.busy = status.is_busy;
    state.ended = status.has_ended;
    state.exitCode = status.exit_code;
    return state;
}

QString TerminalView::text() const {
    QStringList lines;
    const auto columns = static_cast<qsizetype>(m_screen.columns);
    for (qsizetype start = 0; start + columns <= m_cells.size() && columns > 0; start += columns) {
        QString line;
        for (qsizetype i = start; i < start + columns; ++i) {
            const char32_t letter = m_cells.at(i).text;
            line += letter == 0 ? u" "_s : QString::fromUcs4(&letter, 1);
        }
        while (line.endsWith(u' '))
            line.chop(1);
        lines << line;
    }
    return lines.join(u'\n');
}

// ---- Commands ----

bool TerminalView::insertPaths(const QList<QByteArray> &paths) {
    const QByteArray all = paths.join('\0');
    return m_terminal &&
           nc_terminal_insert_paths(m_terminal.get(), bytes(all), static_cast<size_t>(all.size()));
}

NcWent TerminalView::goTo(const QByteArray &folder) {
    return static_cast<NcWent>(
        nc_terminal_go_to(m_terminal.get(), bytes(folder), static_cast<size_t>(folder.size())));
}

bool TerminalView::hasSelection() const {
    return std::any_of(m_cells.begin(), m_cells.end(),
                       [](const NcCell &cell) { return cell.flags & NC_CELL_SELECTED; });
}

void TerminalView::copy() {
    const QByteArray text = taken(nc_terminal_selected(m_terminal.get()));
    if (!text.isEmpty())
        QGuiApplication::clipboard()->setText(QString::fromUtf8(text));
}

void TerminalView::paste() {
    pasteFrom(QClipboard::Clipboard);
}

void TerminalView::pasteFrom(int mode) {
    const QMimeData *given =
        QGuiApplication::clipboard()->mimeData(static_cast<QClipboard::Mode>(mode));
    if (!given)
        return;
    // Files that were copied in a list are wanted as paths.
    if (const QList<QByteArray> paths = pathsIn(given); !paths.isEmpty()) {
        insertPaths(paths);
        return;
    }
    const QByteArray text = given->text().toUtf8();
    nc_terminal_paste(m_terminal.get(), bytes(text), static_cast<size_t>(text.size()));
}

void TerminalView::selectAll() {
    nc_terminal_select_all(m_terminal.get());
}

bool TerminalView::find(const QString &text, bool upwards) {
    const QByteArray wanted = text.toUtf8();
    const bool found = nc_terminal_find(m_terminal.get(), bytes(wanted),
                                        static_cast<size_t>(wanted.size()), upwards);
    refresh();
    return found;
}

// ---- Keys ----

/// Everything goes to the program, except what is pressed with Ctrl and Shift, the keys for this
/// panel, and those that move the view.
bool TerminalView::isOwnKey(const QKeyEvent *event) const {
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    const int key = latinKey(event);
    if (held == (Qt::ControlModifier | Qt::ShiftModifier))
        return QList{Qt::Key_C, Qt::Key_V, Qt::Key_F,  Qt::Key_T,
                     Qt::Key_W, Qt::Key_A, Qt::Key_Up, Qt::Key_Down}
            .contains(static_cast<Qt::Key>(key));
    if (held == Qt::ShiftModifier)
        return key == Qt::Key_Insert || key == Qt::Key_PageUp || key == Qt::Key_PageDown ||
               key == Qt::Key_Home || key == Qt::Key_End;
    return held == Qt::ControlModifier && (key == Qt::Key_PageUp || key == Qt::Key_PageDown);
}

bool TerminalView::runOwnKey(const QKeyEvent *event) {
    if (!isOwnKey(event))
        return false;
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const auto scroll = [this](qint64 lines) {
        nc_terminal_scroll(m_terminal.get(), static_cast<qint32>(lines));
    };
    const auto page = static_cast<qint64>(qMax(1U, m_screen.rows - 1));
    switch (latinKey(event)) {
    case Qt::Key_C:
        copy();
        break;
    case Qt::Key_V:
    case Qt::Key_Insert:
        paste();
        break;
    case Qt::Key_F:
        emit findWanted();
        break;
    case Qt::Key_T:
        emit newTabWanted();
        break;
    case Qt::Key_W:
        emit closeWanted();
        break;
    case Qt::Key_A:
        selectAll();
        break;
    case Qt::Key_Up:
        scroll(1);
        break;
    case Qt::Key_Down:
        scroll(-1);
        break;
    case Qt::Key_Home:
        scroll(m_screen.history);
        break;
    case Qt::Key_End:
        scroll(-static_cast<qint64>(m_screen.history));
        break;
    case Qt::Key_PageUp:
    case Qt::Key_PageDown: {
        const int way = event->key() == Qt::Key_PageUp ? 1 : -1;
        if (ctrl && !shift)
            emit tabWanted(-way);
        else
            scroll(way * page);
        break;
    }
    default:
        return false;
    }
    return true;
}

bool TerminalView::isForWindow(const QKeyEvent *event) const {
    if (isOwnKey(event))
        return false;
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    const QKeyCombination keys(held, static_cast<Qt::Key>(latinKey(event)));
    return held == (Qt::ControlModifier | Qt::ShiftModifier) ||
           (m_isCommand && m_isCommand(QKeySequence(keys)));
}

bool TerminalView::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        const auto *key = static_cast<QKeyEvent *>(event);
        event->setAccepted(!isForWindow(key));
        return true;
    }
    if (event->type() == QEvent::DevicePixelRatioChange)
        looksChanged();
    if (event->type() == QEvent::Show && m_cells.isEmpty())
        resizeTerminal();
    return QAbstractScrollArea::event(event);
}

void TerminalView::keyPressEvent(QKeyEvent *event) {
    if (isForWindow(event)) {
        event->ignore();
        return;
    }
    if (!m_terminal || runOwnKey(event))
        return;
    const quint8 held = heldBy(event->modifiers());
    if (const int key = plainKey(event->key()); key >= 0) {
        nc_terminal_press(m_terminal.get(), static_cast<quint8>(key), held);
        return;
    }
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const bool alt = event->modifiers() & Qt::AltModifier;
    const QString typed = event->text();
    QString text;
    if (ctrl || (alt && (typed.isEmpty() || typed.at(0) >= u'\x80'))) {
        // The letter on the key, also with another alphabet: Ctrl+C is Ctrl+С.
        const int key = latinKey(event);
        if (key > 0 && key < 0x80)
            text = QChar(key).toLower();
    } else if (!typed.isEmpty() && (typed.at(0) >= u' ')) {
        text = typed;
    }
    if (text.isEmpty() || event->modifiers() & Qt::MetaModifier)
        return;
    const QByteArray letters = text.toUtf8();
    nc_terminal_type(m_terminal.get(), bytes(letters), static_cast<size_t>(letters.size()), held);
}

void TerminalView::inputMethodEvent(QInputMethodEvent *event) {
    const QByteArray letters = event->commitString().toUtf8();
    if (m_terminal && !letters.isEmpty())
        nc_terminal_type(m_terminal.get(), bytes(letters), static_cast<size_t>(letters.size()), 0);
    if (m_preedit != event->preeditString()) {
        m_preedit = event->preeditString();
        updateRow(static_cast<int>(m_screen.cursor_row));
    }
    event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const {
    switch (query) {
    case Qt::ImCursorRectangle:
        return cellRect(static_cast<int>(m_screen.cursor_column),
                        static_cast<int>(m_screen.cursor_row))
            .toRect();
    case Qt::ImFont:
        return m_faces[0].font;
    case Qt::ImHints:
        return static_cast<int>(Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    default:
        return QAbstractScrollArea::inputMethodQuery(query);
    }
}

void TerminalView::focusInEvent(QFocusEvent *) {
    nc_terminal_set_focused(m_terminal.get(), true);
    updateRow(static_cast<int>(m_screen.cursor_row));
    emit keysTaken(true);
}

void TerminalView::focusOutEvent(QFocusEvent *) {
    dropLink();
    nc_terminal_set_focused(m_terminal.get(), false);
    updateRow(static_cast<int>(m_screen.cursor_row));
    emit keysTaken(false);
}

// ---- The mouse ----

bool TerminalView::tellMouse(NcMouseAct act, Qt::MouseButton button, const QMouseEvent *event) {
    const Spot at = spotAt(event->position());
    const NcMouseButton which = button == Qt::LeftButton     ? NC_BUTTON_LEFT
                                : button == Qt::MiddleButton ? NC_BUTTON_MIDDLE
                                : button == Qt::RightButton  ? NC_BUTTON_RIGHT
                                                             : NC_BUTTON_NONE;
    return nc_terminal_mouse(m_terminal.get(), static_cast<quint8>(act), static_cast<quint8>(which),
                             at.column, at.row, heldBy(event->modifiers()));
}

void TerminalView::mousePressEvent(QMouseEvent *event) {
    setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::ControlModifier) {
        const Spot at = spotAt(event->position());
        if (m_link.covers(static_cast<int>(at.column), static_cast<int>(at.row))) {
            m_linkPressed = true;
            return;
        }
        // The click was faster than the answer. A program that wants the mouse is not kept waiting
        // for it.
        if (!m_screen.wants_mouse &&
            askForLink(at, [this](const Link &link) { emit linkWanted(link); }))
            return;
    }
    // With Shift a person can always select.
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    if (m_screen.wants_mouse && !shift && tellMouse(NC_MOUSE_PRESS, event->button(), event)) {
        m_told = true;
        m_toldButton = event->button();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        if (QGuiApplication::clipboard()->supportsSelection())
            pasteFrom(QClipboard::Selection);
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    const bool quick = m_lastClick.isValid() &&
                       m_lastClick.elapsed() < QApplication::doubleClickInterval() &&
                       (event->position() - m_pointer).manhattanLength() < px(6);
    m_clicks = quick ? m_clicks % 3 + 1 : 1;
    m_lastClick.start();
    m_pointer = event->position();
    const Spot at = spotAt(m_pointer);
    if (shift && hasSelection() && m_clicks == 1) {
        nc_terminal_extend_selection(m_terminal.get(), at.column, at.row, at.rightHalf);
    } else {
        const NcGrab grab = event->modifiers() & Qt::AltModifier ? NC_GRAB_BLOCK
                            : m_clicks == 2                      ? NC_GRAB_WORDS
                            : m_clicks == 3                      ? NC_GRAB_LINES
                                                                 : NC_GRAB_LETTERS;
        nc_terminal_select(m_terminal.get(), static_cast<quint8>(grab), at.column, at.row,
                           at.rightHalf);
    }
    m_selecting = true;
}

/// Qt sends this in place of the second press.
void TerminalView::mouseDoubleClickEvent(QMouseEvent *event) {
    mousePressEvent(event);
}

void TerminalView::mouseMoveEvent(QMouseEvent *event) {
    if (event->buttons() == Qt::NoButton) {
        if (event->modifiers() == Qt::ControlModifier)
            lookForLink(event->position());
        else
            dropLink();
    }
    if (m_selecting) {
        m_pointer = event->position();
        const bool outside = m_pointer.y() < 0 || m_pointer.y() >= viewport()->height();
        if (outside && !m_drag.isActive())
            m_drag.start();
        else if (!outside)
            m_drag.stop();
        dragSelection();
    } else if (m_screen.wants_mouse && (m_told || !(event->modifiers() & Qt::ShiftModifier))) {
        tellMouse(NC_MOUSE_MOVE, m_told ? m_toldButton : Qt::NoButton, event);
    }
}

void TerminalView::dragSelection() {
    const double beyond = m_pointer.y() < 0 ? -m_pointer.y() : m_pointer.y() - viewport()->height();
    if (m_drag.isActive() && beyond >= 0) {
        // The further away, the faster.
        const int lines = 1 + static_cast<int>(beyond / (2 * m_cellHeight));
        nc_terminal_scroll(m_terminal.get(), m_pointer.y() < 0 ? lines : -lines);
    }
    const Spot at = spotAt(m_pointer);
    nc_terminal_extend_selection(m_terminal.get(), at.column, at.row, at.rightHalf);
}

void TerminalView::mouseReleaseEvent(QMouseEvent *event) {
    if (std::exchange(m_linkPressed, false)) {
        const Spot at = spotAt(event->position());
        const Link link = m_link;
        dropLink();
        if (link.covers(static_cast<int>(at.column), static_cast<int>(at.row)))
            emit linkWanted(link);
        return;
    }
    if (m_told) {
        tellMouse(NC_MOUSE_RELEASE, event->button(), event);
        m_told = false;
        return;
    }
    if (!m_selecting || event->button() != Qt::LeftButton)
        return;
    m_selecting = false;
    m_drag.stop();
    QClipboard *clipboard = QGuiApplication::clipboard();
    const QByteArray text = taken(nc_terminal_selected(m_terminal.get()));
    if (!text.isEmpty() && clipboard->supportsSelection())
        clipboard->setText(QString::fromUtf8(text), QClipboard::Selection);
}

void TerminalView::wheelEvent(QWheelEvent *event) {
    // A touchpad tells the way in pixels, a wheel in notches of 120, which are three lines.
    m_wheel += event->pixelDelta().isNull() ? event->angleDelta().y() / 40.0
                                            : event->pixelDelta().y() / m_cellHeight;
    const int lines = static_cast<int>(m_wheel);
    event->accept();
    if (lines == 0)
        return;
    m_wheel -= lines;
    const Spot at = spotAt(event->position());
    nc_terminal_wheel(m_terminal.get(), lines, at.column, at.row, heldBy(event->modifiers()));
}

void TerminalView::contextMenuEvent(QContextMenuEvent *event) {
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    if (event->reason() != QContextMenuEvent::Keyboard && m_screen.wants_mouse && !shift)
        return;
    // The menu comes at once, or without the link if a slow disk has to be asked for it.
    const auto isOpen = std::make_shared<bool>(false);
    const auto open = [this, isOpen, at = event->globalPos()](const Link &link) {
        if (!std::exchange(*isOpen, true))
            emit menuWanted(at, link);
    };
    const bool onText = event->reason() != QContextMenuEvent::Keyboard;
    if (onText && askForLink(spotAt(viewport()->mapFromGlobal(event->globalPos())), open))
        QTimer::singleShot(menuPatience, this, [open] { open({}); });
    else
        open({});
}

// ---- Links ----

bool TerminalView::Link::covers(int column, int row) const {
    return std::pair(row, column) >= std::pair(firstRow, firstColumn) &&
           std::pair(row, column) <= std::pair(lastRow, lastColumn);
}

bool TerminalView::askForLink(const Spot &at, std::function<void(const Link &)> found) {
    NcLinkGuess *guess = nc_terminal_guess_link(m_terminal.get(), at.column, at.row);
    if (!guess)
        return false;
    auto promise = std::make_shared<QPromise<Link>>();
    promise->start();
    promise->future().then(this, std::move(found));
    QThreadPool::globalInstance()->start([promise, guess] {
        const NcLink answer = nc_link_guess_check(guess);
        promise->addResult(Link{answer.kind == NC_LINK_FILE, taken(answer.target),
                                static_cast<int>(answer.first_column), answer.first_row,
                                static_cast<int>(answer.last_column), answer.last_row});
        promise->finish();
    });
    return true;
}

void TerminalView::lookForLink(const QPointF &position) {
    const Spot at = spotAt(position);
    const std::pair place(static_cast<int>(at.column), static_cast<int>(at.row));
    if (place == m_askedAt || m_link.covers(place.first, place.second))
        return;
    dropLink();
    m_askedAt = place;
    askForLink(at, [this, number = m_linkAsked](const Link &link) {
        // Meanwhile the pointer or the text may have moved on.
        if (number == m_linkAsked)
            showLink(link);
    });
}

void TerminalView::showLink(const Link &link) {
    if (!link.isThere())
        return;
    m_link = link;
    viewport()->setCursor(Qt::PointingHandCursor);
    for (int row = link.firstRow; row <= link.lastRow; ++row)
        updateRow(row);
    // A program can write anything over an address of its own.
    if (!link.isFile)
        QToolTip::showText(QCursor::pos(), QString::fromUtf8(link.target).toHtmlEscaped(),
                           viewport());
}

void TerminalView::dropLink() {
    ++m_linkAsked;
    m_askedAt = {-1, -1};
    viewport()->setCursor(m_screen.wants_mouse ? Qt::ArrowCursor : Qt::IBeamCursor);
    if (!m_link.isThere())
        return;
    for (int row = m_link.firstRow; row <= m_link.lastRow; ++row)
        updateRow(row);
    m_link = {};
    QToolTip::hideText();
}

void TerminalView::paintLink(QPainter &painter, int row) const {
    if (!m_link.isThere() || row < m_link.firstRow || row > m_link.lastRow)
        return;
    const int first = row == m_link.firstRow ? m_link.firstColumn : 0;
    const int last = row == m_link.lastRow ? m_link.lastColumn : columns() - 1;
    const QRectF where = cellRect(first, row, last - first + 1);
    const double y = aligned(where.top() + qMin(m_baseline + 2 * m_line, m_cellHeight - m_line));
    painter.fillRect(QRectF(where.left(), y, where.width(), m_line), Theme::the().colors().accent);
}

void TerminalView::keyReleaseEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Control)
        dropLink();
    QAbstractScrollArea::keyReleaseEvent(event);
}

void TerminalView::leaveEvent(QEvent *event) {
    dropLink();
    QAbstractScrollArea::leaveEvent(event);
}

// ---- Files that are dropped ----

void TerminalView::dragEnterEvent(QDragEnterEvent *event) {
    const QMimeData *given = event->mimeData();
    // A shell cannot find what is in an archive.
    if ((given->hasUrls() && !isFromArchive(given)) || given->hasText()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void TerminalView::dragMoveEvent(QDragMoveEvent *event) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void TerminalView::dropEvent(QDropEvent *event) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    if (!paths.isEmpty()) {
        insertPaths(paths);
    } else {
        const QByteArray text = event->mimeData()->text().toUtf8();
        nc_terminal_paste(m_terminal.get(), bytes(text), static_cast<size_t>(text.size()));
    }
    setFocus(Qt::OtherFocusReason);
}

// ---- Drawing ----

void TerminalView::updateRow(int row) {
    // A glyph may be a little higher than its line.
    viewport()->update(
        QRectF(0, row * m_cellHeight, viewport()->width(), m_cellHeight).toAlignedRect());
}

void TerminalView::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    const QColor ground =
        QColor::fromRgb(m_cells.isEmpty() ? terminalPalette().background : m_screen.background);
    painter.fillRect(event->rect(), ground);
    const int rows = static_cast<int>(m_screen.rows);
    QList<bool> wanted(rows, false);
    for (const QRect &part : event->region()) {
        const int first = qMax(0, static_cast<int>(part.top() / m_cellHeight));
        const int last = qMin(rows - 1, static_cast<int>(part.bottom() / m_cellHeight));
        for (int row = first; row <= last; ++row)
            wanted[row] = true;
    }
    for (int row = 0; row < rows; ++row)
        if (wanted.at(row))
            paintRow(painter, row);
    for (int row = 0; row < rows; ++row)
        if (wanted.at(row)) {
            paintGlyphs(painter, row);
            paintLink(painter, row);
        }
    if (static_cast<int>(m_screen.cursor_row) < rows &&
        wanted.at(static_cast<int>(m_screen.cursor_row)))
        paintCursor(painter);
}

/// What is behind a character, with the selection and what a search has found.
QRgb TerminalView::groundOf(const NcCell &cell) const {
    const QColor ground = QColor::fromRgb(cell.background);
    const Colors &colors = Theme::the().colors();
    if (cell.flags & NC_CELL_FOUND_NOW)
        return mixed(ground, colors.warning, 0.75).rgb();
    if (cell.flags & NC_CELL_SELECTED)
        return mixed(ground, colors.accent, colors.dark ? 0.42 : 0.3).rgb();
    if (cell.flags & NC_CELL_FOUND)
        return mixed(ground, colors.warning, 0.32).rgb();
    return ground.rgb();
}

/// The grounds of a row.
void TerminalView::paintRow(QPainter &painter, int row) {
    const auto columns = static_cast<int>(m_screen.columns);
    const NcCell *cells = m_cells.constData() + static_cast<qsizetype>(row) * columns;
    const auto isPlain = [](const NcCell &cell) {
        return (cell.flags & (NC_CELL_PLAIN | NC_CELL_SELECTED | NC_CELL_FOUND)) == NC_CELL_PLAIN;
    };
    for (int column = 0; column < columns;) {
        if (isPlain(cells[column])) {
            ++column;
            continue;
        }
        const QRgb color = groundOf(cells[column]);
        const int start = column;
        while (column < columns && !isPlain(cells[column]) && groundOf(cells[column]) == color)
            ++column;
        painter.fillRect(cellRect(start, row, column - start), QColor(color));
    }
}

/// The characters of a row. Those of one colour and face are drawn together, each exactly in its
/// cell.
void TerminalView::paintGlyphs(QPainter &painter, int row) {
    const auto columns = static_cast<int>(m_screen.columns);
    const NcCell *cells = m_cells.constData() + static_cast<qsizetype>(row) * columns;
    QList<quint32> glyphs;
    QList<QPointF> places;
    int face = 0;
    quint32 color = 0;
    const auto flush = [&] {
        if (glyphs.isEmpty())
            return;
        QGlyphRun run;
        run.setRawFont(m_faces[face].raw);
        run.setGlyphIndexes(glyphs);
        run.setPositions(places);
        painter.setPen(QColor::fromRgb(color));
        painter.drawGlyphRun(QPointF(), run);
        glyphs.clear();
        places.clear();
    };
    constexpr quint32 lines = NC_CELL_UNDERLINE | NC_CELL_DOUBLE_UNDERLINE |
                              NC_CELL_CURLY_UNDERLINE | NC_CELL_DOTTED_UNDERLINE |
                              NC_CELL_DASHED_UNDERLINE | NC_CELL_STRUCK_OUT;
    for (int column = 0; column < columns; ++column) {
        const NcCell &cell = cells[column];
        if (cell.flags & lines)
            paintLines(painter, cellRect(column, row, cell.flags & NC_CELL_WIDE ? 2 : 1), cell);
        if (cell.text == 0)
            continue;
        if (cell.text >= 0x2500 && cell.text <= 0x259f) {
            NcShape shape;
            if (nc_cell_shape(cell.text, &shape)) {
                paintShape(painter, cellRect(column, row), shape, cell.foreground, groundOf(cell));
                continue;
            }
        }
        const int wanted =
            (cell.flags & NC_CELL_BOLD ? 1 : 0) | (cell.flags & NC_CELL_ITALIC ? 2 : 0);
        Face &faceOfCell = m_faces[wanted];
        quint32 glyph = 0;
        if (!(cell.flags & (NC_CELL_JOINED | NC_CELL_WIDE))) {
            const auto known = faceOfCell.glyphs.constFind(cell.text);
            if (known != faceOfCell.glyphs.constEnd()) {
                glyph = known.value();
            } else {
                const char32_t letter = cell.text;
                const QList<quint32> found =
                    faceOfCell.raw.glyphIndexesForString(QString::fromUcs4(&letter, 1));
                glyph = found.size() == 1 ? found.constFirst() : 0;
                faceOfCell.glyphs.insert(cell.text, glyph);
            }
        }
        if (glyph == 0) {
            paintAlone(painter, column, row, cell);
            continue;
        }
        if (wanted != face || cell.foreground != color)
            flush();
        face = wanted;
        color = cell.foreground;
        glyphs << glyph;
        places << cellRect(column, row).topLeft() + QPointF(0, m_baseline);
    }
    flush();
}

/// A character that the font does not have, or one of several parts: other fonts are asked for it.
/// It must not be larger than its place.
void TerminalView::paintAlone(QPainter &painter, int column, int row, const NcCell &cell) {
    QString text;
    if (cell.flags & NC_CELL_JOINED) {
        text = QString::fromUtf8(taken(nc_terminal_joined(
            m_terminal.get(), static_cast<quint32>(column), static_cast<quint32>(row))));
    } else {
        const char32_t letter = cell.text;
        text = QString::fromUcs4(&letter, 1);
    }
    const bool hasRoom =
        column + 1 < static_cast<int>(m_screen.columns) &&
        m_cells.at(static_cast<qsizetype>(row) * m_screen.columns + column + 1).text == 0;
    const bool wide = cell.flags & NC_CELL_WIDE || (isPrivate(cell.text) && hasRoom);
    const QRectF where = cellRect(column, row, wide ? 2 : 1);
    const QFont &font =
        m_faces[(cell.flags & NC_CELL_BOLD ? 1 : 0) | (cell.flags & NC_CELL_ITALIC ? 2 : 0)].font;
    const double needed = QFontMetricsF(font).horizontalAdvance(text);
    painter.save();
    painter.setFont(font);
    painter.setPen(QColor::fromRgb(cell.foreground));
    const double share = needed > where.width() + 0.5 ? where.width() / needed : 1;
    const double left = cell.flags & NC_CELL_WIDE ? (where.width() - needed * share) / 2 : 0;
    // Smaller ones stay in the middle of the line.
    const double middle = m_cellHeight / 2;
    painter.translate(where.left() + left, where.top() + middle);
    painter.scale(share, share);
    painter.drawText(QPointF(0, m_baseline - middle), text);
    painter.restore();
}

void TerminalView::paintLines(QPainter &painter, const QRectF &where, const NcCell &cell) const {
    const QColor color = QColor::fromRgb(cell.underline);
    const double y = aligned(where.top() + qMin(m_baseline + 2 * m_line, m_cellHeight - m_line));
    const auto line = [&](double top, const QColor &ink) {
        painter.fillRect(QRectF(where.left(), top, where.width(), m_line), ink);
    };
    if (cell.flags & NC_CELL_UNDERLINE)
        line(y, color);
    if (cell.flags & NC_CELL_DOUBLE_UNDERLINE) {
        // Between the two at least one pixel of the screen stays free.
        const double second = aligned(qMin(y + 2 * m_line, where.bottom() - m_line));
        line(second, color);
        line(qMin(y, second - m_line - 1 / m_ratio), color);
    }
    if (cell.flags & (NC_CELL_DOTTED_UNDERLINE | NC_CELL_DASHED_UNDERLINE)) {
        const bool dots = cell.flags & NC_CELL_DOTTED_UNDERLINE;
        const double part = dots ? 2 * m_line : m_cellWidth / 2;
        for (double x = where.left(); x < where.right() - 0.01; x += part * (dots ? 1 : 2))
            painter.fillRect(QRectF(x, y, dots ? m_line : part, m_line), color);
    }
    if (cell.flags & NC_CELL_CURLY_UNDERLINE) {
        const double high = qMin(2 * m_line, (where.bottom() - y) / 2);
        const double part = m_cellWidth / 2;
        QPainterPath wave(QPointF(where.left(), y + high / 2));
        for (double x = where.left(); x < where.right() - 0.01; x += 2 * part) {
            wave.quadTo(x + part / 2, y - high, x + part, y + high / 2);
            wave.quadTo(x + 1.5 * part, y + 2 * high, x + 2 * part, y + high / 2);
        }
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, m_line));
        painter.drawPath(wave);
        painter.restore();
    }
    if (cell.flags & NC_CELL_STRUCK_OUT)
        line(aligned(where.top() + m_baseline * 0.68), QColor::fromRgb(cell.foreground));
}

/// Lines and blocks that touch those of the next cells. All edges lie on pixels of the screen.
void TerminalView::paintShape(QPainter &painter, const QRectF &where, const NcShape &shape,
                              QRgb color, QRgb ground) const {
    const QColor ink = QColor(color);
    if (shape.kind == NC_SHAPE_SHADE) {
        painter.fillRect(where, mixed(QColor(ground), ink, shape.shade / 4.0));
        return;
    }
    if (shape.kind == NC_SHAPE_BLOCKS) {
        for (const auto &block : shape.blocks) {
            const double left = where.left() + aligned(block[0] * where.width() / 8);
            const double top = where.top() + aligned(block[1] * where.height() / 8);
            const double right = where.left() + aligned(block[2] * where.width() / 8);
            const double bottom = where.top() + aligned(block[3] * where.height() / 8);
            painter.fillRect(QRectF(QPointF(left, top), QPointF(right, bottom)), ink);
        }
        return;
    }

    // The thin line in the middle, and from it everything else.
    const double thin = m_line;
    const QPointF middle(where.left() + aligned((where.width() - thin) / 2) + thin / 2,
                         where.top() + aligned((where.height() - thin) / 2) + thin / 2);
    if (shape.is_round) {
        const bool up = shape.arms[0] != 0;
        const bool right = shape.arms[1] != 0;
        const double radius = qMin(where.width(), where.height()) / 2;
        const double alongX = right ? radius : -radius;
        const double alongY = up ? -radius : radius;
        QPainterPath path(QPointF(middle.x(), up ? where.top() : where.bottom()));
        path.lineTo(middle.x(), middle.y() + alongY);
        path.quadTo(middle, QPointF(middle.x() + alongX, middle.y()));
        path.lineTo(right ? where.right() : where.left(), middle.y());
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(ink, thin, Qt::SolidLine, Qt::FlatCap));
        painter.drawPath(path);
        painter.restore();
        return;
    }

    enum { None, Thin, Thick, Double };
    const auto halfOf = [thin](int weight) {
        return weight == Thin ? thin / 2 : weight == None ? 0 : 1.5 * thin;
    };
    // A bar from near the middle to the edge at this side. `from` is measured away from the middle.
    const auto bar = [&](int side, double from, double half, const QColor &paint) {
        const bool upright = side % 2 == 0;
        const bool forward = side == 1 || side == 2;
        const double edge = side == 0   ? where.top()
                            : side == 1 ? where.right()
                            : side == 2 ? where.bottom()
                                        : where.left();
        const double start = (upright ? middle.y() : middle.x()) + (forward ? from : -from);
        const double low = qMin(start, edge);
        const double length = qAbs(edge - start);
        painter.fillRect(upright ? QRectF(middle.x() - half, low, 2 * half, length)
                                 : QRectF(low, middle.y() - half, length, 2 * half),
                         paint);
    };
    const auto &arms = shape.arms;
    const auto across = [&](int side) {
        return std::pair<int, int>(arms[(side + 1) % 4], arms[(side + 3) % 4]);
    };
    for (int side = 0; side < 4; ++side) {
        const int weight = arms[side];
        if (weight == None || weight == Double)
            continue;
        const auto [one, other] = across(side);
        // At a double line that goes on, a single one begins behind it.
        const bool ends = one == Double && other == Double && arms[(side + 2) % 4] == None;
        bar(side, ends ? thin / 2 : -qMax(halfOf(one), halfOf(other)), halfOf(weight), ink);
    }
    for (int side = 0; side < 4; ++side) {
        if (arms[side] == Double) {
            const auto [one, other] = across(side);
            bar(side, -qMax(halfOf(one), halfOf(other)), 1.5 * thin, ink);
        }
    }
    for (int side = 0; side < 4; ++side) {
        if (arms[side] != Double)
            continue;
        const auto [one, other] = across(side);
        const bool crossed = one != Double && other != Double && (one != None || other != None) &&
                             (arms[(side + 2) % 4] == None || (one != None && other != None));
        bar(side, crossed ? thin / 2 : -thin / 2, thin / 2, QColor(ground));
    }
}

void TerminalView::paintCursor(QPainter &painter) {
    const auto column = static_cast<int>(m_screen.cursor_column);
    const auto row = static_cast<int>(m_screen.cursor_row);
    const qsizetype index = static_cast<qsizetype>(row) * m_screen.columns + column;
    if (index >= m_cells.size())
        return;
    if (!m_preedit.isEmpty()) {
        // What is being composed, until it is finished.
        painter.setFont(m_faces[0].font);
        const double wide = QFontMetricsF(m_faces[0].font).horizontalAdvance(m_preedit);
        const QRectF where(cellRect(column, row).topLeft(), QSizeF(wide, m_cellHeight));
        painter.fillRect(where, QColor::fromRgb(m_screen.background));
        painter.setPen(QColor::fromRgb(terminalPalette().foreground));
        painter.drawText(where.topLeft() + QPointF(0, m_baseline), m_preedit);
        painter.fillRect(QRectF(where.left(), where.bottom() - m_line, wide, m_line),
                         QColor::fromRgb(m_screen.cursor_color));
        return;
    }
    if (m_screen.cursor == NC_CURSOR_HIDDEN)
        return;
    const QColor color = QColor::fromRgb(m_screen.cursor_color);
    NcCell cell = m_cells.at(index);
    const QRectF where = cellRect(column, row, cell.flags & NC_CELL_WIDE ? 2 : 1);
    if (!hasFocus()) {
        // Only where it is. The keys go somewhere else.
        painter.setPen(Qt::NoPen);
        const double thin = m_line;
        painter.fillRect(QRectF(where.left(), where.top(), where.width(), thin), color);
        painter.fillRect(QRectF(where.left(), where.bottom() - thin, where.width(), thin), color);
        painter.fillRect(QRectF(where.left(), where.top(), thin, where.height()), color);
        painter.fillRect(QRectF(where.right() - thin, where.top(), thin, where.height()), color);
        return;
    }
    switch (m_screen.cursor) {
    case NC_CURSOR_BAR:
        painter.fillRect(QRectF(where.left(), where.top(), 2 * m_line, where.height()), color);
        break;
    case NC_CURSOR_UNDERLINE:
        painter.fillRect(
            QRectF(where.left(), where.bottom() - 2 * m_line, where.width(), 2 * m_line), color);
        break;
    default:
        painter.fillRect(where, color);
        if (cell.text != 0) {
            // The character once more, in a colour that can be read on the cursor.
            const QRgb dark = 0xff101214;
            const QRgb light = 0xffffffff;
            cell.foreground =
                (contrast(color.rgb(), dark) > contrast(color.rgb(), light) ? dark : light) &
                0xffffff;
            painter.save();
            painter.setClipRect(where);
            paintAlone(painter, column, row, cell);
            painter.restore();
        }
    }
}
