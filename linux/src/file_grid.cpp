// The parts of FileList that only the grid needs, and the small pictures.

#include "file_header.h"
#include "format.h"
#include "theme.h"

#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QTextLayout>

namespace {
constexpr int tilePadding = 10;
constexpr int nameLine = 19;
/// What a tile needs beside its picture.
constexpr int tileBorder = 24;

/// An icon that stands for a picture: smaller than one, because it says less.
double iconSideFor(const QRect &picture) {
    return qBound(pxf(32), picture.width() * 0.42, pxf(150));
}
} // namespace

// ---- What is shown ----

void FileList::setView(View view) {
    if (view == m_view)
        return;
    finishRename(false);
    m_view = view;
    m_hoverLine = -1;
    m_banding = false;
    forgetTexts();
    updateFonts();
    if (!m_cursor && !hasParentLine())
        m_cursor = idAtLine(0);
    ensureVisible(lineOf(m_cursor));
    m_acrossBefore = across();
}

void FileList::setTileSide(int side) {
    side = qBound(leastTile, side, mostTile);
    if (side == m_tile)
        return;
    const int top = m_topLine;
    m_tile = side;
    if (isGrid()) {
        forgetTexts();
        updateScrollBar();
        setTopLine(top);
        m_acrossBefore = across();
        placeRename();
        m_header->update();
        viewport()->update();
    }
    emit tileSideChanged();
}

void FileList::setPictures(bool pictures) {
    m_pictures = pictures;
    viewport()->update();
}

/// Scrolls to the row with this line and remembers the line itself, also when it is not the first
/// one of its row. So the same tile is still there after many small steps.
void FileList::setTopLine(int line) {
    m_placing = true;
    const int row = line / across();
    verticalScrollBar()->setValue(row == 0 ? 0 : listTop() + row * rowHeight());
    m_placing = false;
    m_topLine = line;
}

// ---- Geometry ----

int FileList::across() const {
    if (!isGrid())
        return 1;
    return qMax(1, (viewport()->width() - px(16)) / px(m_tile + tileBorder));
}

QRect FileList::tileRect(int line) const {
    const QRect cell = lineRect(line);
    const int width = qMin(px(m_tile + tileBorder - 4), cell.width());
    return {cell.left() + (cell.width() - width) / 2, cell.top() + px(2), width,
            cell.height() - px(4)};
}

QRect FileList::tilePicture(const QRect &tile) const {
    const int side = qMin(px(m_tile), tile.width());
    return {tile.left() + (tile.width() - side) / 2, tile.top() + px(tilePadding), side,
            px(m_tile)};
}

/// The first line of the name; the second one is as high.
QRect FileList::tileName(const QRect &tile) const {
    return {tile.left() + px(8), tile.top() + px(tilePadding + m_tile + 7), tile.width() - px(16),
            px(nameLine)};
}

/// Into two lines. If there is not enough room, the middle of the second one is left out.
void FileList::breakName(Texts &texts, const QString &name, const QFont &font) const {
    const QFontMetrics metrics(font);
    const int width = qMax(m_textsNameWidth, px(24));
    texts.name = name;
    texts.nameRest.clear();
    if (metrics.horizontalAdvance(name) <= width)
        return;
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    QTextLayout layout(name, font);
    layout.setTextOption(option);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(width);
    layout.endLayout();
    const qsizetype length = qMax(1, line.textLength());
    texts.name = name.first(qMin(length, name.size())).trimmed();
    texts.nameRest =
        metrics.elidedText(name.sliced(qMin(length, name.size())), Qt::ElideMiddle, width);
}

// ---- Drawing ----

void FileList::drawTileName(QPainter &painter, const QRect &tile, const QStringList &lines,
                            const QFont &font, const QColor &ink, const QColor &plate) {
    painter.setFont(font);
    const QRect name = tileName(tile);
    if (plate.isValid()) {
        int width = 0;
        for (const QString &line : lines)
            width = qMax(width, painter.fontMetrics().horizontalAdvance(line));
        const int height = px(nameLine) * static_cast<int>(lines.size());
        const QRectF pill(name.center().x() - width / 2.0 - pxf(7), name.top() - pxf(2),
                          width + pxf(14), height + pxf(4));
        painter.setPen(Qt::NoPen);
        painter.setBrush(plate);
        painter.drawRoundedRect(pill, pxf(6), pxf(6));
    }
    painter.setPen(ink);
    for (qsizetype i = 0; i < lines.size(); ++i)
        painter.drawText(name.translated(0, px(nameLine) * static_cast<int>(i)),
                         Qt::AlignVCenter | Qt::AlignHCenter, lines.at(i));
}

void FileList::drawTile(QPainter &painter, int line) {
    const Colors &colors = Theme::the().colors();
    const QRect tile = tileRect(line);
    const QRect picture = tilePicture(tile);
    const auto row = rowAtLine(line);
    const bool cursor = row ? m_cursor == row->id : !m_cursor;
    const bool marked = row && row->marked;
    const bool hovered = line == m_hoverLine;
    const bool dropHere = m_dropping && line == m_dropLine;
    const bool strong = cursor && m_active;

    // Behind a picture a full color would drown it, so only the name gets that.
    QColor fill;
    if (cursor || marked)
        fill = withAlpha(colors.accent, m_active ? 0.2 : 0.13);
    else if (hovered)
        fill = colors.tint(0.05);
    const QRectF plate = QRectF(tile).adjusted(0.5, 0.5, -0.5, -0.5);
    if (fill.isValid() || dropHere) {
        painter.setPen(dropHere ? QPen(colors.accent, pxf(1.5)) : QPen(Qt::NoPen));
        painter.setBrush(fill.isValid() ? QBrush(fill) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(plate, pxf(10), pxf(10));
    }
    const double iconSide = iconSideFor(picture);
    const QColor folderColor = mixed(colors.accent, colors.pane, 0.12);
    const QColor pill = strong ? colors.accent : cursor ? withAlpha(colors.accent, 0.36) : QColor();
    const QColor ink = strong ? colors.onAccent : colors.text;
    if (!row) {
        drawIcon(painter, picture, Icon::FolderOpen, iconSide, folderColor);
        drawTileName(painter, tile, {tr("Parent Folder")}, m_folderFont, ink, pill);
        return;
    }

    const Texts &texts = textsOf(*row);
    const bool folder = isFolderLike(*row);
    if (row->hidden || (!m_cut.isEmpty() &&
                        m_cut.contains(joined(m_folder, m_listing->path(row->id)))))
        painter.setOpacity(cursor ? 0.82 : 0.58);
    if (folder)
        drawIcon(painter, picture, Icon::Folder, iconSide, folderColor);
    else if (!drawPicture(painter, picture, *row, texts))
        drawIcon(painter, picture, row->kind == NC_KIND_SYMLINK ? Icon::Link : texts.icon,
                 iconSide, colors.second);

    if (const auto growing = row->depth == 0 && !m_growing.isEmpty()
                                 ? m_growing.constFind(m_listing->path(row->id))
                                 : m_growing.cend();
        growing != m_growing.cend()) {
        const QRectF bar(picture.left(), picture.bottom() - pxf(4), picture.width(), pxf(4));
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.15));
        painter.drawRoundedRect(bar, pxf(2), pxf(2));
        QRectF done = bar;
        done.setWidth(bar.width() * qBound(0.0, *growing, 1.0));
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(done, pxf(2), pxf(2));
    }

    QStringList lines{texts.name};
    if (!texts.nameRest.isEmpty())
        lines << texts.nameRest;
    if (!(m_rename && cursor))
        drawTileName(painter, tile, lines, folder ? m_folderFont : m_font,
                     row->target == NC_TARGET_BROKEN && !strong ? colors.danger : ink, pill);
    if (!texts.place.isEmpty()) {
        painter.setFont(m_smallFont);
        painter.setPen(colors.second);
        painter.drawText(tileName(tile).translated(0, px(nameLine) * 2 + px(1)), Qt::AlignCenter,
                         texts.place);
    }
    painter.setOpacity(1);

    if (marked || hovered) {
        // On a small plate, because the picture below may have any color.
        const QRectF corner = QRectF(iconRect(line, 0));
        painter.setPen(Qt::NoPen);
        painter.setBrush(marked ? colors.accent : withAlpha(colors.raised, 0.85));
        painter.drawEllipse(corner.center(), pxf(10), pxf(10));
        if (marked)
            drawIcon(painter, corner, Icon::Check, pxf(13), colors.onAccent);
        else
            drawIcon(painter, corner, Icon::Circle, pxf(18),
                     m_hoverIcon ? colors.text : colors.second);
    }
}

void FileList::drawExpectedTile(QPainter &painter, int index, const QRect &tile) {
    const Colors &colors = Theme::the().colors();
    const ExpectedFile &file = m_expected.at(index);
    const QRect picture = tilePicture(tile);
    painter.setOpacity(0.5);
    drawIcon(painter, picture, file.folder ? Icon::Folder : iconForName(readable(file.name)),
             iconSideFor(picture),
             file.folder ? colors.accent : colors.second);
    Texts texts;
    breakName(texts, readable(file.name), file.folder ? m_folderFont : m_font);
    drawTileName(painter, tile,
                 texts.nameRest.isEmpty() ? QStringList{texts.name}
                                          : QStringList{texts.name, texts.nameRest},
                 file.folder ? m_folderFont : m_font, colors.text, {});
    painter.setOpacity(1);
    QRectF bar(picture.left(), picture.bottom() - pxf(4), picture.width(), pxf(4));
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.tint(0.15));
    painter.drawRoundedRect(bar, pxf(2), pxf(2));
    bar.setWidth(bar.width() * qBound(0.0, file.done, 1.0));
    painter.setBrush(colors.accent);
    painter.drawRoundedRect(bar, pxf(2), pxf(2));
}

// ---- Pictures ----

Thumbnails::Wish FileList::wishFor(const NcRow &row) const {
    return {joined(m_folder, m_listing->path(row.id)), row.modified_seconds, row.size};
}

/// In pixels of the screen.
int FileList::pictureSide() const {
    const int side = isGrid() ? tilePicture(tileRect(0)).width() : px(28);
    return qRound(side * devicePixelRatioF());
}

/// False if there is none (yet).
bool FileList::drawPicture(QPainter &painter, const QRect &place, const NcRow &row,
                           const Texts &texts) {
    if (!texts.pictured || (!isGrid() && !m_pictures))
        return false;
    const QImage picture = Thumbnails::the().find(wishFor(row));
    if (picture.isNull())
        return false;
    const double ratio = devicePixelRatioF();
    QSizeF size = QSizeF(picture.size()) / ratio;
    // While another size is being made, the old one stands in for it.
    if (size.width() > place.width() + 1 || size.height() > place.height() + 1)
        size.scale(place.size(), Qt::KeepAspectRatio);
    // On whole pixels of the screen, or it would look blurred.
    const auto whole = [ratio](double length) { return std::round(length * ratio) / ratio; };
    const QRectF where(whole(place.left() + (place.width() - size.width()) / 2),
                       whole(place.top() + (place.height() - size.height()) / 2), size.width(),
                       size.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(where, picture);
    return true;
}

/// Asks for the pictures of what is on the screen now, the first rows first.
void FileList::wantPictures() {
    QList<Thumbnails::Wish> wishes;
    if (m_listing && (isGrid() || m_pictures)) {
        const int top = verticalScrollBar()->value() - listTop();
        const int first = qMax(0, top / rowHeight()) * across();
        const int last = ((top + viewport()->height()) / rowHeight() + 1) * across();
        for (int line = first; line < qMin(last, lineCount()); ++line)
            if (const auto row = rowAtLine(line); row && textsOf(*row).pictured)
                wishes.append(wishFor(*row));
    }
    Thumbnails::the().want(this, wishes, pictureSide());
}

// ---- Keys and the mouse ----

/// True if the key was meant for the tiles.
bool FileList::moveInGrid(int key, bool extend) {
    const int line = lineOf(m_cursor);
    const int count = lineCount();
    switch (key) {
    case Qt::Key_Left:
        setCursorLine(line - 1, extend);
        return true;
    case Qt::Key_Right:
        setCursorLine(line + 1, extend);
        return true;
    case Qt::Key_Up:
        if (line >= across())
            setCursorLine(line - across(), extend);
        return true;
    case Qt::Key_Down:
        // The last row may be shorter than this one.
        if (line / across() < (count - 1) / across())
            setCursorLine(line + across(), extend);
        return true;
    case Qt::Key_PageUp:
    case Qt::Key_PageDown: {
        const int page = qMax(across(), linesOnScreen() - across());
        setCursorLine(line + (key == Qt::Key_PageUp ? -page : page), extend);
        return true;
    }
    default:
        return false;
    }
}

void FileList::startBand(const QPoint &position, bool add) {
    if (!m_listing)
        return;
    m_banding = true;
    m_bandFrom = position + QPoint(0, verticalScrollBar()->value());
    m_bandTo = position;
    m_bandBase = add ? m_listing->chosen() : QList<uint32_t>();
}

/// Marks what the frame touches, and nothing else but what was marked before it.
void FileList::updateBand() {
    const int scroll = verticalScrollBar()->value();
    const QRect band =
        QRect(m_bandFrom - QPoint(0, scroll), m_bandTo).normalized();
    const int parent = hasParentLine() ? 1 : 0;
    m_listing->markAll(NC_UNMARK_ALL);
    for (const uint32_t id : std::as_const(m_bandBase))
        m_listing->mark(id, true);
    const int offset = scroll - listTop();
    const int firstRow = qMax(0, (band.top() + offset) / rowHeight());
    const int lastRow = qMin((band.bottom() + offset) / rowHeight(), rowsFor(lineCount()) - 1);
    for (int row = firstRow; row <= lastRow; ++row) {
        int from = -1;
        int to = -1;
        for (int line = row * across(); line < qMin((row + 1) * across(), lineCount()); ++line) {
            if (line < parent || !(isGrid() ? tileRect(line) : lineRect(line)).intersects(band))
                continue;
            from = from < 0 ? line : from;
            to = line;
        }
        if (from >= 0)
            m_listing->markRows(static_cast<size_t>(from - parent),
                                static_cast<size_t>(to - parent), true);
    }
    m_anchor = m_rangeEnd = -1;
    viewport()->update();
    emit marksChanged();
}

void FileList::drawBand(QPainter &painter) {
    if (!m_banding)
        return;
    const Colors &colors = Theme::the().colors();
    const QRect band =
        QRect(m_bandFrom - QPoint(0, verticalScrollBar()->value()), m_bandTo).normalized();
    painter.setPen(QPen(withAlpha(colors.accent, 0.8), 1));
    painter.setBrush(withAlpha(colors.accent, 0.12));
    painter.drawRect(QRectF(band).adjusted(0.5, 0.5, -0.5, -0.5));
}
