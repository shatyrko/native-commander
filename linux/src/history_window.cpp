#include "history_window.h"

#include "format.h"
#include "icons.h"
#include "latin_key.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QDateTime>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {

using Step = Operations::Step;
using Kind = Operations::JobKind;

constexpr int stepHeight = 54;
constexpr int dayHeight = 38;

Icon iconOf(Kind kind) {
    switch (kind) {
    case Kind::Copy:
        return Icon::Copy;
    case Kind::Move:
        return Icon::Move;
    case Kind::Trash:
    case Kind::Delete:
        return Icon::Trash;
    case Kind::Rename:
        return Icon::Rename;
    case Kind::MakeFolder:
        return Icon::FolderPlus;
    case Kind::MakeFile:
    case Kind::WriteFile:
        return Icon::FilePlus;
    case Kind::Mode:
        return Icon::Lock;
    default:
        return Icon::Archive;
    }
}

QString titleOf(const Step &step) {
    if (step.what.kind == Kind::Rename && step.what.items == 1 && !step.newName.isEmpty())
        return HistoryList::tr("Renamed “%1” to “%2”")
            .arg(readable(step.what.firstName), readable(step.newName));
    return describe(step);
}

QString placeOf(const Step &step) {
    const QString from = step.from.isEmpty() ? QString() : readableShort(step.from);
    if (step.to.isEmpty() || step.to == step.from)
        return from.isEmpty() && !step.to.isEmpty() ? readableShort(step.to) : from;
    return from + u"  →  "_s + readableShort(step.to);
}

QString dayOf(qint64 seconds) {
    const QDate day = QDateTime::fromSecsSinceEpoch(seconds).date();
    const qint64 ago = day.daysTo(QDate::currentDate());
    if (ago == 0)
        return HistoryList::tr("Today");
    if (ago == 1)
        return HistoryList::tr("Yesterday");
    return QLocale().toString(day, QLocale::LongFormat);
}

QString stateOf(const Step &step) {
    switch (step.state) {
    case Step::State::CanUndo:
        return HistoryList::tr("Undo");
    case Step::State::CanRedo:
        return HistoryList::tr("Redo");
    case Step::State::Undone:
        return HistoryList::tr("Undone");
    case Step::State::Busy:
        return HistoryList::tr("Working …");
    case Step::State::Final:
        break;
    }
    return HistoryList::tr("Cannot be undone");
}

bool hasButton(const Step &step) {
    return step.state == Step::State::CanUndo || step.state == Step::State::CanRedo;
}

} // namespace

HistoryList::HistoryList(Operations &operations, QWidget *parent)
    : QAbstractScrollArea(parent), m_operations(operations) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&operations, &Operations::changed, this, &HistoryList::refresh);
    refresh();
}

void HistoryList::refresh() {
    m_steps = m_operations.steps();
    build();
}

void HistoryList::setFilter(const QString &text) {
    m_filter = text;
    verticalScrollBar()->setValue(0);
    build();
}

void HistoryList::build() {
    m_lines.clear();
    QString day;
    int top = 0;
    const auto add = [&](const Line &line) {
        m_lines.append(line);
        m_lines.last().top = top;
        top += line.height;
    };
    for (int i = 0; i < m_steps.size(); ++i) {
        const Step &step = m_steps.at(i);
        if (!m_filter.isEmpty() && !titleOf(step).contains(m_filter, Qt::CaseInsensitive) &&
            !placeOf(step).contains(m_filter, Qt::CaseInsensitive))
            continue;
        if (const QString its = dayOf(step.started); its != day) {
            day = its;
            add({day, -1, 0, px(dayHeight)});
        }
        add({{}, i, 0, px(stepHeight)});
    }
    m_height = top;
    if (!lineOf(m_current))
        m_current = m_lines.size() > 1 ? m_steps.at(m_lines.at(1).step).id : 0;
    updateScrollBar();
    viewport()->update();
}

void HistoryList::updateScrollBar() {
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(stepHeight));
    verticalScrollBar()->setRange(0, qMax(0, m_height - viewport()->height()));
}

void HistoryList::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

// ---- Where things are ----

const HistoryList::Line *HistoryList::lineOf(quint64 step) const {
    for (const Line &line : m_lines)
        if (line.step >= 0 && m_steps.at(line.step).id == step)
            return &line;
    return nullptr;
}

const HistoryList::Line *HistoryList::lineAt(const QPoint &point) const {
    for (const Line &line : m_lines)
        if (line.step >= 0 && rectOf(line).contains(point))
            return &line;
    return nullptr;
}

QRect HistoryList::rectOf(const Line &line) const {
    return {0, line.top - verticalScrollBar()->value(), viewport()->width() - px(12), line.height};
}

QRect HistoryList::buttonOf(const Line &line) const {
    if (line.step < 0 || !hasButton(m_steps.at(line.step)))
        return {};
    const QRect where = rectOf(line);
    return {where.right() - px(84), where.top() + px(11), px(74), where.height() - px(22)};
}

QRect HistoryList::rectOf(quint64 step) const {
    const Line *line = lineOf(step);
    return line ? rectOf(*line) : QRect();
}

QRect HistoryList::buttonOf(quint64 step) const {
    const Line *line = lineOf(step);
    return line ? buttonOf(*line) : QRect();
}

void HistoryList::setCurrent(quint64 step) {
    const Line *line = lineOf(step);
    if (!line)
        return;
    m_current = step;
    // The title of a day comes along with its first step.
    const bool first = line > m_lines.constData() && (line - 1)->step < 0;
    const int top = first ? (line - 1)->top : line->top;
    QScrollBar *bar = verticalScrollBar();
    bar->setValue(qBound(line->top + line->height - viewport()->height(), bar->value(), top));
    viewport()->update();
}

// ---- Drawing ----

void HistoryList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_lines.isEmpty()) {
        painter.setFont(uiFont(14));
        painter.setPen(colors.second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter,
                         m_filter.isEmpty() ? tr("Nothing has been done yet") : tr("Nothing fits"));
        return;
    }
    const QLocale locale;
    for (const Line &line : std::as_const(m_lines)) {
        const QRect where = rectOf(line);
        if (!where.intersects(event->rect()))
            continue;
        if (line.step < 0) {
            painter.setFont(uiFont(13, Weight::Bold));
            painter.setPen(colors.second);
            painter.drawText(where.adjusted(px(10), px(8), 0, 0), Qt::AlignVCenter, line.day);
            continue;
        }
        const Step &step = m_steps.at(line.step);
        const bool current = step.id == m_current && hasFocus();
        const bool hovered = where.contains(m_pointer);
        if (current || hovered) {
            painter.setPen(current ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
            painter.setBrush(colors.tint(0.05));
            painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -1, -1), px(9), px(9));
        }
        const bool undone = step.state == Step::State::CanRedo || step.state == Step::State::Undone;
        drawIcon(painter, QRect(px(10), where.top(), px(26), where.height()),
                 iconOf(step.what.kind), pxf(18), undone ? colors.quiet : colors.icon);

        const QRect button = buttonOf(line);
        int right = where.right() - px(12);
        if (button.isValid()) {
            const bool over = button.contains(m_pointer);
            const bool strong = over || current;
            painter.setPen(Qt::NoPen);
            painter.setBrush(strong ? withAlpha(colors.accent, over ? 0.32 : 0.22)
                                    : colors.tint(0.07));
            painter.drawRoundedRect(button, px(8), px(8));
            painter.setFont(uiFont(13, Weight::Medium));
            painter.setPen(colors.text);
            painter.drawText(button, Qt::AlignCenter, stateOf(step));
            right = button.left() - px(12);
        } else {
            painter.setFont(uiFont(12));
            painter.setPen(colors.second);
            const QRect text(px(40), where.top(), right - px(40), where.height());
            painter.drawText(text, Qt::AlignVCenter | Qt::AlignRight, stateOf(step));
            right -= painter.fontMetrics().horizontalAdvance(stateOf(step)) + px(14);
        }
        const QString time = locale.toString(QDateTime::fromSecsSinceEpoch(step.started).time(),
                                             QLocale::ShortFormat);
        painter.setFont(uiFont(12));
        painter.setPen(colors.second);
        painter.drawText(QRect(px(40), where.top(), right - px(40), where.height()),
                         Qt::AlignVCenter | Qt::AlignRight, time);
        right -= painter.fontMetrics().horizontalAdvance(time) + px(14);

        const int left = px(46);
        painter.setFont(uiFont(14, Weight::Medium));
        painter.setPen(undone ? colors.second : colors.text);
        painter.drawText(
            QRect(left, where.top() + px(8), right - left, px(20)), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(titleOf(step), Qt::ElideMiddle, right - left));
        painter.setFont(uiFont(12));
        painter.setPen(colors.second);
        painter.drawText(
            QRect(left, where.top() + px(28), right - left, px(18)), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(placeOf(step), Qt::ElideMiddle, right - left));
    }
}

// ---- What can be done ----

void HistoryList::turnBack(const Step &step) {
    if (step.state == Step::State::CanUndo)
        m_operations.undo(step);
    else if (step.state == Step::State::CanRedo)
        m_operations.redo(step);
    refresh();
}

/// Where the first file of a step should be now.
void HistoryList::open(const Step &step) {
    const bool there = !step.to.isEmpty() && step.state != Step::State::CanRedo &&
                       step.state != Step::State::Undone;
    emit folderWanted(there ? step.to : step.from,
                      there && !step.newName.isEmpty() ? step.newName : step.what.firstName);
}

bool HistoryList::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_pointer = {-1, -1};
        viewport()->update();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void HistoryList::mouseMoveEvent(QMouseEvent *event) {
    m_pointer = event->position().toPoint();
    viewport()->update();
}

void HistoryList::mousePressEvent(QMouseEvent *event) {
    const QPoint point = event->position().toPoint();
    const Line *line = event->button() == Qt::LeftButton ? lineAt(point) : nullptr;
    m_pressed = 0;
    if (!line)
        return;
    const quint64 step = m_steps.at(line->step).id;
    if (buttonOf(*line).contains(point))
        m_pressed = step;
    setCurrent(step);
}

void HistoryList::mouseReleaseEvent(QMouseEvent *event) {
    const Line *line = lineAt(event->position().toPoint());
    const quint64 pressed = std::exchange(m_pressed, 0);
    if (!line || pressed == 0 || m_steps.at(line->step).id != pressed ||
        !buttonOf(*line).contains(event->position().toPoint()))
        return;
    const Step step = m_steps.at(line->step);
    turnBack(step);
}

void HistoryList::mouseDoubleClickEvent(QMouseEvent *event) {
    const QPoint point = event->position().toPoint();
    if (const Line *line = lineAt(point); line && !buttonOf(*line).contains(point))
        open(m_steps.at(line->step));
}

void HistoryList::moveCurrent(int by) {
    const Line *line = lineOf(m_current);
    if (!line)
        return;
    const int from = static_cast<int>(line - m_lines.constData());
    int found = from;
    for (int at = from + (by < 0 ? -1 : 1), left = qAbs(by); left > 0; at += by < 0 ? -1 : 1) {
        if (at < 0 || at >= m_lines.size())
            break;
        if (m_lines.at(at).step < 0)
            continue;
        found = at;
        --left;
    }
    if (found == from && by < 0)
        emit keysReturned();
    else
        setCurrent(m_steps.at(m_lines.at(found).step).id);
}

bool HistoryList::event(QEvent *event) {
    // Undo and redo mean the step under the cursor here, not the last one.
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void HistoryList::keyPressEvent(QKeyEvent *event) {
    const Line *line = lineOf(m_current);
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const int page = qMax(1, viewport()->height() / px(stepHeight) - 1);
    const int all = static_cast<int>(m_lines.size());
    switch (latinKey(event)) {
    case Qt::Key_Up:
        return moveCurrent(-1);
    case Qt::Key_Down:
        return moveCurrent(1);
    case Qt::Key_PageUp:
        return moveCurrent(-page);
    case Qt::Key_PageDown:
        return moveCurrent(page);
    case Qt::Key_Home:
        return moveCurrent(-all);
    case Qt::Key_End:
        return moveCurrent(all);
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (line)
            open(m_steps.at(line->step));
        return;
    case Qt::Key_Z:
    case Qt::Key_Y: {
        if (!ctrl || !line)
            break;
        const Step step = m_steps.at(line->step);
        const bool redo = shift || latinKey(event) == Qt::Key_Y;
        if (step.state == (redo ? Step::State::CanRedo : Step::State::CanUndo))
            turnBack(step);
        return;
    }
    default:
        break;
    }
    event->ignore();
}

void HistoryList::focusInEvent(QFocusEvent *) {
    viewport()->update();
}

void HistoryList::focusOutEvent(QFocusEvent *) {
    viewport()->update();
}

// ---- The window ----

HistoryWindow::HistoryWindow(QWidget *window, Operations &operations)
    : Dialog(window, tr("History"), 760), m_list(new HistoryList(operations)) {
    auto *search = new TextField;
    search->setIcon(Icon::Search);
    search->setPlaceholderText(tr("Search names and folders"));
    body()->addWidget(search);
    m_list->setFixedHeight(qBound(px(180), window->height() - px(230), px(520)));
    body()->addWidget(m_list);
    auto *hint =
        new Label(tr("Any step can be undone, also an old one. What was changed since then "
                     "stays as it is. Ctrl+Z undoes the selected step, Enter shows its "
                     "folder."),
                  12, Weight::Normal, Ink::Second);
    hint->setWordWrap(true);
    body()->addWidget(hint);
    connect(search, &QLineEdit::textChanged, m_list, &HistoryList::setFilter);
    connect(m_list, &HistoryList::keysReturned, search, [search] { search->setFocus(); });
    connect(m_list, &HistoryList::folderWanted, this, &Dialog::done);
}
