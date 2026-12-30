#include "share_row.h"

#include "theme.h"

void drawShareRow(QPainter &painter, const QRect &where, const ShareRow &row) {
    const Colors &colors = Theme::the().colors();
    if (row.icon != Icon::None)
        drawIcon(painter, QRect(where.left() + px(8), where.top(), px(18), where.height()),
                 row.icon, pxf(16), colors.icon);
    painter.setFont(uiFont(13));
    int right = where.right() - px(8);
    if (!row.value.isEmpty()) {
        const int valueWidth = px(76);
        painter.setPen(colors.second);
        painter.drawText(QRect(right - valueWidth, where.top(), valueWidth, where.height()),
                         Qt::AlignVCenter | Qt::AlignRight, row.value);
        right -= valueWidth + px(8);
    }
    // In a narrow place the name is worth more than the bar.
    if (const int meter = qMin(px(180), where.width() / 4); row.share >= 0 && meter >= px(56)) {
        const QRectF track(right - meter, where.center().y() - pxf(2.5), meter, pxf(6));
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.08));
        painter.drawRoundedRect(track, pxf(3), pxf(3));
        QRectF filled = track;
        filled.setWidth(qMax(pxf(3), track.width() * qMin(row.share, 1.0)));
        painter.setBrush(row.isQuiet ? colors.tint(0.32) : colors.accent);
        if (row.share > 0)
            painter.drawRoundedRect(filled, pxf(3), pxf(3));
        right -= meter + px(12);
    }
    const int left = where.left() + px(34);
    painter.setPen(row.isQuiet ? colors.second : colors.text);
    painter.drawText(
        QRect(left, where.top(), right - left, where.height()), Qt::AlignVCenter,
        painter.fontMetrics().elidedText(row.text, Qt::ElideMiddle, qMax(0, right - left)));
}
