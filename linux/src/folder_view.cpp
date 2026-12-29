#include "folder_view.h"

#include "format.h"
#include "icons.h"
#include "markdown.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QAbstractTextDocumentLayout>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolTip>

using namespace Qt::StringLiterals;

namespace {

/// Most folders are counted sooner, and then nothing on the page moves any more.
constexpr int patience = 120;
constexpr qsizetype mostParts = 8;
constexpr qsizetype mostFiles = 5;
/// The same above a README, whose beginning should be seen without scrolling.
constexpr qsizetype fewParts = 5;
constexpr qsizetype fewFiles = 3;
constexpr int rowHeight = 28;
constexpr int fileHeight = 40;
/// From this width on the largest and the latest files stand side by side.
constexpr int wide = 620;

/// One colour for each kind of files, in the order of FolderFacts::Class. Neighbours can be told
/// apart also by people who do not see all colours; the names stand below the bar anyway.
QColor classColor(int index) {
    static constexpr std::array<QRgb, 7> light{0x257de0, 0xf47230, 0x00b894, 0xf2a600,
                                               0xee7fac, 0x008a17, 0x6a4ce2};
    static constexpr std::array<QRgb, 7> dark{0x338ced, 0xe76624, 0x00a888, 0xd28e05,
                                              0xe24d8b, 0x0aac23, 0x9887ef};
    const Colors &colors = Theme::the().colors();
    if (index < 0 || index >= static_cast<int>(light.size()))
        return colors.tint(0.32);
    const auto at = static_cast<size_t>(index);
    return QColor(colors.dark ? dark.at(at) : light.at(at));
}

QString className(int index) {
    switch (index) {
    case FolderFacts::Pictures:
        return FolderView::tr("Pictures");
    case FolderFacts::Video:
        return FolderView::tr("Video");
    case FolderFacts::Audio:
        return FolderView::tr("Audio");
    case FolderFacts::Documents:
        return FolderView::tr("Documents");
    case FolderFacts::Code:
        return FolderView::tr("Code");
    case FolderFacts::Archives:
        return FolderView::tr("Archives");
    case FolderFacts::Programs:
        return FolderView::tr("Programs");
    default:
        return FolderView::tr("Other");
    }
}

QString filesText(quint64 files) {
    return files == 1 ? FolderView::tr("1 file")
                      : FolderView::tr("%1 files").arg(formatCount(static_cast<qint64>(files)));
}

QString foldersText(quint64 folders) {
    return folders == 1
               ? FolderView::tr("1 folder")
               : FolderView::tr("%1 folders").arg(formatCount(static_cast<qint64>(folders)));
}

QString percentText(double share) {
    return share > 0 && share < 0.01 ? u"< 1 %"_s : u"%1 %"_s.arg(qRound(share * 100));
}

} // namespace

FolderView::FolderView(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    m_patience.setSingleShot(true);
    m_patience.setInterval(patience);
    connect(&m_patience, &QTimer::timeout, this, &FolderView::sayReady);
    connect(&Theme::the(), &Theme::changed, this, &FolderView::applyLooks);
}

FolderView::~FolderView() = default;

void FolderView::showFolder(std::shared_ptr<const Preview> folder) {
    if (folder == m_next)
        return;
    leave();
    m_next = std::move(folder);
    if (!m_next->archive.isEmpty()) {
        sayReady();
        return;
    }
    m_digest = std::make_unique<FolderDigest>(m_next->path, m_reach);
    connect(m_digest.get(), &FolderDigest::progressed, this, &FolderView::count);
    // The numbers of a folder that is shown already do not begin anew.
    const bool again = isVisible() && m_folder && m_folder->path == m_next->path;
    if (!again || !m_facts.isKnown || m_facts.isRunning)
        m_patience.start();
}

void FolderView::leave() {
    m_patience.stop();
    m_digest.reset();
    m_next.reset();
}

void FolderView::count() {
    if (m_next) {
        if (m_digest->isDone())
            sayReady();
        return;
    }
    m_facts = m_digest->facts();
    build();
    emit counted();
}

void FolderView::sayReady() {
    m_patience.stop();
    const bool same = m_folder && m_folder->path == m_next->path;
    m_folder = std::exchange(m_next, nullptr);
    m_facts = m_digest ? m_digest->facts() : FolderFacts();
    m_pressed.clear();
    if (!same)
        verticalScrollBar()->setValue(0);
    applyLooks();
    emit ready();
}

void FolderView::setZoom(int zoom) {
    m_zoom = zoom;
    applyLooks();
}

/// The README is laid out anew, because its colours are part of it.
void FolderView::applyLooks() {
    m_readme.reset();
    if (m_folder && m_folder->readme) {
        m_readme = std::make_unique<PageDocument>();
        m_readme->folder = m_folder->archive.isEmpty() ? m_folder->path : QByteArray();
        m_readme->setUndoRedoEnabled(false);
        m_readme->setTextWidth(viewport()->width() - px(12));
        m_readme->setReadme(m_folder->readme, 15, m_zoom);
    }
    build();
}

// ---- What stands where ----

void FolderView::build() {
    const int width = viewport()->width();
    if (m_readme)
        m_readme->setTextWidth(width - px(12));
    m_page = pageFor(width);
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(rowHeight));
    verticalScrollBar()->setRange(0, qMax(0, m_page.height - viewport()->height()));
    viewport()->update();
}

int FolderView::heightFor(int width) const {
    // Nobody knows yet what else will come.
    if (m_facts.isRunning)
        return px(560);
    if (m_readme)
        m_readme->setTextWidth(width - px(12));
    return pageFor(width).height;
}

FolderView::Page FolderView::pageFor(int full) const {
    Page page;
    if (!m_folder)
        return page;
    const int width = full - px(12);
    int top = px(2);
    const auto add = [&](Item item, int height) {
        item.where = {0, top, width, height};
        page.items.append(std::move(item));
        top += height;
    };

    Item summary;
    if (m_facts.isKnown) {
        const quint64 files = m_facts.total.files;
        summary.text = files == 0 ? QString() : formatSize(m_facts.total.bytes);
        if (files == 0 && !m_facts.isRunning)
            summary.more = m_facts.folders == 0
                               ? tr("This folder is empty")
                               : tr("No files, only %1").arg(foldersText(m_facts.folders));
        else if (files > 0)
            summary.more = m_facts.folders == 0
                               ? filesText(files)
                               : tr("%1 in %2").arg(filesText(files), foldersText(m_facts.folders));
        if (m_facts.isRunning)
            summary.value = tr("Counting…");
        else if (m_facts.unreadable > 0)
            summary.value = tr("%1 could not be read")
                                .arg(formatCount(static_cast<qint64>(m_facts.unreadable)));
        else if (m_facts.otherDisks > 0)
            summary.value =
                m_facts.otherDisks == 1 ? tr("without another disk") : tr("without other disks");
    } else {
        summary.more =
            m_folder->folders + m_folder->files == 0 ? tr("This folder is empty")
            : m_folder->folders == 0                 ? filesText(m_folder->files)
            : m_folder->files == 0
                ? foldersText(m_folder->folders)
                : tr("%1 and %2").arg(foldersText(m_folder->folders), filesText(m_folder->files));
        if (m_digest && m_digest->isLeftOut())
            summary.value = tr("Space counts what is in it");
        else if (m_digest && !m_digest->isDone())
            summary.value = tr("Counting…");
    }
    add(summary, px(34));

    if (const quint64 all = m_facts.total.bytes; all > 0) {
        top += px(6);
        Item bar;
        bar.part = Part::Bar;
        add(bar, px(12));
        top += px(8);
        // The names of the colours flow like words.
        const QFontMetrics metrics(uiFont(12));
        int left = 0;
        for (size_t i = 0; i < m_facts.classes.size(); ++i) {
            const FolderFacts::Sum &sum = m_facts.classes.at(i);
            if (sum.bytes == 0)
                continue;
            Item item;
            item.part = Part::Legend;
            item.color = static_cast<int>(i);
            item.text = className(item.color);
            item.more = formatSize(sum.bytes);
            const int wanted = px(16) + metrics.horizontalAdvance(item.text) + px(5) +
                               metrics.horizontalAdvance(item.more);
            if (left > 0 && left + wanted > width) {
                left = 0;
                top += px(20);
            }
            item.where = {left, top, wanted, px(20)};
            page.items.append(item);
            left += wanted + px(16);
        }
        top += px(20);

        top += px(14);
        quint64 shown = 0;
        const qsizetype count = qMin(m_readme ? fewParts : mostParts, m_facts.parts.size());
        for (const FolderFacts::Entry &entry : m_facts.parts.first(count)) {
            Item item;
            item.part = Part::Inside;
            item.below = entry.below;
            item.isFolder = entry.isFolder;
            item.text = readable(entry.below);
            item.value = formatSize(entry.sum.bytes);
            item.share = static_cast<double>(entry.sum.bytes) / static_cast<double>(all);
            shown += entry.sum.bytes;
            add(item, px(rowHeight));
        }
        const auto things = static_cast<qsizetype>(m_folder->folders + m_folder->files);
        if (things > count && m_facts.parts.size() > count) {
            const quint64 rest = all > shown ? all - shown : 0;
            Item item;
            item.part = Part::Others;
            item.text = things - count == 1 ? tr("1 other")
                                            : tr("%1 others").arg(formatCount(things - count));
            item.value = formatSize(rest);
            item.share = static_cast<double>(rest) / static_cast<double>(all);
            add(item, px(rowHeight));
        }
        page.height = top;
        addFiles(page, width);
        top = page.height;
    }

    if (m_readme) {
        top += px(16);
        Item item;
        item.part = Part::Readme;
        item.below = m_folder->readme.name;
        item.text = readable(m_folder->readme.name);
        add(item, px(rowHeight));
        page.readmeTop = top + px(2);
        top = page.readmeTop + qCeil(m_readme->size().height());
    }
    page.height = top + px(4);
    return page;
}

/// The largest files and those that were changed last, side by side if there is room.
void FolderView::addFiles(Page &page, int width) const {
    // Without folders inside, the largest files stand above already.
    const bool largest = m_facts.folders > 0 && m_facts.largest.size() > 1;
    const bool latest = m_facts.latest.size() > 1;
    const bool beside = largest && latest && width >= px(wide);
    const int column = beside ? (width - px(20)) / 2 : width;
    int left = 0;
    const int start = page.height;
    const auto section = [&](Part part, const QString &title,
                             const QList<FolderFacts::Entry> &files) {
        int top = (beside ? start : page.height) + px(16);
        Item head;
        head.part = part;
        head.text = title;
        head.where = {left, top, column, px(26)};
        page.items.append(head);
        top += px(26);
        for (const FolderFacts::Entry &file :
             files.first(qMin(m_readme ? fewFiles : mostFiles, files.size()))) {
            Item item;
            item.part = part;
            item.below = file.below;
            item.text = readable(nameOf(file.below));
            const qsizetype slash = file.below.lastIndexOf('/');
            item.more = slash > 0 ? readable(file.below.first(slash)) : tr("directly in it");
            item.value =
                part == Part::Largest ? formatSize(file.sum.bytes) : formatDate(file.modified);
            item.where = {left, top, column, px(fileHeight)};
            page.items.append(item);
            top += px(fileHeight);
        }
        page.height = qMax(page.height, top);
        if (beside)
            left += column + px(20);
    };
    if (largest)
        section(Part::Largest, tr("Largest Files"), m_facts.largest);
    if (latest)
        section(Part::Latest, tr("Changed Last"), m_facts.latest);
}

const FolderView::Item *FolderView::itemAt(const QPoint &point) const {
    const QPoint at = point + QPoint(0, verticalScrollBar()->value());
    for (const Item &item : m_page.items)
        if (item.where.contains(at))
            return &item;
    return nullptr;
}

const FolderView::Item *FolderView::itemOf(Part part, const QByteArray &below) const {
    for (const Item &item : m_page.items)
        if (item.part == part && item.below == below)
            return &item;
    return nullptr;
}

QRect FolderView::rectOf(Part part, const QByteArray &below) const {
    const Item *item = itemOf(part, below);
    return item ? item->where.translated(0, -verticalScrollBar()->value()) : QRect();
}

QString FolderView::textOf(Part part, const QByteArray &below) const {
    const Item *item = itemOf(part, below);
    if (!item)
        return {};
    QStringList texts{item->text, item->more, item->value};
    texts.removeAll(QString());
    return texts.join(u" | "_s);
}

void FolderView::resizeEvent(QResizeEvent *) {
    build();
}

// ---- Drawing ----

void FolderView::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(0, -verticalScrollBar()->value());
    const QRect seen = event->rect().translated(0, verticalScrollBar()->value());
    const Item *hovered = m_pointer.x() < 0 ? nullptr : itemAt(m_pointer);
    for (const Item &item : std::as_const(m_page.items))
        if (item.where.intersects(seen))
            draw(painter, item, &item == hovered && !item.below.isEmpty());
    if (!m_readme || m_page.readmeTop >= seen.bottom())
        return;
    painter.setPen(QPen(colors.tint(0.10), 1));
    painter.translate(0, m_page.readmeTop);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, colors.text);
    context.palette.setColor(QPalette::Link, colors.accent);
    context.clip = seen.translated(0, -m_page.readmeTop);
    painter.setClipRect(context.clip);
    m_readme->documentLayout()->draw(&painter, context);
}

void FolderView::draw(QPainter &painter, const Item &item, bool hovered) const {
    const Colors &colors = Theme::the().colors();
    const QRect &where = item.where;
    if (hovered) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.06));
        painter.drawRoundedRect(where, px(7), px(7));
    }
    const auto write = [&](const QRect &place, const QString &text, const QColor &color,
                           const QFont &font, Qt::Alignment side = Qt::AlignLeft) {
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(place, side | Qt::AlignVCenter | Qt::TextSingleLine,
                         QFontMetrics(font).elidedText(text, Qt::ElideRight, place.width()));
        return qMin(place.width(), QFontMetrics(font).horizontalAdvance(text));
    };
    switch (item.part) {
    case Part::Summary: {
        const QFont small = uiFont(12);
        const int right = write(where, item.value, colors.second, small, Qt::AlignRight);
        QRect left = where.adjusted(0, 0, -right - px(12), 0);
        if (!item.text.isEmpty())
            left.setLeft(left.left() +
                         write(left, item.text, colors.text, uiFont(20, Weight::Bold)) + px(10));
        // Both stand on one line, although one of them is larger.
        write(left.translated(0, item.text.isEmpty() ? 0 : px(2)), item.more, colors.second,
              uiFont(14));
        break;
    }
    case Part::Bar:
        drawBar(painter, where);
        break;
    case Part::Legend: {
        painter.setPen(Qt::NoPen);
        painter.setBrush(classColor(item.color));
        painter.drawRoundedRect(QRectF(where.left(), where.center().y() - pxf(4), pxf(9), pxf(9)),
                                pxf(2.5), pxf(2.5));
        QRect text = where.adjusted(px(16), 0, px(2), 0);
        text.setLeft(text.left() + write(text, item.text, colors.text, uiFont(12)) + px(5));
        write(text, item.more, colors.second, uiFont(12));
        break;
    }
    case Part::Inside:
    case Part::Others:
        drawRow(painter, item);
        break;
    case Part::Readme:
        painter.setPen(QPen(colors.tint(0.10), 1));
        painter.drawLine(where.topLeft() - QPoint(0, px(8)), where.topRight() - QPoint(0, px(8)));
        drawIcon(painter, QRect(where.left() + px(8), where.top(), px(18), where.height()),
                 Icon::Text, pxf(16), colors.icon);
        write(where.adjusted(px(34), 0, 0, 0), item.text, colors.text, uiFont(13, Weight::Bold));
        break;
    case Part::Largest:
    case Part::Latest:
        if (item.below.isEmpty())
            write(where.adjusted(px(8), 0, 0, 0), item.text, colors.second,
                  uiFont(12, Weight::Bold));
        else
            drawFile(painter, item);
        break;
    }
}

/// The kinds of files side by side, each as long as its share.
void FolderView::drawBar(QPainter &painter, const QRect &where) const {
    const auto all = static_cast<double>(m_facts.total.bytes);
    const double gap = pxf(2);
    qsizetype kinds = 0;
    for (const FolderFacts::Sum &sum : m_facts.classes)
        kinds += sum.bytes > 0;
    QPainterPath shape;
    shape.addRoundedRect(where, pxf(4), pxf(4));
    painter.save();
    painter.setClipPath(shape, Qt::IntersectClip);
    // What is very small still gets a line that can be seen.
    const double least = pxf(3);
    const double room = where.width() - (gap + least) * static_cast<double>(kinds - 1) - least;
    double left = where.left();
    for (size_t i = 0; i < m_facts.classes.size(); ++i) {
        const quint64 bytes = m_facts.classes.at(i).bytes;
        if (bytes == 0)
            continue;
        const double width = least + room * static_cast<double>(bytes) / all;
        painter.fillRect(QRectF(left, where.top(), width, where.height()),
                         classColor(static_cast<int>(i)));
        left += width + gap;
    }
    painter.restore();
}

void FolderView::drawRow(QPainter &painter, const Item &item) const {
    const Colors &colors = Theme::the().colors();
    const QRect &where = item.where;
    const bool others = item.part == Part::Others;
    if (!others)
        drawIcon(painter, QRect(where.left() + px(8), where.top(), px(18), where.height()),
                 item.isFolder ? Icon::Folder : iconForName(item.text), pxf(16), colors.icon);
    painter.setFont(uiFont(13));
    painter.setPen(colors.second);
    int right = where.right() - px(8);
    const int valueWidth = px(76);
    painter.drawText(QRect(right - valueWidth, where.top(), valueWidth, where.height()),
                     Qt::AlignVCenter | Qt::AlignRight, item.value);
    right -= valueWidth + px(8);
    // In a narrow place the name is worth more than the bar.
    if (const int meter = qMin(px(180), where.width() / 4); meter >= px(56)) {
        const QRectF track(right - meter, where.center().y() - pxf(2.5), meter, pxf(6));
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.08));
        painter.drawRoundedRect(track, pxf(3), pxf(3));
        QRectF filled = track;
        filled.setWidth(qMax(pxf(3), track.width() * qBound(0.0, item.share, 1.0)));
        painter.setBrush(others ? colors.tint(0.32) : colors.accent);
        if (item.share > 0)
            painter.drawRoundedRect(filled, pxf(3), pxf(3));
        right -= meter + px(12);
    }
    const int left = where.left() + px(34);
    painter.setPen(others ? colors.second : colors.text);
    painter.drawText(
        QRect(left, where.top(), right - left, where.height()), Qt::AlignVCenter,
        painter.fontMetrics().elidedText(item.text, Qt::ElideMiddle, qMax(0, right - left)));
}

void FolderView::drawFile(QPainter &painter, const Item &item) const {
    const Colors &colors = Theme::the().colors();
    const QRect &where = item.where;
    drawIcon(painter, QRect(where.left() + px(8), where.top(), px(18), where.height()),
             iconForName(item.text), pxf(16), colors.icon);
    painter.setFont(uiFont(12));
    painter.setPen(colors.second);
    const int right = where.right() - px(8);
    painter.drawText(QRect(where.left(), where.top(), right - where.left(), where.height()),
                     Qt::AlignVCenter | Qt::AlignRight, item.value);
    const int left = where.left() + px(34);
    const int room =
        qMax(0, right - left - painter.fontMetrics().horizontalAdvance(item.value) - px(12));
    painter.drawText(QRect(left, where.top() + px(20), room, px(16)), Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(item.more, Qt::ElideMiddle, room));
    painter.setFont(uiFont(13));
    painter.setPen(colors.text);
    painter.drawText(QRect(left, where.top() + px(3), room, px(18)), Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(item.text, Qt::ElideMiddle, room));
}

// ---- The mouse ----

QString FolderView::tipAt(const QPoint &point) const {
    const Item *item = itemAt(point);
    if (!item)
        return {};
    const auto all = static_cast<double>(m_facts.total.bytes);
    int kind = item->part == Part::Legend ? item->color : -1;
    if (item->part == Part::Bar) {
        // Close enough to the lengths that are drawn.
        double end = item->where.left();
        for (size_t i = 0; i < m_facts.classes.size() && kind < 0; ++i) {
            const quint64 bytes = m_facts.classes.at(i).bytes;
            end += item->where.width() * static_cast<double>(bytes) / all;
            if (bytes > 0 && point.x() <= end + pxf(2))
                kind = static_cast<int>(i);
        }
    }
    if (kind >= 0) {
        const FolderFacts::Sum &sum = m_facts.classes.at(static_cast<size_t>(kind));
        return tr("%1: %2 in %3, %4")
            .arg(className(kind), formatSize(sum.bytes), filesText(sum.files),
                 percentText(static_cast<double>(sum.bytes) / all));
    }
    if (item->part == Part::Inside || item->part == Part::Others)
        return u"%1: %2, %3"_s.arg(item->text, item->value, percentText(item->share));
    if (item->part == Part::Summary && m_facts.isKnown && m_facts.total.files > 0)
        return tr("%1 on the disk").arg(formatSize(m_facts.onDisk));
    return readable(item->below);
}

bool FolderView::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_pointer = {-1, -1};
        viewport()->update();
    } else if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const QString tip = tipAt(help->pos());
        tip.isEmpty() ? QToolTip::hideText() : QToolTip::showText(help->globalPos(), tip, this);
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void FolderView::mouseMoveEvent(QMouseEvent *event) {
    m_pointer = event->position().toPoint();
    const Item *item = itemAt(m_pointer);
    viewport()->setCursor(item && !item->below.isEmpty() ? Qt::PointingHandCursor
                                                         : Qt::ArrowCursor);
    viewport()->update();
}

void FolderView::mousePressEvent(QMouseEvent *event) {
    const Item *item =
        event->button() == Qt::LeftButton ? itemAt(event->position().toPoint()) : nullptr;
    m_pressed = item ? item->below : QByteArray();
}

void FolderView::mouseReleaseEvent(QMouseEvent *event) {
    const Item *item = itemAt(event->position().toPoint());
    const QByteArray pressed = std::exchange(m_pressed, {});
    if (item && !pressed.isEmpty() && item->below == pressed)
        emit wanted(joined(m_folder->path, pressed));
}
