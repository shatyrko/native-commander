#include "picture_view.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <cmath>

PictureView::PictureView(QWidget *parent) : QWidget(parent) {
    setFocusPolicy(Qt::NoFocus);
}

void PictureView::setPicture(const QImage &picture, const QSize &whole) {
    m_picture = picture;
    m_whole = whole;
    m_drawn = {};
    m_scale = 0;
    m_shift = {};
    update();
}

void PictureView::setWholePicture(const QImage &picture) {
    m_picture = picture;
    m_drawn = {};
    update();
}

/// Never larger than the picture is: a small icon spread over the window helps nobody.
double PictureView::fitting() const {
    if (m_whole.isEmpty())
        return 1;
    const double ratio = devicePixelRatioF();
    const double across = width() * ratio / m_whole.width();
    const double along = height() * ratio / m_whole.height();
    return qMin(1.0, qMin(across, along)) / ratio;
}

int PictureView::percent() const {
    return qRound(scale() * devicePixelRatioF() * 100);
}

QRectF PictureView::target() const {
    const QSizeF size = QSizeF(m_whole) * scale();
    return {QPointF((width() - size.width()) / 2, (height() - size.height()) / 2) + m_shift, size};
}

void PictureView::keepInside() {
    const QSizeF size = QSizeF(m_whole) * scale();
    const double across = qMax(0.0, (size.width() - width()) / 2);
    const double along = qMax(0.0, (size.height() - height()) / 2);
    m_shift = {qBound(-across, m_shift.x(), across), qBound(-along, m_shift.y(), along)};
}

void PictureView::zoomAt(double factor, const QPointF &point) {
    if (m_picture.isNull())
        return;
    const double before = scale();
    const double least = qMin(fitting(), before);
    const double after = qBound(least, before * factor, 32.0);
    // What is below the pointer stays below it.
    const QPointF middle(width() / 2.0, height() / 2.0);
    m_shift = (m_shift + middle - point) * (after / before) - middle + point;
    m_scale = after <= fitting() * 1.001 ? 0 : after;
    keepInside();
    update();
    emit zoomed();
    if (m_picture.width() < m_whole.width() &&
        after * devicePixelRatioF() * m_whole.width() > m_picture.width())
        emit wholeWanted();
}

void PictureView::zoom(double factor) {
    zoomAt(factor, QPointF(width() / 2.0, height() / 2.0));
}

void PictureView::resetZoom() {
    m_scale = 0;
    m_shift = {};
    update();
    emit zoomed();
}

void PictureView::resizeEvent(QResizeEvent *) {
    m_drawn = {};
    keepInside();
}

void PictureView::paintEvent(QPaintEvent *) {
    if (m_picture.isNull())
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, scale() * devicePixelRatioF() < 3);
    const QRectF where = target();
    if (m_picture.hasAlphaChannel()) {
        // Squares show where the picture is transparent.
        painter.save();
        painter.setClipRect(where);
        const int side = px(10);
        const QRect all = where.toAlignedRect().intersected(rect());
        const Colors &colors = Theme::the().colors();
        painter.fillRect(all, colors.dark ? QColor(0x3A, 0x3D, 0x3F) : QColor(0xFF, 0xFF, 0xFF));
        for (int y = all.top() / side; y <= all.bottom() / side; ++y)
            for (int x = all.left() / side; x <= all.right() / side; ++x)
                if ((x + y) % 2 == 0)
                    painter.fillRect(x * side, y * side, side, side,
                                     colors.dark ? QColor(0x46, 0x4A, 0x4C)
                                                 : QColor(0xEC, 0xEC, 0xEC));
        painter.restore();
    }
    if (m_scale > 0) {
        painter.drawImage(where, m_picture);
        return;
    }
    // Making a picture much smaller in one step looks jagged, so this is done well, but only once.
    const double ratio = devicePixelRatioF();
    const QSize size = (where.size() * ratio).toSize();
    if (m_drawn.isNull() && !size.isEmpty()) {
        m_drawn = QPixmap::fromImage(
            m_picture.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        m_drawn.setDevicePixelRatio(ratio);
    }
    painter.drawPixmap(where.topLeft(), m_drawn);
}

void PictureView::wheelEvent(QWheelEvent *event) {
    const double steps = event->angleDelta().y() / 120.0;
    if (steps != 0)
        zoomAt(std::pow(1.2, steps), event->position());
    event->accept();
}

void PictureView::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || m_scale <= 0) {
        event->ignore();
        return;
    }
    m_grabbed = true;
    m_grabbedAt = event->position() - m_shift;
    setCursor(Qt::ClosedHandCursor);
}

void PictureView::mouseMoveEvent(QMouseEvent *event) {
    if (!m_grabbed)
        return;
    m_shift = event->position() - m_grabbedAt;
    keepInside();
    update();
}

void PictureView::mouseReleaseEvent(QMouseEvent *) {
    m_grabbed = false;
    unsetCursor();
}

/// To the real size and back.
void PictureView::mouseDoubleClickEvent(QMouseEvent *event) {
    if (m_scale > 0)
        resetZoom();
    else
        zoomAt(1 / (devicePixelRatioF() * fitting()), event->position());
}
