#include "side_card.h"

#include "theme.h"

#include <QPainter>

void SideCard::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(colors.side);
    const bool painted = Theme::the().paneStyle() == Theme::PaneStyle::Painted;
    painter.setPen(painted ? QPen(colors.tint(0.08), 1)
                           : QPen(withAlpha(colors.outline, 0.32), 1.5));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), px(12), px(12));
}

void SideCard::resizeEvent(QResizeEvent *) {
    for (QObject *child : children())
        if (auto *widget = qobject_cast<QWidget *>(child))
            widget->setGeometry(rect().adjusted(2, px(6), -2, -px(6)));
}
