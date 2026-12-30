#include "pages_view.h"

#include "controls.h"
#include "format.h"
#include "latin_key.h"
#include "menu.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace {
/// The longer side of a page.
constexpr std::array sides{84, 128, 200, 320};
constexpr int gapWidth = 14;
constexpr int captionHeight = 20;
constexpr qsizetype mostBefore = 100;
} // namespace

PagesView::PagesView(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    m_soon.setSingleShot(true);
    m_soon.setInterval(0);
    connect(&m_soon, &QTimer::timeout, this, &PagesView::askForPictures);
    m_scroll.setInterval(16);
    connect(&m_scroll, &QTimer::timeout, this, [this] { dragTo(m_draggedTo); });
}

void PagesView::setFiles(const PdfFiles &files) {
    m_files = files;
    m_pages.clear();
    m_before.clear();
    m_drawn.clear();
    int number = 0;
    for (int file = 0; file < files.size(); ++file)
        for (int page = 0; page < files.at(file)->pageCount(); ++page)
            m_pages.append({file, page, number++, 0, true, false});
    m_painter = std::make_unique<PagePainter>(files);
    connect(m_painter.get(), &PagePainter::painted, this,
            [this](const PagePainter::Wish &wish, const QImage &picture) {
                Drawn &drawn = m_drawn[{wish.file, wish.page}];
                drawn.side = wish.side;
                if (!picture.isNull())
                    drawn.picture = QPixmap::fromImage(picture);
                viewport()->update();
            });
    m_current = m_anchor = 0;
    if (!m_pages.isEmpty())
        m_pages.first().isChosen = true;
    relayout();
    emit changed();
}

void PagesView::setMessage(const QString &message) {
    m_message = message;
    viewport()->update();
}

// ---- What is in the new file ----

QList<int> PagesView::numbersIn() const {
    QList<int> numbers;
    for (const Page &page : m_pages)
        if (page.isIn)
            numbers << page.number;
    return numbers;
}

void PagesView::setNumbersIn(const QList<int> &numbers) {
    if (numbers == numbersIn())
        return;
    keep();
    QHash<int, qsizetype> order;
    for (const int number : numbers)
        order.insert(number, order.size());
    // Another order than the usual one: those that somebody wrote down come first, the others
    // follow. The result depends only on the text, and not on what was there while it was written.
    const bool isUsual = std::ranges::is_sorted(numbers);
    for (Page &page : m_pages)
        page.isIn = order.contains(page.number);
    std::ranges::sort(m_pages, {}, [&](const Page &page) {
        return isUsual     ? page.number
               : page.isIn ? order.value(page.number)
                           : numbers.size() + page.number;
    });
    relayout();
    emit changed();
}

void PagesView::keep() {
    m_before.append(m_pages);
    if (m_before.size() > mostBefore)
        m_before.removeFirst();
}

void PagesView::undo() {
    if (m_before.isEmpty())
        return;
    m_pages = m_before.takeLast();
    moveTo(m_current, true);
    emit changed();
}

void PagesView::turn(int quarters) {
    keep();
    for (Page &page : m_pages)
        if (page.isChosen)
            page.turns = (page.turns + quarters) & 3;
    viewport()->update();
    emit changed();
}

void PagesView::switchIn() {
    keep();
    // If some are in, all go; only then a second time brings them back.
    const bool anyIn =
        std::ranges::any_of(m_pages, [](const Page &page) { return page.isChosen && page.isIn; });
    for (Page &page : m_pages)
        if (page.isChosen)
            page.isIn = !anyIn;
    viewport()->update();
    emit changed();
}

/// Puts the chosen pages together before this one.
void PagesView::place(int before) {
    QList<Page> chosen;
    QList<Page> rest;
    int at = 0;
    for (int i = 0; i < m_pages.size(); ++i) {
        (m_pages.at(i).isChosen ? chosen : rest).append(m_pages.at(i));
        if (i < before && !m_pages.at(i).isChosen)
            ++at;
    }
    const int number = m_pages.at(m_current).number;
    const QList<Page> all = rest.first(at) + chosen + rest.sliced(at);
    if (all == m_pages)
        return;
    keep();
    m_pages = all;
    m_anchor = at;
    m_current = static_cast<int>(std::ranges::find(std::as_const(m_pages), number, &Page::number) -
                                 m_pages.cbegin());
    viewport()->update();
    m_soon.start();
    emit changed();
}

void PagesView::move(int by) {
    const auto first = std::ranges::find(std::as_const(m_pages), true, &Page::isChosen);
    if (first == m_pages.cend())
        return;
    const auto from = static_cast<int>(first - m_pages.cbegin());
    int before = 0;
    if (by < 0) {
        before = qMax(0, from + by);
    } else {
        // Over as many pages that stay.
        const qsizetype last = std::ranges::count(m_pages, false, &Page::isChosen);
        qsizetype passed =
            std::count_if(m_pages.cbegin(), first, [](const Page &page) { return !page.isChosen; });
        passed = qMin(last, passed + by);
        for (qsizetype seen = 0; before < m_pages.size() && seen < passed; ++before)
            seen += m_pages.at(before).isChosen ? 0 : 1;
    }
    place(before);
    moveTo(m_current, true);
}

void PagesView::chooseAll() {
    for (Page &page : m_pages)
        page.isChosen = true;
    viewport()->update();
}

void PagesView::moveTo(int page, bool extend) {
    if (m_pages.isEmpty())
        return;
    const int target = std::clamp(page, 0, static_cast<int>(m_pages.size()) - 1);
    const bool isMove = target != m_current;
    m_current = target;
    if (!extend || isMove) {
        if (!extend)
            m_anchor = m_current;
        const auto [from, to] = std::minmax(m_anchor, m_current);
        for (int i = 0; i < m_pages.size(); ++i)
            m_pages[i].isChosen = i >= from && i <= to;
    }
    const QRect place = rectOf(m_current);
    QScrollBar *bar = verticalScrollBar();
    if (place.top() < 0)
        bar->setValue(bar->value() + place.top());
    else if (place.bottom() > viewport()->height())
        bar->setValue(bar->value() + place.bottom() - viewport()->height());
    viewport()->update();
}

// ---- Where everything is ----

int PagesView::side() const {
    return px(sides.at(static_cast<size_t>(m_size)));
}

QSize PagesView::cell() const {
    const int lines = m_files.size() > 1 ? 2 : 1;
    return {side() + px(gapWidth), side() + px(gapWidth) + lines * px(captionHeight)};
}

int PagesView::columns() const {
    return qMax(1, viewport()->width() / cell().width());
}

QRect PagesView::rectOf(int page) const {
    const QSize size = cell();
    const int count = columns();
    // The columns share what is left over.
    const int width = viewport()->width() / count;
    const int left = page % count * width + (width - size.width()) / 2;
    return {QPoint(left, page / count * size.height() - verticalScrollBar()->value()), size};
}

int PagesView::pageAt(const QPoint &point) const {
    const int width = viewport()->width() / columns();
    const int row = (point.y() + verticalScrollBar()->value()) / cell().height();
    const int page = row * columns() + qMin(point.x() / width, columns() - 1);
    return point.y() >= 0 && page < m_pages.size() && rectOf(page).contains(point) ? page : -1;
}

int PagesView::gapAt(const QPoint &point) const {
    const int width = viewport()->width() / columns();
    const int row = qMax(0, point.y() + verticalScrollBar()->value()) / cell().height();
    const int column = std::clamp((point.x() + width / 2) / width, 0, columns());
    return std::clamp(row * columns() + column, 0, static_cast<int>(m_pages.size()));
}

void PagesView::relayout() {
    const int rows = (static_cast<int>(m_pages.size()) + columns() - 1) / columns();
    verticalScrollBar()->setSingleStep(cell().height() / 3);
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setRange(0, qMax(0, rows * cell().height() - viewport()->height()));
    viewport()->update();
    m_soon.start();
}

void PagesView::zoom(int steps) {
    const int size = std::clamp(m_size + steps, 0, static_cast<int>(sides.size()) - 1);
    if (size == m_size)
        return;
    m_size = size;
    relayout();
    moveTo(m_current, true);
}

void PagesView::resizeEvent(QResizeEvent *) {
    relayout();
}

void PagesView::scrollContentsBy(int, int) {
    viewport()->update();
    m_soon.start();
}

/// The pages that can be seen, and then those of the next screen.
void PagesView::askForPictures() {
    if (!m_painter)
        return;
    const int pixels = qCeil(side() * devicePixelRatioF());
    const int first = verticalScrollBar()->value() / cell().height() * columns();
    const int count = (viewport()->height() / cell().height() + 2) * columns();
    QList<PagePainter::Wish> wishes;
    const auto last = static_cast<int>(m_pages.size());
    for (int i = first; i < qMin(first + 2 * count, last); ++i) {
        const Page &page = m_pages.at(i);
        const auto drawn = m_drawn.constFind({page.file, page.page});
        if (drawn == m_drawn.cend() || drawn->side != pixels)
            wishes.append({page.file, page.page, pixels});
    }
    // Not all pages of a long book at once.
    constexpr qsizetype most = 600;
    if (m_drawn.size() > most) {
        QSet<QPair<int, int>> near;
        for (int i = qMax(0, first - 2 * count); i < qMin(first + 3 * count, last); ++i)
            near.insert({m_pages.at(i).file, m_pages.at(i).page});
        m_drawn.removeIf([&](const QHash<QPair<int, int>, Drawn>::iterator &one) {
            return !near.contains(one.key());
        });
    }
    m_painter->setWishes(wishes);
}

// ---- The look ----

void PagesView::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const Colors &colors = Theme::the().colors();
    if (m_pages.isEmpty()) {
        painter.setFont(uiFont(14));
        painter.setPen(colors.second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    const int first = verticalScrollBar()->value() / cell().height() * columns();
    for (int i = first; i < m_pages.size(); ++i) {
        const QRect place = rectOf(i);
        if (place.top() > event->rect().bottom())
            break;
        if (place.intersects(event->rect()))
            paintPage(painter, i);
    }
    if (m_gap >= 0) {
        // At the end of a line it stands behind the last page, not before the first of the next.
        const bool isBehind = m_gap == m_pages.size() || (m_gap > 0 && m_gap % columns() == 0 &&
                                                          pageAt(m_draggedTo) == m_gap - 1);
        const QRect place = rectOf(isBehind ? m_gap - 1 : m_gap);
        const int x = isBehind ? place.right() + 1 : place.left();
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(
            QRectF(x - pxf(1.5), place.top() + pxf(4), pxf(3), side() + px(gapWidth) - pxf(8)),
            pxf(1.5), pxf(1.5));
    }
}

void PagesView::paintPage(QPainter &painter, int number) const {
    const Colors &colors = Theme::the().colors();
    const Page &page = m_pages.at(number);
    const QRect whole = rectOf(number).adjusted(px(2), px(2), -px(2), -px(2));
    if (page.isChosen) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(withAlpha(colors.accent, hasFocus() ? 0.28 : 0.16));
        painter.drawRoundedRect(whole, pxf(8), pxf(8));
    }
    if (number == m_current && hasFocus()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(colors.accent, pxf(1.5)));
        painter.drawRoundedRect(QRectF(whole).adjusted(1, 1, -1, -1), pxf(8), pxf(8));
    }
    const QRectF room(whole.left() + (whole.width() - side()) / 2.0, whole.top() + pxf(5), side(),
                      side());
    const auto drawn = m_drawn.constFind({page.file, page.page});
    const bool hasPicture = drawn != m_drawn.cend() && !drawn->picture.isNull();
    // A sheet of paper until the picture is there.
    const QSizeF paper = (hasPicture ? QSizeF(drawn->picture.size()) : QSizeF(210, 297))
                             .scaled(room.size(), Qt::KeepAspectRatio);
    painter.save();
    painter.setOpacity(page.isIn ? 1 : 0.22);
    painter.translate(room.center());
    painter.rotate(90 * page.turns);
    const QRectF sheet(QPointF(-paper.width() / 2, -paper.height() / 2), paper);
    if (hasPicture)
        painter.drawPixmap(sheet, drawn->picture, QRectF(drawn->picture.rect()));
    else
        painter.fillRect(sheet, Qt::white);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(colors.tint(0.25), 1));
    painter.drawRect(sheet);
    painter.restore();

    QFont font = uiFont(12, page.isChosen ? Weight::Medium : Weight::Normal);
    font.setStrikeOut(!page.isIn);
    painter.setFont(font);
    painter.setPen(page.isIn ? colors.text : colors.second);
    const QRect caption(whole.left() + px(4), qCeil(room.bottom()) + px(4), whole.width() - px(8),
                        px(captionHeight) - px(3));
    painter.drawText(caption, Qt::AlignCenter, QString::number(page.number + 1));
    if (m_files.size() > 1) {
        painter.setFont(uiFont(12));
        painter.setPen(colors.second);
        const QString name = readable(nameOf(m_files.at(page.file)->path()));
        painter.drawText(caption.translated(0, px(captionHeight) - px(3)), Qt::AlignCenter,
                         painter.fontMetrics().elidedText(name, Qt::ElideMiddle, caption.width()));
    }
}

// ---- Keys ----

bool PagesView::handleKey(QKeyEvent *event) {
    const bool extend = event->modifiers() & Qt::ShiftModifier;
    const bool moves = event->modifiers() & Qt::AltModifier;
    const bool control = event->modifiers() & Qt::ControlModifier;
    const auto go = [&](int by) {
        if (moves)
            move(by);
        else
            moveTo(std::clamp(m_current + by, 0, static_cast<int>(m_pages.size()) - 1), extend);
        return true;
    };
    const int page = qMax(1, viewport()->height() / cell().height()) * columns();
    switch (latinKey(event)) {
    case Qt::Key_Right:
        return go(1);
    case Qt::Key_Left:
        return go(-1);
    case Qt::Key_Down:
        // Below the last line there is nothing, but a shorter last line can be reached.
        return m_current / columns() == (m_pages.size() - 1) / columns() || go(columns());
    case Qt::Key_Up:
        return m_current < columns() || go(-columns());
    case Qt::Key_PageDown:
        return go(page);
    case Qt::Key_PageUp:
        return go(-page);
    case Qt::Key_Home:
        return go(-static_cast<int>(m_pages.size()));
    case Qt::Key_End:
        return go(static_cast<int>(m_pages.size()));
    case Qt::Key_A:
        if (control)
            chooseAll();
        return control;
    case Qt::Key_Z:
        if (control)
            undo();
        return control;
    case Qt::Key_R:
        if (!control)
            turn(extend ? -1 : 1);
        return !control;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
    case Qt::Key_Space:
    case Qt::Key_F8:
        switchIn();
        return true;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoom(1);
        return true;
    case Qt::Key_Minus:
        zoom(-1);
        return true;
    default:
        return false;
    }
}

void PagesView::keyPressEvent(QKeyEvent *event) {
    if (m_pages.isEmpty() || !handleKey(event))
        event->ignore();
}

void PagesView::focusInEvent(QFocusEvent *) {
    viewport()->update();
}

void PagesView::focusOutEvent(QFocusEvent *) {
    viewport()->update();
}

// ---- The mouse ----

void PagesView::mousePressEvent(QMouseEvent *event) {
    const int page = pageAt(event->position().toPoint());
    m_wasChosen = -1;
    if (page < 0)
        return;
    if (event->button() == Qt::RightButton) {
        if (!m_pages.at(page).isChosen)
            moveTo(page, false);
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    if (event->modifiers() & Qt::ControlModifier) {
        m_pages[page].isChosen = !m_pages.at(page).isChosen;
        m_current = m_anchor = page;
        viewport()->update();
        return;
    }
    if (m_pages.at(page).isChosen && !(event->modifiers() & Qt::ShiftModifier))
        m_wasChosen = page;
    else
        moveTo(page, event->modifiers() & Qt::ShiftModifier);
    m_pressedAt = event->position().toPoint();
    m_isPressed = true;
}

void PagesView::mouseMoveEvent(QMouseEvent *event) {
    const QPoint point = event->position().toPoint();
    if (!m_isPressed ||
        (m_gap < 0 && (point - m_pressedAt).manhattanLength() < QApplication::startDragDistance()))
        return;
    if (m_gap < 0)
        viewport()->setCursor(Qt::ClosedHandCursor);
    dragTo(point);
}

void PagesView::dragTo(const QPoint &point) {
    m_draggedTo = point;
    // Near an edge it goes on by itself.
    const int edge = px(28);
    const int beyond = point.y() < edge ? point.y() - edge
                       : point.y() > viewport()->height() - edge
                           ? point.y() + edge - viewport()->height()
                           : 0;
    if (beyond == 0)
        m_scroll.stop();
    else if (!m_scroll.isActive())
        m_scroll.start();
    verticalScrollBar()->setValue(verticalScrollBar()->value() + beyond / 3);
    m_gap = gapAt(point);
    viewport()->update();
}

void PagesView::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || !m_isPressed)
        return;
    m_isPressed = false;
    m_scroll.stop();
    viewport()->unsetCursor();
    if (const int gap = std::exchange(m_gap, -1); gap >= 0) {
        place(gap);
        viewport()->update();
    } else if (m_wasChosen >= 0) {
        moveTo(m_wasChosen, false);
    }
}

void PagesView::wheelEvent(QWheelEvent *event) {
    if (event->modifiers() & Qt::ControlModifier) {
        if (event->angleDelta().y() != 0)
            zoom(event->angleDelta().y() > 0 ? 1 : -1);
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void PagesView::contextMenuEvent(QContextMenuEvent *event) {
    const auto chosen = std::ranges::count(m_pages, true, &Page::isChosen);
    if (chosen == 0)
        return;
    const bool anyIn =
        std::ranges::any_of(m_pages, [](const Page &page) { return page.isChosen && page.isIn; });
    auto *menu = new Menu(this, chosen == 1 ? tr("Page %1").arg(m_pages.at(m_current).number + 1)
                                            : tr("%1 pages").arg(formatCount(chosen)));
    menu->addEntry(tr("Turn to the Right"), Icon::TurnRight, [this] { turn(1); }, u"R"_s);
    menu->addEntry(tr("Turn to the Left"), Icon::TurnLeft, [this] { turn(-1); }, tr("Shift+R"));
    menu->addSeparator();
    menu->addEntry(
        anyIn ? tr("Leave Out") : tr("Take Again"), anyIn ? Icon::Minus : Icon::Plus,
        [this] { switchIn(); }, tr("Del"));
    menu->addSeparator();
    menu->addEntry(tr("Move Forward"), Icon::ArrowLeft, [this] { move(-1); }, tr("Alt+Left"));
    menu->addEntry(tr("Move Back"), Icon::ArrowRight, [this] { move(1); }, tr("Alt+Right"));
    menu->openAt(event->globalPos());
}
