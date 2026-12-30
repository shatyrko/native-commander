#include "file_drag.h"

#include "clipboard.h"
#include "files_outside.h"
#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDrag>
#include <QPainter>
#include <QPointer>
#include <QUrl>
#include <QWidget>
#include <QWindow>

using namespace Qt::StringLiterals;

namespace {

constexpr auto shelfFormat = "application/x-native-commander-shelf"_L1;

/// What hangs at the pointer: a name or a number.
QDrag *dragOf(QWidget *widget, const QList<QByteArray> &paths, QMimeData *data) {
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
    drag->setMimeData(data);
    drag->setPixmap(picture);
    drag->setHotSpot(QPoint(-px(12), -px(8)));
    return drag;
}

/// Tells the files when the pointer has left the window, because then it goes to another program.
class LeavingWatch : public QObject {
public:
    LeavingWatch(QWindow *window, FilesOutside *files) : m_files(files) {
        if (window)
            window->installEventFilter(this);
    }

    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::DragLeave && m_files)
            m_files->expectQuestion();
        return false;
    }

private:
    QPointer<FilesOutside> m_files;
};

} // namespace

bool isFromShelf(const QMimeData *data) {
    return data->hasFormat(shelfFormat);
}

QMimeData *draggedFiles(const QList<QByteArray> &paths, DragFrom from) {
    auto *files = new QMimeData;
    QList<QUrl> urls;
    for (const QByteArray &path : paths)
        urls.append(QUrl::fromLocalFile(readable(path)));
    files->setUrls(urls);
    files->setData(ownPathsFormat, paths.join('\0'));
    if (from == DragFrom::Shelf)
        files->setData(shelfFormat, "1");
    return files;
}

void dragFiles(QWidget *widget, const QList<QByteArray> &paths, DragFrom from) {
    if (paths.isEmpty())
        return;
    dragOf(widget, paths, draggedFiles(paths, from))
        ->exec(Qt::CopyAction | Qt::MoveAction | Qt::LinkAction,
               from == DragFrom::Shelf ? Qt::CopyAction : Qt::MoveAction);
}

void dragFiles(QWidget *widget, const QList<QByteArray> &paths, FilesOutside *outside) {
    QDrag *drag = dragOf(widget, paths, dataOutside(outside, paths));
    const LeavingWatch watch(widget->window()->windowHandle(), outside);
    // Nothing can be taken away from an archive.
    drag->exec(Qt::CopyAction);
}
