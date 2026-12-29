#include "tab_strip.h"

#include "icons.h"
#include "theme.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QPainter>

TabStrip::TabStrip(QWidget *parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize TabStrip::sizeHint() const {
    return {px(200), px(34)};
}

QSize TabStrip::minimumSizeHint() const {
    return {px(60), px(34)};
}

void TabStrip::setTabs(const QStringList &titles, int current) {
    m_titles = titles;
    m_current = current;
    m_hovered = m_pressed = -1;
    m_dragging = false;
    update();
}

void TabStrip::setOn(bool active) {
    m_active = active;
    update();
}

double TabStrip::tabWidth() const {
    const double room = width() - pxf(36);
    return qMin(pxf(200), room / qMax(1.0, static_cast<double>(m_titles.size())));
}

QRectF TabStrip::tabRect(int index) const {
    return {index * tabWidth(), pxf(3), tabWidth() - pxf(4), height() - pxf(6)};
}

QRectF TabStrip::closeRect(int index) const {
    const QRectF tab = tabRect(index);
    return {tab.right() - pxf(24), tab.center().y() - pxf(9), pxf(18), pxf(18)};
}

QRectF TabStrip::plusRect() const {
    return {static_cast<double>(m_titles.size()) * tabWidth() + pxf(2), pxf(3), pxf(28),
            height() - pxf(6)};
}

int TabStrip::tabAt(const QPointF &position) const {
    for (int index = 0; index < m_titles.size(); ++index)
        if (tabRect(index).contains(position))
            return index;
    return -1;
}

void TabStrip::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    const bool painted = m_active && Theme::the().paneStyle() == Theme::PaneStyle::Painted;
    const QColor ink = painted ? colors.onAccent : colors.text;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool wideEnough = tabWidth() > pxf(70);

    const auto draw = [&](int index, double shift) {
        const QRectF tab = tabRect(index).translated(shift, 0);
        const bool current = index == m_current;
        const bool hovered = index == m_hovered;
        painter.setPen(Qt::NoPen);
        if (current || hovered) {
            painter.setBrush(withAlpha(ink, current ? 0.13 : 0.06));
            painter.drawRoundedRect(tab, pxf(8), pxf(8));
        }
        const bool close = wideEnough && (hovered || current);
        QRectF text = tab.adjusted(pxf(12), 0, close ? -pxf(28) : -pxf(10), 0);
        painter.setFont(uiFont(13, current ? Weight::Bold : Weight::Medium));
        painter.setPen(withAlpha(ink, current ? 0.95 : 0.68));
        const QString title = painter.fontMetrics().elidedText(m_titles.at(index), Qt::ElideMiddle,
                                                               static_cast<int>(text.width()));
        painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft, title);
        if (close) {
            const QRectF cross = closeRect(index).translated(shift, 0);
            const bool over = hovered && m_hoverClose;
            if (over) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(colors.danger);
                painter.drawEllipse(cross);
            }
            drawIcon(painter, cross, Icon::X, pxf(12),
                     over ? QColor(Qt::white) : withAlpha(ink, 0.7));
        }
    };
    for (int index = 0; index < m_titles.size(); ++index)
        if (!m_dragging || index != m_pressed)
            draw(index, 0);
    if (m_dragging)
        draw(m_pressed, m_dragX - m_pressedX);

    const QRectF plus = plusRect();
    if (m_hoverPlus) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(withAlpha(ink, 0.08));
        painter.drawRoundedRect(plus, pxf(8), pxf(8));
    }
    drawIcon(painter, plus, Icon::Plus, pxf(16), withAlpha(ink, 0.86));
}

void TabStrip::mousePressEvent(QMouseEvent *event) {
    const int index = tabAt(event->position());
    m_pressed = event->button() == Qt::LeftButton ? index : -1;
    m_pressedX = event->position().x();
    if (event->button() == Qt::MiddleButton && index >= 0)
        emit closeWanted(index);
}

void TabStrip::mouseMoveEvent(QMouseEvent *event) {
    const QPointF position = event->position();
    if (m_pressed >= 0) {
        m_dragX = position.x();
        if (qAbs(m_dragX - m_pressedX) > QApplication::startDragDistance())
            m_dragging = true;
        if (!m_dragging)
            return;
        const double middle = tabRect(m_pressed).center().x() + m_dragX - m_pressedX;
        const int count = static_cast<int>(m_titles.size());
        const int target = qBound(0, static_cast<int>(middle / tabWidth()), count - 1);
        if (target != m_pressed) {
            // The tab stays under the pointer while its place changes.
            m_pressedX += (target - m_pressed) * tabWidth();
            m_titles.move(m_pressed, target);
            const int from = m_pressed;
            if (m_current == from)
                m_current = target;
            else if (from < m_current && target >= m_current)
                --m_current;
            else if (from > m_current && target <= m_current)
                ++m_current;
            m_pressed = m_hovered = target;
            const double pressedX = m_pressedX;
            const int current = m_current;
            emit moved(from, target);
            // The pane answers with setTabs, which forgets the drag.
            m_pressed = m_hovered = target;
            m_pressedX = pressedX;
            m_current = current;
            m_dragging = true;
        }
        update();
        return;
    }
    const int hovered = tabAt(position);
    const bool close = hovered >= 0 && closeRect(hovered).contains(position);
    const bool plus = plusRect().contains(position);
    if (hovered != m_hovered || close != m_hoverClose || plus != m_hoverPlus) {
        m_hovered = hovered;
        m_hoverClose = close;
        m_hoverPlus = plus;
        update();
    }
}

void TabStrip::mouseReleaseEvent(QMouseEvent *event) {
    const int pressed = m_pressed;
    const bool dragged = m_dragging;
    m_pressed = -1;
    m_dragging = false;
    update();
    if (event->button() != Qt::LeftButton || dragged)
        return;
    if (plusRect().contains(event->position()))
        emit newWanted();
    else if (pressed >= 0 && pressed == tabAt(event->position())) {
        if (tabWidth() > pxf(70) && closeRect(pressed).contains(event->position()))
            emit closeWanted(pressed);
        else
            emit chosen(pressed);
    }
}

void TabStrip::leaveEvent(QEvent *) {
    m_hovered = -1;
    m_hoverPlus = m_hoverClose = false;
    update();
}

void TabStrip::contextMenuEvent(QContextMenuEvent *event) {
    const int index = tabAt(event->pos());
    if (index >= 0)
        emit menuWanted(index, event->globalPos());
}
