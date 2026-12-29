#include "notice.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>

namespace {
constexpr int noticeHeight = 40;
constexpr int duration = 5000;
} // namespace

Notice::Notice(QWidget *window) : QWidget(window) {
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    hide();
    m_timer.setSingleShot(true);
    m_timer.setInterval(duration);
    connect(&m_timer, &QTimer::timeout, this, &QWidget::hide);
}

void Notice::show(const QString &text, const QString &button, std::function<void()> run) {
    m_text = text;
    m_button = button;
    m_run = std::move(run);
    m_overButton = false;
    place();
    QWidget::show();
    raise();
    update();
    m_timer.start();
}

void Notice::setBottom(int bottom) {
    m_bottom = bottom;
    if (isVisible())
        place();
}

QRect Notice::buttonRect() const {
    if (m_button.isEmpty())
        return {};
    const int wide = QFontMetrics(uiFont(13, Weight::Bold)).horizontalAdvance(m_button) + px(20);
    return {width() - wide - px(6), px(6), wide, height() - px(12)};
}

void Notice::place() {
    const int text = QFontMetrics(uiFont(13, Weight::Medium)).horizontalAdvance(m_text);
    const int button =
        m_button.isEmpty()
            ? 0
            : QFontMetrics(uiFont(13, Weight::Bold)).horizontalAdvance(m_button) + px(26);
    const int wide = qMin(parentWidget()->width() - px(40), text + button + px(36));
    setGeometry((parentWidget()->width() - wide) / 2,
                parentWidget()->height() - m_bottom - px(noticeHeight + 14), wide,
                px(noticeHeight));
}

void Notice::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(colors.tint(0.18), 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(12), px(12));
    const QRect button = buttonRect();
    const int right = button.isValid() ? button.left() - px(6) : width() - px(12);
    painter.setFont(uiFont(13, Weight::Medium));
    painter.setPen(colors.text);
    painter.drawText(QRect(px(18), 0, right - px(18), height()), Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(m_text, Qt::ElideMiddle, right - px(18)));
    if (!button.isValid())
        return;
    painter.setPen(Qt::NoPen);
    painter.setBrush(withAlpha(colors.accent, m_overButton ? 0.30 : 0.16));
    painter.drawRoundedRect(button, px(8), px(8));
    painter.setFont(uiFont(13, Weight::Bold));
    painter.setPen(colors.text);
    painter.drawText(button, Qt::AlignCenter, m_button);
}

void Notice::enterEvent(QEnterEvent *) {
    m_timer.stop();
}

void Notice::leaveEvent(QEvent *) {
    m_overButton = false;
    m_timer.start();
    update();
}

void Notice::mouseMoveEvent(QMouseEvent *event) {
    m_overButton = buttonRect().contains(event->position().toPoint());
    update();
}

void Notice::mouseReleaseEvent(QMouseEvent *event) {
    const bool wanted = m_run && buttonRect().contains(event->position().toPoint());
    hide();
    // It may show another notice, which replaces m_run.
    const std::function<void()> run = m_run;
    if (wanted)
        run();
}
