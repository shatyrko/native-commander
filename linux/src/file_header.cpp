#include "file_header.h"

#include "theme.h"

#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QPainter>

namespace {

QString titleOf(Column column) {
    switch (column) {
    case Column::Name:
        return FileList::tr("Name");
    case Column::Kind:
        return FileList::tr("Kind");
    case Column::Size:
        return FileList::tr("Size");
    case Column::Modified:
        return FileList::tr("Modified");
    }
    return {};
}

} // namespace

FileHeader::FileHeader(FileList *list) : QWidget(list), m_list(list) {
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void FileHeader::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.fillRect(rect(), m_list->ground());
    painter.setFont(uiFont(13, Weight::Medium));
    const QFontMetrics metrics(painter.font());

    for (const FileList::Place &place : m_list->places()) {
        const bool sorted = m_list->sortColumn() == place.column;
        const bool hovered = m_hovered == place.column;
        painter.setPen(sorted || hovered ? colors.text : colors.second);
        const QString title = titleOf(place.column);
        const int arrow = sorted ? px(16) : 0;
        const bool right = place.column == Column::Size || place.column == Column::Modified;
        const int width = metrics.horizontalAdvance(title) + arrow;
        const int left = right ? place.left + place.width - width : place.left;
        painter.drawText(QRect(left, 0, width, height()), Qt::AlignVCenter | Qt::AlignLeft, title);
        if (sorted)
            drawIcon(painter, QRectF(left + width - px(14), 0, px(14), height()),
                     m_list->sortOrder() == Qt::AscendingOrder ? Icon::ArrowUp : Icon::ArrowDown,
                     pxf(13), colors.icon);
    }
    painter.fillRect(QRect(0, height() - 1, width(), 1), colors.tint(0.08));
}

std::optional<FileList::Place> FileHeader::borderAt(int x) const {
    for (const FileList::Place &place : m_list->places())
        if (place.column != Column::Name && qAbs(x - place.left) <= px(5))
            return place;
    return std::nullopt;
}

std::optional<Column> FileHeader::columnAt(int x) const {
    for (const FileList::Place &place : m_list->places())
        if (x >= place.left && x < place.left + place.width)
            return place.column;
    return std::nullopt;
}

void FileHeader::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    const int x = event->position().toPoint().x();
    m_resizing = borderAt(x);
    m_resizeFrom = x;
}

void FileHeader::mouseMoveEvent(QMouseEvent *event) {
    const int x = event->position().toPoint().x();
    if (m_resizing) {
        ColumnSetup columns = m_list->columns();
        const int wanted = m_resizing->width - (x - m_resizeFrom);
        const int width = qRound(wanted * 100.0 / Theme::the().zoom());
        columns.width.at(static_cast<size_t>(m_resizing->column)) = qBound(48, width, 420);
        m_list->setColumns(columns);
        return;
    }
    const auto border = borderAt(x);
    setCursor(border ? Qt::SplitHCursor : Qt::ArrowCursor);
    const auto hovered = border ? std::nullopt : columnAt(x);
    if (hovered != m_hovered) {
        m_hovered = hovered;
        update();
    }
}

void FileHeader::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    if (m_resizing) {
        m_resizing.reset();
        emit m_list->columnsChanged();
        return;
    }
    if (const auto column = columnAt(event->position().toPoint().x())) {
        const bool again = m_list->sortColumn() == *column;
        const bool ascending = again ? m_list->sortOrder() == Qt::DescendingOrder : true;
        m_list->sortBy(*column, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    }
}

void FileHeader::leaveEvent(QEvent *) {
    m_hovered.reset();
    update();
}

void FileHeader::contextMenuEvent(QContextMenuEvent *event) {
    emit m_list->headerMenuWanted(event->globalPos());
}
