#include "pale_readme.h"

#include "markdown.h"
#include "theme.h"

#include <QAbstractTextDocumentLayout>
#include <QPainter>

namespace {

/// Longer lines are hard to read.
constexpr int widest = 720;
constexpr double strength = 0.55;

} // namespace

void PaleReadme::set(const Readme &readme) {
    if (readme.stamp == m_readme.stamp && readme.text == m_readme.text)
        return;
    m_readme = readme;
    forgetPicture();
}

bool PaleReadme::isRoomEnough(const QRect &room) {
    return room.height() >= px(110) && room.width() >= px(240);
}

void PaleReadme::draw(QPainter &painter, const QRect &room) {
    if (!m_readme || !isRoomEnough(room))
        return;
    const QSize size(qMin(room.width(), px(widest)), room.height());
    const double ratio = painter.device()->devicePixelRatioF();
    if (m_picture.isNull() || m_size != size || m_picture.devicePixelRatio() != ratio)
        render(size, ratio);
    painter.save();
    painter.setPen(QPen(Theme::the().colors().tint(0.09), 1));
    painter.drawLine(room.topLeft(), room.topRight());
    painter.setOpacity(strength);
    painter.drawPixmap(room.topLeft() + QPoint(0, px(8)), m_picture);
    painter.restore();
}

void PaleReadme::render(const QSize &size, double ratio) {
    m_size = size;
    m_picture = QPixmap(size * ratio);
    m_picture.setDevicePixelRatio(ratio);
    m_picture.fill(Qt::transparent);

    PageDocument page;
    page.setUndoRedoEnabled(false);
    page.setTextWidth(size.width());
    page.setReadme(m_readme, 14, 0);
    const Colors &colors = Theme::the().colors();
    QPainter painter(&m_picture);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, colors.text);
    context.palette.setColor(QPalette::Link, colors.accent);
    context.clip = QRectF(QPointF(), size);
    page.documentLayout()->draw(&painter, context);
    if (page.size().height() <= size.height())
        return;
    // It goes on, so its end fades away.
    QLinearGradient fade(0, size.height() - px(56), 0, size.height() - px(8));
    fade.setColorAt(0, Qt::black);
    fade.setColorAt(1, Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.fillRect(QRect(QPoint(), size), fade);
}
