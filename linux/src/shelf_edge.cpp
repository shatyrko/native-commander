#include "shelf_edge.h"

#include "clipboard.h"
#include "file_drag.h"
#include "files_outside.h"
#include "format.h"
#include "theme.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QPainter>
#include <QWindow>

using namespace Qt::StringLiterals;

namespace {
constexpr int narrow = 46;
constexpr int wide = 148;
constexpr int tall = 168;
constexpr int motionTime = 140;

void turn(QVariantAnimation &motion, bool on) {
    const double now = motion.currentValue().toDouble();
    motion.stop();
    motion.setStartValue(now);
    motion.setEndValue(on ? 1.0 : 0.0);
    motion.start();
}
} // namespace

ShelfEdge::ShelfEdge(const Shelf &shelf, QWidget *window) : QWidget(window), m_shelf(shelf) {
    setAcceptDrops(true);
    setAccessibleName(tr("Drop Zone"));
    hide();
    for (QVariantAnimation *motion : {&m_fade, &m_widen}) {
        motion->setDuration(motionTime);
        motion->setEasingCurve(QEasingCurve::OutCubic);
        motion->setStartValue(0.0);
        motion->setEndValue(0.0);
        connect(motion, &QVariantAnimation::valueChanged, this, &ShelfEdge::place);
    }
    connect(&m_fade, &QVariantAnimation::finished, this, [this] {
        if (!m_wanted)
            hide();
    });
    window->installEventFilter(this);
}

void ShelfEdge::setUseful(bool useful) {
    m_useful = useful;
    if (!useful)
        come(false);
}

void ShelfEdge::setRoom(const QRect &room) {
    m_room = room;
    place();
}

void ShelfEdge::come(bool wanted) {
    if (wanted == m_wanted)
        return;
    m_wanted = wanted;
    if (wanted) {
        place();
        show();
        raise();
    } else {
        setOver(false);
    }
    turn(m_fade, wanted);
}

void ShelfEdge::setOver(bool over) {
    if (over == m_over)
        return;
    m_over = over;
    turn(m_widen, over);
}

void ShelfEdge::place() {
    const int width = px(narrow) + qRound(m_widen.currentValue().toDouble() * px(wide - narrow));
    const int height = qMin(px(tall), m_room.height() - px(16));
    // It comes a little from the side.
    const int away = qRound((1 - m_fade.currentValue().toDouble()) * px(14));
    setGeometry(m_room.right() + 1 - width - px(8) + away,
                m_room.top() + (m_room.height() - height) / 2, width, height);
    update();
}

bool ShelfEdge::eventFilter(QObject *watched, QEvent *event) {
    if (watched == parentWidget()) {
        // Only the window of the system hears when a drag comes into it and when it ends. It is
        // there as soon as the widget is shown.
        QWindow *window = parentWidget()->windowHandle();
        if (event->type() == QEvent::Show && window)
            window->installEventFilter(this);
        return false;
    }
    switch (event->type()) {
    case QEvent::DragEnter: {
        const QMimeData *files = static_cast<QDragEnterEvent *>(event)->mimeData();
        come(m_useful && files->hasUrls() && !isFromShelf(files) && !isFromArchive(files) &&
             !pathsIn(files).isEmpty());
        break;
    }
    case QEvent::DragLeave:
    case QEvent::Drop:
        come(false);
        break;
    default:
        break;
    }
    return false;
}

void ShelfEdge::dragEnterEvent(QDragEnterEvent *event) {
    // On its way out it takes nothing more.
    if (!m_wanted)
        return;
    setOver(true);
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void ShelfEdge::dragLeaveEvent(QDragLeaveEvent *) {
    setOver(false);
}

void ShelfEdge::dropEvent(QDropEvent *event) {
    // The files stay where they are, so the program they come from must not delete them.
    event->setDropAction(Qt::CopyAction);
    event->accept();
    emit dropped(pathsIn(event->mimeData()));
}

void ShelfEdge::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    const double over = m_widen.currentValue().toDouble();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(m_fade.currentValue().toDouble());
    const QRectF card = QRectF(rect()).adjusted(1, 1, -1, -1);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(m_over ? colors.accent : colors.tint(0.2), m_over ? pxf(1.5) : 1));
    painter.drawRoundedRect(card, px(12), px(12));
    if (m_over) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(withAlpha(colors.accent, 0.1));
        painter.drawRoundedRect(card, px(12), px(12));
    }

    const int icon = px(20);
    const int count = m_shelf.count();
    const int words = px(20);
    const int lines = over > 0 ? 2 : (count > 0 ? 1 : 0);
    const int top = (height() - icon - lines * words - (lines > 0 ? px(6) : 0)) / 2;
    drawIcon(painter, QRect(0, top, width(), icon), Icon::Shelf, icon,
             m_over ? colors.accent : colors.icon);
    QRect line(0, top + icon + px(6), width(), words);
    if (over > 0) {
        // The words come when there is room for them.
        painter.setOpacity(painter.opacity() * qMax(0.0, over * 2 - 1));
        painter.setFont(uiFont(13, Weight::Bold));
        painter.setPen(colors.text);
        painter.drawText(line, Qt::AlignCenter, tr("Drop Zone"));
        line.translate(0, words);
    }
    if (count > 0 || over > 0) {
        painter.setFont(uiFont(12));
        painter.setPen(colors.second);
        const QString items = count == 1 ? tr("1 item") : tr("%1 items").arg(formatCount(count));
        painter.drawText(line, Qt::AlignCenter,
                         over <= 0    ? formatCount(count)
                         : count == 0 ? tr("Take along")
                                      : items);
    }
}
