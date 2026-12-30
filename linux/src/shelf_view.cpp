#include "shelf_view.h"

#include "clipboard.h"
#include "file_drag.h"
#include "files_outside.h"
#include "format.h"
#include "icons.h"
#include "latin_key.h"
#include "theme.h"
#include "thin_scroll_bar.h"
#include "thumbnails.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {
constexpr int itemHeight = 34;
constexpr int titleHeight = 32;
constexpr int margin = 6;
constexpr int nameLeft = 46;

Thumbnails::Wish wishFor(const QByteArray &path, const Shelf::Fact &fact) {
    return {path, fact.modified, fact.size};
}

bool isPictured(const QByteArray &path, const Shelf::Fact &fact) {
    return fact.exists && !fact.folder && fact.size > 0 &&
           Thumbnails::isPossible(readable(nameOf(path)));
}
} // namespace

ShelfView::ShelfView(Shelf &shelf, QWidget *parent) : QAbstractScrollArea(parent), m_shelf(shelf) {
    setFrameShape(QFrame::NoFrame);
    // A click must not take the keys away from the files.
    setFocusPolicy(Qt::NoFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAcceptDrops(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&shelf, &Shelf::changed, this, &ShelfView::rebuild);
    connect(&shelf, &Shelf::looked, viewport(), qOverload<>(&QWidget::update));
    connect(&Theme::the(), &Theme::changed, this, &ShelfView::rebuild);
    connect(&Thumbnails::the(), &Thumbnails::ready, this, [this](const QByteArray &path) {
        if (const QRect where = rectOf(path); !where.isEmpty())
            viewport()->update(where);
    });
    rebuild();
}

void ShelfView::rebuild() {
    m_lines.clear();
    int top = px(margin);
    const QList<ShelfSection> &sections = m_shelf.sections();
    const bool titled = sections.size() > 1 || !sections.constFirst().name.isEmpty();
    for (int section = 0; section < sections.size(); ++section) {
        if (titled) {
            m_lines.append({section, -1, {}, top, px(titleHeight)});
            top += px(titleHeight);
        }
        const QList<QByteArray> &paths = sections.at(section).paths;
        for (int i = 0; i < paths.size() && !sections.at(section).folded; ++i) {
            m_lines.append({section, i, paths.at(i), top, px(itemHeight)});
            top += px(itemHeight);
        }
        top += px(titled ? 6 : 0);
    }
    const QList<QByteArray> there = visible();
    m_selected.removeIf([&](const QByteArray &path) { return !there.contains(path); });
    if (!there.contains(m_cursor))
        m_cursor.clear();
    m_hovered = -1;
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(itemHeight));
    verticalScrollBar()->setRange(0, qMax(0, contentHeight() - viewport()->height()));
    viewport()->update();
}

int ShelfView::contentHeight() const {
    return m_lines.isEmpty() ? 0
                             : m_lines.constLast().top + m_lines.constLast().height + px(margin);
}

void ShelfView::resizeEvent(QResizeEvent *) {
    rebuild();
}

// ---- What is where ----

int ShelfView::lineAt(int y) const {
    const int at = y + verticalScrollBar()->value();
    for (int i = 0; i < m_lines.size(); ++i)
        if (at >= m_lines.at(i).top && at < m_lines.at(i).top + m_lines.at(i).height)
            return i;
    return -1;
}

int ShelfView::lineOf(const QByteArray &path) const {
    for (int i = 0; i < m_lines.size() && !path.isEmpty(); ++i)
        if (m_lines.at(i).path == path)
            return i;
    return -1;
}

QRect ShelfView::rectOf(const QByteArray &path) const {
    const int line = lineOf(path);
    return line < 0 ? QRect()
                    : QRect(0, m_lines.at(line).top - verticalScrollBar()->value(),
                            viewport()->width(), m_lines.at(line).height);
}

QRect ShelfView::iconRect() const {
    const QRect where = rectOf(m_cursor);
    return where.isEmpty() ? QRect() : QRect(px(14), where.top(), px(26), where.height());
}

QList<QByteArray> ShelfView::visible() const {
    QList<QByteArray> paths;
    for (const Line &line : m_lines)
        if (line.index >= 0)
            paths.append(line.path);
    return paths;
}

QList<QByteArray> ShelfView::chosen() const {
    QList<QByteArray> chosen = visible();
    chosen.removeIf([this](const QByteArray &path) { return !m_selected.contains(path); });
    return chosen;
}

QList<QByteArray> ShelfView::chosenOrAll() const {
    const QList<QByteArray> chosen = this->chosen();
    return chosen.isEmpty() ? m_shelf.paths() : chosen;
}

// ---- Selecting ----

void ShelfView::show(const QByteArray &path) {
    const int at = lineOf(path);
    if (at < 0)
        return;
    const Line &line = m_lines.at(at);
    QScrollBar *bar = verticalScrollBar();
    if (line.top < bar->value())
        bar->setValue(line.top - px(margin));
    else if (line.top + line.height > bar->value() + viewport()->height())
        bar->setValue(line.top + line.height + px(margin) - viewport()->height());
}

void ShelfView::select(const QByteArray &path, Qt::KeyboardModifiers held) {
    const QList<QByteArray> there = visible();
    if (held & Qt::ShiftModifier && there.contains(m_anchor)) {
        const qsizetype from = there.indexOf(m_anchor);
        const qsizetype to = there.indexOf(path);
        m_selected.clear();
        for (qsizetype i = qMin(from, to); i <= qMax(from, to); ++i)
            m_selected.insert(there.at(i));
    } else {
        if (!(held & Qt::ControlModifier)) {
            m_selected = {path};
        } else if (!m_selected.remove(path)) {
            m_selected.insert(path);
        }
        m_anchor = path;
    }
    m_cursor = path;
    show(path);
    viewport()->update();
}

void ShelfView::setCursor(const QByteArray &path) {
    if (lineOf(path) >= 0)
        select(path, {});
}

QByteArray ShelfView::beside(int by) const {
    const QList<QByteArray> there = visible();
    const qsizetype at = there.indexOf(m_cursor) + by;
    return at >= 0 && at < there.size() ? there.at(at) : QByteArray();
}

bool ShelfView::moveCursor(int by) {
    const QByteArray next = beside(by);
    if (next.isEmpty())
        return false;
    select(next, {});
    return true;
}

void ShelfView::takeKeys() {
    if (m_cursor.isEmpty() && visibleCount() > 0)
        select(visible().constFirst(), {});
    setFocus();
}

void ShelfView::focusInEvent(QFocusEvent *) {
    viewport()->update();
    emit keysTaken(true);
}

void ShelfView::focusOutEvent(QFocusEvent *) {
    viewport()->update();
    emit keysTaken(false);
}

bool ShelfView::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const Qt::KeyboardModifiers held = key->modifiers() & ~Qt::KeypadModifier;
        const int letter = latinKey(key);
        const bool alt =
            held == Qt::AltModifier && (letter == Qt::Key_Up || letter == Qt::Key_Down);
        const bool ctrl =
            held == Qt::ControlModifier && (letter == Qt::Key_A || letter == Qt::Key_C ||
                                            letter == Qt::Key_X || letter == Qt::Key_V);
        event->setAccepted(isKeyOfPanel(key) || alt || ctrl);
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void ShelfView::keyPressEvent(QKeyEvent *event) {
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    const bool alt = held == Qt::AltModifier;
    const bool ctrl = held == Qt::ControlModifier;
    const QList<QByteArray> there = visible();
    const auto go = [&](qsizetype to) {
        if (!there.isEmpty())
            select(there.at(qBound<qsizetype>(0, to, there.size() - 1)), held & Qt::ShiftModifier);
    };
    const qsizetype now = there.indexOf(m_cursor);
    const int page = qMax(1, viewport()->height() / px(itemHeight) - 1);
    switch (latinKey(event)) {
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const int by = event->key() == Qt::Key_Up ? -1 : 1;
        if (alt) {
            m_shelf.shift(chosen(), by);
            show(m_cursor);
        } else {
            go(now + by);
        }
        return;
    }
    case Qt::Key_Home:
        go(0);
        return;
    case Qt::Key_End:
        go(there.size() - 1);
        return;
    case Qt::Key_PageUp:
        go(now - page);
        return;
    case Qt::Key_PageDown:
        go(now + page);
        return;
    case Qt::Key_A:
        if (!ctrl)
            break;
        m_selected = QSet<QByteArray>(there.begin(), there.end());
        viewport()->update();
        return;
    case Qt::Key_C:
    case Qt::Key_X:
        if (!ctrl)
            break;
        if (const QList<QByteArray> paths = chosen(); !paths.isEmpty())
            emit clipboardWanted(paths, latinKey(event) == Qt::Key_X);
        return;
    case Qt::Key_V:
        if (!ctrl)
            break;
        m_shelf.put(filesOnClipboard().paths, {m_shelf.latest(), -1});
        return;
    case Qt::Key_Space:
        if (!m_cursor.isEmpty())
            emit viewWanted();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (held == Qt::NoModifier && !m_cursor.isEmpty())
            emit openWanted(m_cursor);
        return;
    case Qt::Key_F5:
    case Qt::Key_F6:
        emit transferWanted(event->key() == Qt::Key_F6);
        return;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
    case Qt::Key_F8:
        if (const QList<QByteArray> gone = chosen(); !gone.isEmpty()) {
            // The cursor goes to what comes after them.
            QByteArray next;
            for (qsizetype i = now; i < there.size() && next.isEmpty(); ++i)
                if (i >= 0 && !m_selected.contains(there.at(i)))
                    next = there.at(i);
            for (qsizetype i = now; i >= 0 && next.isEmpty(); --i)
                if (!m_selected.contains(there.at(i)))
                    next = there.at(i);
            emit removeWanted(gone);
            setCursor(next);
        }
        return;
    case Qt::Key_Menu:
        emit menuWanted(viewport()->mapToGlobal(rectOf(m_cursor).center()));
        return;
    case Qt::Key_Escape:
    case Qt::Key_Tab:
        emit keysReturned();
        return;
    default:
        break;
    }
    // Not what the scroll area makes of it: the window has more keys.
    event->ignore();
}

// ---- The mouse ----

bool ShelfView::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave && m_hovered >= 0) {
        m_hovered = -1;
        viewport()->update();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void ShelfView::mousePressEvent(QMouseEvent *event) {
    const int at = lineAt(event->position().toPoint().y());
    m_pressed.clear();
    m_clickSelects = false;
    if (at < 0) {
        if (event->button() == Qt::LeftButton) {
            m_selected.clear();
            viewport()->update();
        }
        return;
    }
    const Line line = m_lines.at(at);
    if (line.index < 0) {
        if (event->button() == Qt::LeftButton)
            m_shelf.setFolded(line.section, !m_shelf.sections().at(line.section).folded);
        return;
    }
    if (event->button() == Qt::RightButton) {
        if (!m_selected.contains(line.path))
            select(line.path, {});
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    m_pressed = line.path;
    m_pressedAt = event->position().toPoint();
    // Several selected ones may be dragged from here, so they stay selected until the release.
    m_clickSelects = m_selected.contains(line.path) && event->modifiers() == Qt::NoModifier;
    if (!m_clickSelects)
        select(line.path, event->modifiers());
}

void ShelfView::mouseMoveEvent(QMouseEvent *event) {
    const QPoint at = event->position().toPoint();
    if (!(event->buttons() & Qt::LeftButton)) {
        const int line = lineAt(at.y());
        if (line != m_hovered) {
            m_hovered = line;
            viewport()->update();
        }
        return;
    }
    if (m_pressed.isEmpty() ||
        (at - m_pressedAt).manhattanLength() < QApplication::startDragDistance())
        return;
    const QList<QByteArray> paths =
        m_selected.contains(m_pressed) ? chosen() : QList<QByteArray>{m_pressed};
    m_pressed.clear();
    dragFiles(this, paths, DragFrom::Shelf);
}

void ShelfView::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && m_clickSelects && !m_pressed.isEmpty())
        select(m_pressed, {});
    m_pressed.clear();
    m_clickSelects = false;
}

void ShelfView::mouseDoubleClickEvent(QMouseEvent *event) {
    const int at = lineAt(event->position().toPoint().y());
    if (event->button() == Qt::LeftButton && at >= 0 && m_lines.at(at).index >= 0)
        emit openWanted(m_lines.at(at).path);
    else
        mousePressEvent(event);
}

void ShelfView::contextMenuEvent(QContextMenuEvent *event) {
    const int at = lineAt(event->pos().y());
    if (at >= 0 && m_lines.at(at).index < 0)
        emit sectionMenuWanted(m_lines.at(at).section, event->globalPos());
    else
        emit menuWanted(event->globalPos());
}

// ---- Dropping ----

/// Between two items, by which half of an item the pointer is over.
Shelf::Spot ShelfView::spotAt(int y, int *mark) const {
    const int offset = verticalScrollBar()->value();
    int at = lineAt(y);
    if (at < 0)
        at = static_cast<int>(m_lines.size()) - 1;
    if (at < 0) {
        *mark = -1;
        return {0, -1};
    }
    const Line &line = m_lines.at(at);
    if (line.index < 0) {
        *mark = line.top + line.height - offset;
        return {line.section, m_shelf.sections().at(line.section).folded ? -1 : 0};
    }
    const bool below = y + offset > line.top + line.height / 2;
    *mark = line.top + (below ? line.height : 0) - offset;
    return {line.section, line.index + (below ? 1 : 0)};
}

void ShelfView::dragEnterEvent(QDragEnterEvent *event) {
    // What is in an archive has no address, and the shelf could not find it again.
    if (!event->mimeData()->hasUrls() || isFromArchive(event->mimeData()) ||
        pathsIn(event->mimeData()).isEmpty())
        return;
    m_dropping = true;
    event->setDropAction(Qt::CopyAction);
    event->accept();
    viewport()->update();
}

void ShelfView::dragMoveEvent(QDragMoveEvent *event) {
    spotAt(event->position().toPoint().y(), &m_dropMark);
    event->setDropAction(Qt::CopyAction);
    event->accept();
    viewport()->update();
}

void ShelfView::dragLeaveEvent(QDragLeaveEvent *) {
    m_dropping = false;
    m_dropMark = -1;
    viewport()->update();
}

void ShelfView::dropEvent(QDropEvent *event) {
    int mark = -1;
    const Shelf::Spot spot = spotAt(event->position().toPoint().y(), &mark);
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    dragLeaveEvent(nullptr);
    // The files stay where they are, so the program they come from must not delete them.
    event->setDropAction(Qt::CopyAction);
    event->accept();
    m_shelf.put(paths, spot);
}

// ---- Drawing ----

void ShelfView::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const int offset = verticalScrollBar()->value();
    for (const Line &line : std::as_const(m_lines)) {
        const QRect where(0, line.top - offset, viewport()->width(), line.height);
        if (!where.intersects(viewport()->rect()))
            continue;
        if (line.index < 0)
            paintSection(painter, line, where);
        else
            paintItem(painter, line, where);
    }
    if (m_shelf.count() == 0) {
        const int top = contentHeight() > 2 * px(margin) ? contentHeight() : 0;
        const QRect room = viewport()->rect().adjusted(px(20), top, -px(20), 0);
        const int icon = room.height() > px(150) ? px(34) : 0;
        painter.setFont(uiFont(13));
        const QString text = tr("Drag files here to take them along");
        const QRect words =
            painter.fontMetrics().boundingRect(room, Qt::AlignHCenter | Qt::TextWordWrap, text);
        const int tall = words.height() + (icon > 0 ? icon + px(10) : 0);
        const int start = room.top() + qMax(px(8), (room.height() - tall) / 2);
        if (icon > 0)
            drawIcon(painter, QRect(room.left(), start, room.width(), icon), Icon::Shelf, icon,
                     colors.tint(0.3));
        painter.setPen(colors.second);
        painter.drawText(room.adjusted(0, start + tall - words.height() - room.top(), 0, 0),
                         Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text);
    }
    if (m_dropping) {
        painter.setPen(QPen(colors.accent, pxf(1.5)));
        painter.setBrush(withAlpha(colors.accent, 0.06));
        painter.drawRoundedRect(QRectF(viewport()->rect()).adjusted(4, 2, -4, -2), px(8), px(8));
        if (m_dropMark >= 0 && m_shelf.count() > 0) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.accent);
            painter.drawRoundedRect(
                QRectF(px(12), m_dropMark - pxf(1), viewport()->width() - px(24), pxf(2)), pxf(1),
                pxf(1));
        }
    }
    painter.end();
    wantPictures();
}

void ShelfView::paintSection(QPainter &painter, const Line &line, const QRect &where) const {
    const Colors &colors = Theme::the().colors();
    const ShelfSection &section = m_shelf.sections().at(line.section);
    const bool hovered = m_hovered >= 0 && m_lines.at(m_hovered).top == line.top;
    if (hovered) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.05));
        painter.drawRoundedRect(QRectF(where).adjusted(px(8), 1, -px(8), -1), px(8), px(8));
    }
    drawIcon(painter, QRect(px(12), where.top(), px(18), where.height()),
             section.folded ? Icon::ChevronRight : Icon::ChevronDown, pxf(13), colors.icon);
    painter.setFont(uiFont(13, Weight::Bold));
    painter.setPen(colors.second);
    const QString count = formatCount(section.paths.size());
    const QRect text = where.adjusted(px(34), 0, -px(18), 0);
    const int room = text.width() - painter.fontMetrics().horizontalAdvance(count) - px(10);
    const QString name =
        section.name.isEmpty() ? tr("Section %1").arg(line.section + 1) : section.name;
    painter.drawText(text, Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(name, Qt::ElideRight, room));
    painter.setFont(uiFont(12));
    painter.drawText(text, Qt::AlignVCenter | Qt::AlignRight, count);
}

void ShelfView::paintItem(QPainter &painter, const Line &line, const QRect &where) const {
    const Colors &colors = Theme::the().colors();
    const Shelf::Fact fact = m_shelf.fact(line.path);
    const bool selected = m_selected.contains(line.path);
    const bool strong = selected && hasFocus();
    const bool gone = fact.known && !fact.exists;
    const bool hovered = m_hovered >= 0 && m_lines.at(m_hovered).top == line.top;
    const QRectF plate = QRectF(where).adjusted(px(8), 1, -px(8), -1);
    QColor fill;
    if (strong)
        fill = colors.accent;
    else if (selected)
        fill = withAlpha(colors.accent, 0.26);
    else if (hovered)
        fill = colors.tint(0.065);
    const bool ring = hasFocus() && line.path == m_cursor && m_selected.size() != 1;
    if (fill.isValid() || ring) {
        painter.setPen(ring ? QPen(strong ? colors.text : colors.accent, 1.5) : QPen(Qt::NoPen));
        painter.setBrush(fill.isValid() ? QBrush(fill) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(plate, px(8), px(8));
    }
    const QColor text = strong ? colors.onAccent : colors.text;
    const QColor second = strong ? withAlpha(colors.onAccent, 0.85) : colors.second;

    const QRect icon(px(14), where.top(), px(26), where.height());
    const QImage picture =
        isPictured(line.path, fact) ? Thumbnails::the().find(wishFor(line.path, fact)) : QImage();
    if (gone)
        painter.setOpacity(0.6);
    if (picture.isNull()) {
        const QString name = readable(nameOf(line.path));
        const QColor ink = !fact.folder ? second
                           : strong     ? colors.onAccent
                                        : mixed(colors.accent, colors.side, 0.12);
        drawIcon(painter, icon, fact.folder ? Icon::Folder : iconForName(name), pxf(18), ink);
    } else {
        const QSizeF size =
            QSizeF(picture.size()).scaled(icon.width(), px(24), Qt::KeepAspectRatio);
        const QRectF to(icon.center().x() + 0.5 - size.width() / 2,
                        icon.center().y() + 0.5 - size.height() / 2, size.width(), size.height());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(to, picture);
    }

    const QString note = gone          ? tr("Not found")
                         : fact.folder ? QString()
                         : fact.known  ? formatSize(fact.size)
                                       : QString();
    const QRect words = where.adjusted(px(nameLeft), 0, -px(18), 0);
    painter.setFont(uiFont(12));
    const int noteWidth =
        note.isEmpty() ? 0 : painter.fontMetrics().horizontalAdvance(note) + px(10);
    painter.setPen(gone && !strong ? colors.danger : second);
    painter.drawText(words, Qt::AlignVCenter | Qt::AlignRight, note);
    painter.setFont(uiFont(14, fact.folder ? Weight::Medium : Weight::Normal));
    painter.setPen(text);
    painter.drawText(words, Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(readable(nameOf(line.path)), Qt::ElideMiddle,
                                                      words.width() - noteWidth));
    painter.setOpacity(1);
}

void ShelfView::wantPictures() {
    const int side = qRound(px(26) * devicePixelRatioF());
    QList<Thumbnails::Wish> wishes;
    for (const Line &line : std::as_const(m_lines)) {
        const Shelf::Fact fact = m_shelf.fact(line.path);
        if (line.index < 0 || !isPictured(line.path, fact) ||
            !rectOf(line.path).intersects(viewport()->rect()))
            continue;
        const Thumbnails::Wish wish = wishFor(line.path, fact);
        if (!Thumbnails::the().isDone(wish, side))
            wishes.append(wish);
    }
    Thumbnails::the().want(this, wishes, side);
}
