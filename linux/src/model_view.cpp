#include "model_view.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <cmath>
#include <numbers>

namespace {

constexpr double circle = 2 * std::numbers::pi;
/// A little from the side and from above, where the shape of a thing is seen best.
constexpr NcView usual{.turn = 0.6F,
                       .tilt = 0.42F,
                       .zoom = 1,
                       .shift_x = 0,
                       .shift_y = 0,
                       .color = 0,
                       .is_fine = true};

} // namespace

ModelView::ModelView(QWidget *parent) : QWidget(parent), m_looks(usual) {
    setFocusPolicy(Qt::NoFocus);
    m_rest.setSingleShot(true);
    m_rest.setInterval(120);
    connect(&m_rest, &QTimer::timeout, this, [this] {
        m_looks.is_fine = true;
        m_drawn = {};
        update();
    });
    connect(&Theme::the(), &Theme::changed, this, [this] {
        m_drawn = {};
        update();
    });
}

void ModelView::setModel(std::shared_ptr<const Model> model) {
    m_model = std::move(model);
    reset();
}

void ModelView::reset() {
    m_rest.stop();
    m_looks = usual;
    m_drawn = {};
    update();
    emit zoomed();
}

void ModelView::changeLooks() {
    m_looks.is_fine = false;
    m_drawn = {};
    m_rest.start();
    update();
}

void ModelView::zoom(double factor) {
    m_looks.zoom = qBound(0.2F, m_looks.zoom * static_cast<float>(factor), 60.0F);
    changeLooks();
    emit zoomed();
}

void ModelView::turn(double across, double along) {
    m_looks.turn = static_cast<float>(std::remainder(m_looks.turn - across * circle, circle));
    // Nobody finds the way back from behind the pole.
    const auto pole = static_cast<float>(circle / 4);
    m_looks.tilt = qBound(-pole, m_looks.tilt + static_cast<float>(along * circle), pole);
    changeLooks();
}

void ModelView::paintEvent(QPaintEvent *) {
    if (!m_model)
        return;
    const double ratio = devicePixelRatioF();
    const QSize wanted = (QSizeF(size()) * ratio).toSize();
    if (m_drawn.size() != wanted && !wanted.isEmpty()) {
        const Colors &colors = Theme::the().colors();
        // Letters are dark on paper, but a dark thing would have no shape. So it is always rather
        // light.
        const QColor tone = mixed(colors.second, colors.accent, 0.25);
        m_looks.color =
            QColor::fromHslF(qMax(tone.hslHueF(), 0.0F), qMin(tone.hslSaturationF(), 0.45F), 0.72F)
                .rgb();
        m_drawn = m_model->drawn(m_looks, wanted);
        m_drawn.setDevicePixelRatio(ratio);
    }
    QPainter(this).drawImage(QPointF(), m_drawn);
}

void ModelView::wheelEvent(QWheelEvent *event) {
    if (const double steps = event->angleDelta().y() / 120.0; steps != 0)
        zoom(std::pow(1.2, steps));
    event->accept();
}

void ModelView::mousePressEvent(QMouseEvent *event) {
    m_grabbed = event->button();
    m_last = event->position();
    setCursor(Qt::ClosedHandCursor);
}

void ModelView::mouseMoveEvent(QMouseEvent *event) {
    if (m_grabbed == Qt::NoButton)
        return;
    const QPointF by = event->position() - std::exchange(m_last, event->position());
    const double side = qMax(1, qMin(width(), height()));
    if (m_grabbed == Qt::LeftButton && !event->modifiers().testFlag(Qt::ShiftModifier)) {
        turn(by.x() / side / 2, by.y() / side / 2);
        return;
    }
    m_looks.shift_x = qBound(-20.0F, m_looks.shift_x + static_cast<float>(by.x() / side), 20.0F);
    m_looks.shift_y = qBound(-20.0F, m_looks.shift_y + static_cast<float>(by.y() / side), 20.0F);
    changeLooks();
}

void ModelView::mouseReleaseEvent(QMouseEvent *) {
    m_grabbed = Qt::NoButton;
    unsetCursor();
}

void ModelView::mouseDoubleClickEvent(QMouseEvent *) {
    reset();
}
