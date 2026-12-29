#include "thin_scroll_bar.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

ThinScrollBar::ThinScrollBar(QAbstractScrollArea *area) : QWidget(area), m_area(area) {
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->installEventFilter(this);
    area->viewport()->installEventFilter(this);
    setCursor(Qt::ArrowCursor);
    setMouseTracking(true);

    m_hide.setSingleShot(true);
    m_hide.setInterval(900);
    connect(&m_hide, &QTimer::timeout, this, [this] {
        if (!m_over && m_grabbed < 0)
            m_fade.start();
    });
    m_fade.setDuration(500);
    m_fade.setStartValue(1.0);
    m_fade.setEndValue(0.0);
    connect(&m_fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        m_strength = value.toDouble();
        update();
    });
    QScrollBar *bar = area->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, &ThinScrollBar::flash);
    connect(bar, &QScrollBar::rangeChanged, this, [this] { update(); });
    place();
}

void ThinScrollBar::flash() {
    m_fade.stop();
    m_strength = 1;
    m_hide.start();
    update();
}

void ThinScrollBar::place() {
    const QRect where = m_area->viewport()->geometry();
    const int width = px(14);
    setGeometry(where.right() + 1 - width, where.top(), width, where.height());
    raise();
}

QRectF ThinScrollBar::thumb() const {
    const QScrollBar *bar = m_area->verticalScrollBar();
    const double range = bar->maximum() - bar->minimum();
    if (range <= 0)
        return {};
    const double margin = pxf(3);
    const double room = height() - 2 * margin;
    const double length = qMax(pxf(36), room * bar->pageStep() / (range + bar->pageStep()));
    const double top = margin + (room - length) * (bar->value() - bar->minimum()) / range;
    const double thickness = pxf(7);
    return {width() - thickness - pxf(3), top, thickness, length};
}

void ThinScrollBar::scrollTo(double thumbTop) {
    QScrollBar *bar = m_area->verticalScrollBar();
    const double margin = pxf(3);
    const double way = height() - 2 * margin - thumb().height();
    if (way > 0)
        bar->setValue(
            qRound(bar->minimum() + (thumbTop - margin) / way * (bar->maximum() - bar->minimum())));
}

void ThinScrollBar::paintEvent(QPaintEvent *) {
    const QRectF where = thumb();
    if (where.isEmpty() || m_strength <= 0)
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(
        Theme::the().colors().tint((m_over || m_grabbed >= 0 ? 0.5 : 0.32) * m_strength));
    painter.drawRoundedRect(where, where.width() / 2, where.width() / 2);
}

void ThinScrollBar::enterEvent(QEnterEvent *) {
    m_over = true;
    flash();
}

void ThinScrollBar::leaveEvent(QEvent *) {
    m_over = false;
    flash();
}

void ThinScrollBar::mousePressEvent(QMouseEvent *event) {
    const QRectF where = thumb();
    if (event->button() != Qt::LeftButton || where.isEmpty()) {
        event->ignore();
        return;
    }
    const double y = event->position().y();
    const bool hit = y >= where.top() && y <= where.bottom();
    m_grabbed = hit ? y - where.top() : where.height() / 2;
    if (!hit)
        scrollTo(y - m_grabbed);
    flash();
}

void ThinScrollBar::mouseMoveEvent(QMouseEvent *event) {
    if (m_grabbed >= 0)
        scrollTo(event->position().y() - m_grabbed);
}

void ThinScrollBar::mouseReleaseEvent(QMouseEvent *) {
    m_grabbed = -1;
    flash();
}

void ThinScrollBar::wheelEvent(QWheelEvent *event) {
    QCoreApplication::sendEvent(m_area->viewport(), event);
}

bool ThinScrollBar::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
        event->type() == QEvent::LayoutRequest || event->type() == QEvent::Move)
        place();
    return QWidget::eventFilter(watched, event);
}
