#include "file_drag.h"

#include "clipboard.h"
#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDrag>
#include <QPainter>
#include <QUrl>
#include <QWidget>

using namespace Qt::StringLiterals;

namespace {
constexpr auto shelfFormat = "application/x-native-commander-shelf"_L1;
}

bool isFromShelf(const QMimeData *data) {
    return data->hasFormat(shelfFormat);
}

QMimeData *draggedFiles(const QList<QByteArray> &paths, DragFrom from) {
    auto *files = new QMimeData;
    if (from != DragFrom::Archive) {
        QList<QUrl> urls;
        for (const QByteArray &path : paths)
            urls.append(QUrl::fromLocalFile(readable(path)));
        files->setUrls(urls);
    }
    files->setData(ownPathsFormat, paths.join('\0'));
    if (from == DragFrom::Shelf)
        files->setData(shelfFormat, "1");
    return files;
}

void dragFiles(QWidget *widget, const QList<QByteArray> &paths, DragFrom from) {
    if (paths.isEmpty())
        return;

    const Colors &colors = Theme::the().colors();
    const QFont font = uiFont(14);
    const QString text =
        paths.size() == 1
            ? readable(nameOf(paths.constFirst()))
            : QCoreApplication::translate("FileList", "%1 items").arg(formatCount(paths.size()));
    const QFontMetrics metrics(font);
    const QString shown = metrics.elidedText(text, Qt::ElideMiddle, px(260));
    const QSize size(metrics.horizontalAdvance(shown) + px(24), px(32));
    QPixmap picture(size * widget->devicePixelRatio());
    picture.setDevicePixelRatio(widget->devicePixelRatio());
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.accent);
    painter.drawRoundedRect(QRect(QPoint(), size), px(8), px(8));
    painter.setPen(colors.onAccent);
    painter.setFont(font);
    painter.drawText(QRect(QPoint(), size), Qt::AlignCenter, shown);
    painter.end();

    auto *drag = new QDrag(widget);
    drag->setMimeData(draggedFiles(paths, from));
    drag->setPixmap(picture);
    drag->setHotSpot(QPoint(-px(12), -px(8)));
    if (from == DragFrom::Archive)
        drag->exec(Qt::CopyAction);
    else
        drag->exec(Qt::CopyAction | Qt::MoveAction | Qt::LinkAction,
                   from == DragFrom::Shelf ? Qt::CopyAction : Qt::MoveAction);
}
