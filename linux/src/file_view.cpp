#include "file_view.h"

#include <QHeaderView>
#include <QProxyStyle>

namespace {

/// The styles leave three pixels between a number at the right end of one column and the text at
/// the left end of the next.
class RoomyStyle : public QProxyStyle {
public:
    int pixelMetric(PixelMetric metric, const QStyleOption *option,
                    const QWidget *widget) const override {
        const int usual = QProxyStyle::pixelMetric(metric, option, widget);
        const bool margin = metric == PM_FocusFrameHMargin || metric == PM_HeaderMargin;
        return margin ? qMax(usual, 6) : usual;
    }
};

} // namespace

FileView::FileView(QWidget *parent) : QTreeView(parent) {
    setRootIsDecorated(false);
    setItemsExpandable(false);
    // Without this the view asks every one of 100,000 rows for its height.
    setUniformRowHeights(true);
    setAllColumnsShowFocus(true);
    setAlternatingRowColors(true);
    setSelectionMode(ExtendedSelection);
    setVerticalScrollMode(ScrollPerPixel);
    setSortingEnabled(true);
    sortByColumn(0, Qt::AscendingOrder);
    header()->setStretchLastSection(false);

    auto *style = new RoomyStyle;
    style->setParent(this);
    setStyle(style);
    header()->setStyle(style);
}

void FileView::paintEvent(QPaintEvent *event) {
    QTreeView::paintEvent(event);
    emit painted();
}
