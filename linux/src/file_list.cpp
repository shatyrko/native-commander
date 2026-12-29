#include "file_list.h"

#include "archives.h"
#include "file_header.h"
#include "format.h"
#include "stopwatch.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {

/// Lossless, because a name need not be valid text and an address must be.
constexpr auto pathsMimeType = "application/x-native-commander-paths"_L1;

constexpr int headerHeight = 36;
constexpr int lineHeight = 34;
constexpr int plateMargin = 8;
constexpr int plateRadius = 8;
constexpr int indentWidth = 17;
constexpr int nameLeast = 150;
/// With the folder behind it.
constexpr int foundNameLeast = 240;
/// After this pause, typed letters start a new name.
constexpr int typingPause = 900;

NcSortKey keyOf(Column column) {
    switch (column) {
    case Column::Size:
        return NC_SORT_SIZE;
    case Column::Modified:
        return NC_SORT_MODIFIED;
    case Column::Kind:
        return NC_SORT_KIND;
    default:
        return NC_SORT_NAME;
    }
}

size_t indexOf(Column column) {
    return static_cast<size_t>(column);
}

bool isRightAligned(Column column) {
    return column == Column::Size || column == Column::Modified;
}

QList<QByteArray> pathsIn(const QMimeData *data) {
    QList<QByteArray> paths;
    if (data->hasFormat(pathsMimeType)) {
        for (const QByteArray &path : data->data(pathsMimeType).split('\0'))
            if (!path.isEmpty())
                paths.append(path);
        return paths;
    }
    for (const QUrl &url : data->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile().toUtf8());
    return paths;
}

} // namespace

FileList::FileList(QWidget *parent) : QAbstractScrollArea(parent), m_header(new FileHeader(this)) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled, false);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setAcceptDrops(true);
    new ThinScrollBar(this);

    m_dropOpen.setSingleShot(true);
    m_dropOpen.setInterval(700);
    connect(&m_dropOpen, &QTimer::timeout, this, [this] {
        const auto row = rowAtLine(m_dropLine);
        if (row && isFolderLike(*row) && !row->opened && m_view == View::List)
            emit folderOpenWanted(row->id);
    });
    m_dropScroll.setInterval(16);
    connect(&m_dropScroll, &QTimer::timeout, this, [this] {
        verticalScrollBar()->setValue(verticalScrollBar()->value() + m_dropScrollStep);
        if (m_banding)
            updateBand();
    });
    connect(&Thumbnails::the(), &Thumbnails::ready, this, [this](const QByteArray &path) {
        if (path.startsWith(m_folder))
            viewport()->update();
    });

    connect(&Theme::the(), &Theme::changed, this, &FileList::updateFonts);
    updateFonts();
}

void FileList::updateFonts() {
    m_font = uiFont(14);
    m_folderFont = uiFont(14, Weight::Medium);
    m_smallFont = uiFont(13);
    setViewportMargins(0, isColumns() ? 0 : px(headerHeight), 0, 0);
    m_header->setVisible(!isColumns());
    m_header->setGeometry(0, 0, width(), px(headerHeight));
    forgetTexts();
    updateScrollBar();
    placeRename();
    m_header->update();
    viewport()->update();
}

void FileList::forgetTexts() {
    m_texts.clear();
}

// ---- What is shown ----

void FileList::setRows(Rows rows, const QRegularExpression &wanted) {
    m_rows = rows;
    m_wanted = wanted;
    forgetTexts();
}

void FileList::setListing(std::shared_ptr<Listing> listing, const QByteArray &folder,
                          const QByteArray &cursor) {
    finishRename(false);
    m_banding = false;
    m_topLine = 0;
    m_listing = std::move(listing);
    m_folder = folder;
    m_message.clear();
    m_cursor.reset();
    m_anchor = m_rangeEnd = m_hoverLine = m_pressedLine = -1;
    m_typed.clear();
    m_expected.clear();
    forgetTexts();
    if (m_listing) {
        // What a search has found, the person wants to see.
        m_listing->showHidden(m_hiddenShown || m_rows != Rows::Folder);
        m_listing->filter(m_filter);
        // A new listing is in name order already.
        if (m_sortColumn != Column::Name || m_sortOrder != Qt::AscendingOrder)
            m_listing->sort(keyOf(m_sortColumn),
                            m_sortOrder == Qt::AscendingOrder ? NC_ASCENDING : NC_DESCENDING);
        m_cursor = m_listing->find(cursor);
        if (m_cursor && !m_listing->rowOfId(*m_cursor))
            m_cursor.reset();
        if (!m_cursor && !hasParentLine())
            m_cursor = idAtLine(0);
    }
    updateScrollBar();
    verticalScrollBar()->setValue(0);
    if (m_cursor)
        ensureVisible(lineOf(m_cursor));
    m_header->update();
    viewport()->update();
    emit cursorChanged();
    emit marksChanged();
}

void FileList::refresh(std::shared_ptr<Listing> listing) {
    if (!listing || !m_listing)
        return;
    const QByteArray cursor = cursorPath();
    m_lineBefore = lineOf(m_cursor);
    listing->takeOver(*m_listing);
    m_listing = std::move(listing);
    m_message.clear();
    contentsChanged(cursor);
}

void FileList::contentsChanged(const QByteArray &cursor) {
    const int position = verticalScrollBar()->value();
    m_anchor = m_rangeEnd = -1;
    forgetTexts();
    m_cursor = m_listing->find(cursor);
    if (m_cursor && !m_listing->rowOfId(*m_cursor))
        m_cursor.reset();
    // The file under the cursor is gone: stay at the same place in the list.
    if (!m_cursor && !cursor.isEmpty())
        m_cursor = idAtLine(qMin(m_lineBefore, lineCount() - 1));
    updateScrollBar();
    verticalScrollBar()->setValue(position);
    viewport()->update();
    emit cursorChanged();
    emit marksChanged();
}

void FileList::setMessage(const QString &text) {
    m_message = text;
    viewport()->update();
}

void FileList::sortBy(Column column, Qt::SortOrder order) {
    m_sortColumn = column;
    m_sortOrder = order;
    if (m_listing) {
        const Stopwatch stopwatch;
        m_listing->sort(keyOf(column), order == Qt::AscendingOrder ? NC_ASCENDING : NC_DESCENDING);
        m_sortMilliseconds = stopwatch.milliseconds();
        m_anchor = m_rangeEnd = -1;
        if (m_cursor)
            ensureVisible(lineOf(m_cursor));
    }
    m_header->update();
    viewport()->update();
    emit sortChanged();
}

void FileList::setFilter(const QString &text) {
    if (text == m_filter)
        return;
    m_filter = text;
    if (!m_listing)
        return;
    const Stopwatch stopwatch;
    m_listing->filter(text);
    m_filterMilliseconds = stopwatch.milliseconds();
    m_anchor = m_rangeEnd = -1;
    // On something that can be seen, so that Enter opens what was found.
    if (!m_cursor || !m_listing->rowOfId(*m_cursor)) {
        const auto first = m_listing->row(0);
        const bool wanted = !text.isEmpty() || !hasParentLine();
        m_cursor = first && wanted ? std::optional(first->id) : std::nullopt;
    }
    updateScrollBar();
    ensureVisible(lineOf(m_cursor));
    viewport()->update();
    emit cursorChanged();
    emit marksChanged();
}

void FileList::setHiddenShown(bool shown) {
    if (shown == m_hiddenShown)
        return;
    m_hiddenShown = shown;
    if (!m_listing || m_rows != Rows::Folder)
        return;
    const int line = lineOf(m_cursor);
    m_listing->showHidden(shown);
    m_anchor = m_rangeEnd = -1;
    updateScrollBar();
    if (m_cursor && !m_listing->rowOfId(*m_cursor))
        m_cursor = idAtLine(qMin(line, lineCount() - 1));
    if (m_cursor)
        ensureVisible(lineOf(m_cursor));
    viewport()->update();
    emit cursorChanged();
    emit marksChanged();
}

void FileList::setColumns(const ColumnSetup &columns) {
    m_columns = columns;
    m_columns.shown[indexOf(Column::Name)] = true;
    forgetTexts();
    m_header->update();
    viewport()->update();
}

void FileList::setStriped(bool striped) {
    m_striped = striped;
    viewport()->update();
}

QColor FileList::ground() const {
    const Colors &colors = Theme::the().colors();
    return m_tint.isValid() ? mixed(colors.pane, m_tint, tintShare) : colors.pane;
}

void FileList::setTint(const QColor &tint) {
    m_tint = tint;
    m_header->update();
    viewport()->update();
}

void FileList::setActive(bool active) {
    if (m_active == active)
        return;
    m_active = active;
    if (!active)
        finishRename(true, 0, true);
    m_header->update();
    viewport()->update();
}

void FileList::holdStill(bool hold) {
    m_held += hold ? 1 : -1;
    if (!isHeldStill())
        emit released();
}

void FileList::setExpected(const QList<ExpectedFile> &files) {
    QList<ExpectedFile> expected;
    QHash<QByteArray, double> growing;
    for (const ExpectedFile &file : files) {
        if (m_listing && m_listing->find(file.name))
            growing.insert(file.name, file.done);
        else if (!m_filter.isEmpty() &&
                 !readable(file.name).contains(m_filter, Qt::CaseInsensitive))
            continue;
        else
            expected.append(file);
    }
    if (expected.isEmpty() && growing.isEmpty() && m_expected.isEmpty() && m_growing.isEmpty())
        return;
    const bool other = expected.size() != m_expected.size();
    m_expected = std::move(expected);
    m_growing = std::move(growing);
    updateScrollBar();
    viewport()->update();
    if (other)
        emit expectedChanged();
}

void FileList::setCut(const QSet<QByteArray> &paths) {
    m_cut = paths;
    viewport()->update();
}

void FileList::changeMarks(const std::function<void(Listing &)> &change) {
    if (!m_listing)
        return;
    change(*m_listing);
    m_anchor = m_rangeEnd = -1;
    viewport()->update();
    emit marksChanged();
}

void FileList::markCursorAndGoOn() {
    if (m_listing && m_cursor)
        if (const auto row = m_listing->entry(*m_cursor))
            changeMarks([&](Listing &listing) { listing.mark(row->id, !row->marked); });
    setCursorLine(qMin(lineOf(m_cursor) + 1, lineCount() - 1));
}

// ---- The cursor ----

QByteArray FileList::cursorPath() const {
    return m_listing && m_cursor ? m_listing->path(*m_cursor) : QByteArray();
}

void FileList::setCursor(std::optional<uint32_t> id) {
    m_cursor = id;
    m_anchor = m_rangeEnd = -1;
    ensureVisible(lineOf(id));
    viewport()->update();
    emit cursorChanged();
}

void FileList::setCursorPath(const QByteArray &path) {
    const auto id = m_listing ? m_listing->find(path) : std::nullopt;
    if (id && m_listing->rowOfId(*id))
        setCursor(id);
}

QByteArray FileList::pathAt(const QPoint &position) const {
    const auto id = idAtLine(lineAt(position));
    return id ? m_listing->path(*id) : QByteArray();
}

bool FileList::moveCursor(int by) {
    const int line = lineOf(m_cursor) + by;
    if (!idAtLine(line))
        return false;
    setCursorLine(line);
    return true;
}

QByteArray FileList::pathBeside(int by) const {
    const auto id = idAtLine(lineOf(m_cursor) + by);
    return id ? m_listing->path(*id) : QByteArray();
}

QRect FileList::cursorIconRect() const {
    const auto row = m_cursor && m_listing ? m_listing->entry(*m_cursor) : std::nullopt;
    if (!row)
        return {};
    const int line = lineOf(m_cursor);
    const QRect rect = isGrid() ? tilePicture(tileRect(line)) : iconRect(line, row->depth);
    return viewport()->rect().intersects(rect) ? rect : QRect();
}

QList<QByteArray> FileList::chosenPaths() const {
    QList<QByteArray> paths;
    if (!m_listing)
        return paths;
    for (const uint32_t id : m_listing->chosen())
        paths.append(joined(m_folder, m_listing->path(id)));
    if (paths.isEmpty() && m_cursor)
        paths.append(joined(m_folder, m_listing->path(*m_cursor)));
    return paths;
}

void FileList::setCursorLine(int line, bool extend) {
    if (lineCount() == 0)
        return;
    line = qBound(0, line, lineCount() - 1);
    if (extend) {
        if (m_anchor < 0)
            m_anchor = lineOf(m_cursor);
        markToAnchor(line);
    } else {
        m_anchor = m_rangeEnd = -1;
    }
    m_cursor = idAtLine(line);
    ensureVisible(line);
    viewport()->update();
    emit cursorChanged();
}

/// Marks everything between the anchor and this line. What an earlier, longer range had marked
/// becomes free again.
void FileList::markToAnchor(int line) {
    const int first = hasParentLine() ? 1 : 0;
    const auto mark = [&](int from, int to, bool marked) {
        const int low = qMax(qMin(from, to), first) - first;
        const int high = qMax(from, to) - first;
        if (high >= low)
            m_listing->markRows(static_cast<size_t>(low), static_cast<size_t>(high), marked);
    };
    if (m_rangeEnd >= 0)
        mark(m_anchor, m_rangeEnd, false);
    mark(m_anchor, line, true);
    m_rangeEnd = line;
    emit marksChanged();
}

// ---- Geometry ----

int FileList::rowHeight() const {
    if (isGrid())
        return px(m_tile + (m_rows == Rows::Folder ? 66 : 84));
    return px(m_rows == Rows::FoundLines ? 54 : lineHeight);
}

int FileList::listTop() const {
    return px(6);
}

int FileList::lineCount() const {
    if (!m_listing)
        return 0;
    return static_cast<int>(m_listing->count()) + (hasParentLine() ? 1 : 0);
}

int FileList::linesOnScreen() const {
    return qMax(1, viewport()->height() / rowHeight()) * across();
}

int FileList::scrollPosition() const {
    return verticalScrollBar()->value();
}

void FileList::setScrollPosition(int position) {
    verticalScrollBar()->setValue(position);
}

int FileList::lineAt(const QPoint &position) const {
    const int inside = position.y() + verticalScrollBar()->value() - listTop();
    if (inside < 0)
        return -1;
    int line = inside / rowHeight();
    if (isGrid()) {
        const int first = line * across();
        line = -1;
        for (int at = first; at < first + across() && line < 0; ++at)
            line = tileRect(at).contains(position) ? at : -1;
    }
    return line < lineCount() ? line : -1;
}

QRect FileList::lineRect(int line) const {
    if (isGrid()) {
        const int side = px(plateMargin);
        const int room = viewport()->width() - 2 * side;
        const int column = line % across();
        const int left = side + room * column / across();
        const int right = side + room * (column + 1) / across();
        const int top = listTop() + line / across() * rowHeight() - verticalScrollBar()->value();
        return {left, top, right - left, rowHeight()};
    }
    return {0, listTop() + line * rowHeight() - verticalScrollBar()->value(), viewport()->width(),
            rowHeight()};
}

int FileList::lineOf(std::optional<uint32_t> id) const {
    if (!id || !m_listing)
        return 0;
    const auto row = m_listing->rowOfId(*id);
    return row ? static_cast<int>(*row) + (hasParentLine() ? 1 : 0) : 0;
}

std::optional<NcRow> FileList::rowAtLine(int line) const {
    const int row = line - (hasParentLine() ? 1 : 0);
    if (!m_listing || row < 0)
        return std::nullopt;
    return m_listing->row(static_cast<size_t>(row));
}

std::optional<uint32_t> FileList::idAtLine(int line) const {
    const auto row = rowAtLine(line);
    return row ? std::optional(row->id) : std::nullopt;
}

int FileList::nameLeft(int depth) const {
    // The arrow stands at the other end in the columns.
    return px(plateMargin + (isColumns() ? 38 : 52) + depth * indentWidth);
}

QRect FileList::iconRect(int line, int depth) const {
    if (isGrid()) {
        const QRect tile = tileRect(line);
        return {tile.left() + px(4), tile.top() + px(4), px(26), px(26)};
    }
    const QRect rect = lineRect(line);
    const int before = isColumns() ? 4 : 18;
    return {px(plateMargin + before + depth * indentWidth), rect.top(), px(28), rect.height()};
}

QList<FileList::Place> FileList::places() const {
    const int right = viewport()->width() - px(plateMargin + 12);
    const int left = nameLeft(0);
    if (isColumns())
        return {{Column::Name, left, right - px(12) - left}};
    std::array<bool, columnCount> shown = m_columns.shown;
    const auto needed = [&] {
        int sum = 0;
        for (size_t i = 1; i < columnCount; ++i)
            sum += shown.at(i) ? px(m_columns.width.at(i)) : 0;
        return sum;
    };
    const int least = px(m_rows == Rows::Folder ? nameLeast : foundNameLeast);
    // A narrow pane keeps the name readable first, and the size longest.
    for (const Column column : {Column::Kind, Column::Modified, Column::Size})
        if (right - left - needed() < least)
            shown[indexOf(column)] = false;

    QList<Place> places;
    int at = right - needed();
    places.append({Column::Name, left, at - left});
    for (const Column column : {Column::Kind, Column::Size, Column::Modified}) {
        if (!shown[indexOf(column)])
            continue;
        const int width = px(m_columns.width[indexOf(column)]);
        places.append({column, at, width});
        at += width;
    }
    return places;
}

void FileList::updateScrollBar() {
    const int lines = lineCount() + static_cast<int>(m_expected.size());
    const int length = rowsFor(lines) * rowHeight() + listTop() + px(10);
    QScrollBar *bar = verticalScrollBar();
    bar->setPageStep(viewport()->height());
    bar->setSingleStep(isGrid() ? px(48) : rowHeight());
    bar->setRange(0, qMax(0, length - viewport()->height()));
}

void FileList::ensureVisible(int line) {
    QScrollBar *bar = verticalScrollBar();
    const int row = line / across();
    const int top = row == 0 ? 0 : listTop() + row * rowHeight();
    const int bottom = listTop() + (row + 1) * rowHeight() + px(6);
    if (top < bar->value())
        bar->setValue(top);
    else if (bottom > bar->value() + viewport()->height())
        bar->setValue(bottom - viewport()->height());
}

void FileList::resizeEvent(QResizeEvent *) {
    m_header->setGeometry(0, 0, width(), px(headerHeight));
    const int top = m_topLine;
    updateScrollBar();
    if (isGrid() && across() != m_acrossBefore)
        setTopLine(top);
    m_acrossBefore = across();
    placeRename();
}

void FileList::scrollContentsBy(int, int) {
    if (!m_placing)
        m_topLine = qMax(0, verticalScrollBar()->value() - listTop() + rowHeight() / 2) /
                    rowHeight() * across();
    placeRename();
    viewport()->update();
}

// ---- Drawing ----

const FileList::Texts &FileList::textsOf(const NcRow &row) {
    const auto found = m_texts.constFind(row.id);
    if (found != m_texts.cend())
        return *found;
    // Room for many screens; a folder of 100,000 files that is looked at once needs no more.
    if (m_texts.size() > 5000)
        m_texts.clear();

    Texts texts;
    const QString name = displayName(row);
    const bool folder = isFolderLike(row);
    const int width = places().constFirst().width - px(row.depth * indentWidth + 10);
    const QFontMetrics metrics(folder ? m_folderFont : m_font);
    // The end of a name is often what tells two files apart.
    texts.name = metrics.elidedText(name, Qt::ElideMiddle, qMax(width, px(24)));
    texts.nameWidth = metrics.horizontalAdvance(texts.name);
    if (isGrid()) {
        breakName(texts, name, folder ? m_folderFont : m_font);
        if (m_rows != Rows::Folder)
            texts.place =
                QFontMetrics(m_smallFont)
                    .elidedText(m_listing->hit(row.id).place, Qt::ElideLeft, m_textsNameWidth);
    } else if (m_rows != Rows::Folder && row.depth == 0) {
        addHit(texts, row, width);
    }
    if (row.has_size)
        texts.size = formatSize(row.size);
    if (row.has_modified)
        texts.modified = formatDate(row.modified_seconds);
    switch (row.kind) {
    case NC_KIND_FOLDER:
        texts.kind = tr("Folder");
        break;
    case NC_KIND_SYMLINK:
        texts.kind = row.target == NC_TARGET_BROKEN ? tr("Broken link") : tr("Link");
        break;
    case NC_KIND_FILE:
        texts.kind = kindOf(name);
        break;
    default:
        texts.kind = tr("Device");
    }
    texts.icon = iconForName(name);
    const QByteArray &archive = m_listing->archive();
    texts.pictured = !folder && row.has_size && row.size > 0 && Thumbnails::isPossible(name) &&
                     (archive.isEmpty() || Archives::isQuick(archive));
    return *m_texts.insert(row.id, texts);
}

/// The folder of something that was found stands behind its name, and the line of a text below it.
void FileList::addHit(Texts &texts, const NcRow &row, int width) const {
    const Listing::Hit hit = m_listing->hit(row.id);
    const QFontMetrics small(m_smallFont);
    const int gap = px(12);
    if (!hit.place.isEmpty()) {
        // The name comes first, but a little of the folder is always there.
        const int least = qMin(small.horizontalAdvance(hit.place), px(76));
        if (texts.nameWidth > width - gap - least) {
            const QFontMetrics metrics(isFolderLike(row) ? m_folderFont : m_font);
            texts.name = metrics.elidedText(displayName(row), Qt::ElideMiddle, width - gap - least);
            texts.nameWidth = metrics.horizontalAdvance(texts.name);
        }
        // The end of the way says more than its beginning.
        texts.place = small.elidedText(hit.place, Qt::ElideLeft, width - texts.nameWidth - gap);
    }
    if (hit.line.isEmpty())
        return;
    if (hit.lineCount > 1)
        texts.lineRest = tr("%1 lines").arg(formatCount(static_cast<qint64>(hit.lineCount)));
    const Place last = places().constLast();
    const int room = last.left + last.width - nameLeft(0) -
                     (texts.lineRest.isEmpty() ? 0 : small.horizontalAdvance(texts.lineRest) + gap);

    const QString number = QString::number(hit.lineNumber) + u"  "_s;
    QString line = hit.line;
    const QRegularExpressionMatch match = m_wanted.match(line);
    const int start = static_cast<int>(match.capturedStart());
    const int wanted = small.horizontalAdvance(match.captured());
    if (match.hasMatch()) {
        int before =
            small.horizontalAdvance(number + line, static_cast<int>(number.size()) + start);
        if (before + wanted > room * 3 / 4) {
            // What was looked for must be seen, so the line begins shortly before it.
            const QString lead = small.elidedText(line.first(start), Qt::ElideLeft, room / 3);
            line = lead + line.sliced(start);
            before = small.horizontalAdvance(number + lead);
        }
        texts.wantedLeft = before;
        texts.wantedWidth = qMin(wanted, room - before);
    }
    texts.line = small.elidedText(number + line, Qt::ElideRight, room);
}

void FileList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.fillRect(event->rect(), ground());
    painter.setRenderHint(QPainter::Antialiasing);

    const QList<Place> places = this->places();
    const int nameWidth = isGrid() ? tileName(tileRect(0)).width() : places.constFirst().width;
    if (nameWidth != m_textsNameWidth) {
        m_textsNameWidth = nameWidth;
        forgetTexts();
    }

    const int count = lineCount();
    const int offset = verticalScrollBar()->value() - listTop();
    const int first = qMax(0, (event->rect().top() + offset) / rowHeight()) * across();
    const int last = ((event->rect().bottom() + offset) / rowHeight() + 1) * across() - 1;
    for (int line = first; line <= qMin(last, count - 1); ++line) {
        if (isGrid())
            drawTile(painter, line);
        else
            drawLine(painter, line, places);
    }
    for (int line = qMax(first, count); line <= last && line - count < m_expected.size(); ++line) {
        if (isGrid())
            drawExpectedTile(painter, line - count, tileRect(line));
        else
            drawExpected(painter, line - count, lineRect(line), places);
    }
    drawBand(painter);

    if (!m_message.isEmpty() || (m_listing && m_listing->count() == 0 && m_expected.isEmpty())) {
        QString text = m_message;
        if (text.isEmpty())
            text =
                m_filter.isEmpty() ? tr("This folder is empty") : tr("Nothing matches the filter");
        painter.setPen(colors.second);
        painter.setFont(m_font);
        const QRect where(px(32), rowsFor(count) * rowHeight() + px(40),
                          viewport()->width() - px(64), px(120));
        painter.drawText(where, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text);
    }
    if (m_dropping && m_dropLine < 0) {
        painter.setBrush(withAlpha(colors.accent, 0.08));
        painter.setPen(QPen(colors.accent, pxf(1.5)));
        painter.drawRoundedRect(QRectF(viewport()->rect()).adjusted(4, 4, -4, -4), px(8), px(8));
    }
    painter.end();
    // Where the person last saw the cursor, for when its file disappears.
    if (m_cursor)
        m_lineBefore = lineOf(m_cursor);
    wantPictures();
    emit painted();
}

void FileList::drawLine(QPainter &painter, int line, const QList<Place> &places) {
    const Colors &colors = Theme::the().colors();
    const QRect rect = lineRect(line);
    const QRectF plate = QRectF(rect).adjusted(px(plateMargin), 1, -px(plateMargin), -1);
    const auto row = rowAtLine(line);
    const bool cursor = row ? m_cursor == row->id : !m_cursor;
    const bool marked = row && row->marked;
    const bool hovered = line == m_hoverLine;
    const bool dropHere = m_dropping && line == m_dropLine;
    const bool strong = cursor && m_active;

    QColor fill;
    if (strong)
        fill = colors.accent;
    else if (cursor)
        fill = withAlpha(colors.accent, 0.36);
    else if (marked)
        fill = withAlpha(colors.accent, m_active ? 0.24 : 0.16);
    else if (hovered)
        fill = colors.tint(0.065);
    else if (m_striped && line % 2 == 1)
        fill = colors.tint(0.032);
    painter.setPen(dropHere ? QPen(colors.accent, pxf(1.5)) : QPen(Qt::NoPen));
    if (fill.isValid() || dropHere) {
        painter.setBrush(fill.isValid() ? QBrush(fill) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(plate, px(plateRadius), px(plateRadius));
    }
    if (row && !m_growing.isEmpty() && row->depth == 0) {
        // Files are still coming into this one: it fills up like the pale ones below.
        const auto growing = m_growing.constFind(m_listing->path(row->id));
        if (growing != m_growing.cend()) {
            QPainterPath shape;
            shape.addRoundedRect(plate, px(plateRadius), px(plateRadius));
            QRectF filled = plate;
            filled.setWidth(plate.width() * qBound(0.0, *growing, 1.0));
            painter.save();
            painter.setClipRect(filled);
            painter.fillPath(shape, withAlpha(strong ? colors.onAccent : colors.accent, 0.18));
            painter.restore();
        }
    }

    const QColor text = strong ? colors.onAccent : colors.text;
    const QColor second = strong ? withAlpha(colors.onAccent, 0.85) : colors.second;
    const QColor folderColor = strong ? colors.onAccent : mixed(colors.accent, colors.pane, 0.12);

    if (!row) {
        drawIcon(painter, iconRect(line, 0), Icon::FolderOpen, pxf(18), folderColor);
        painter.setFont(m_folderFont);
        painter.setPen(text);
        painter.drawText(rect.adjusted(nameLeft(0), 0, 0, 0), Qt::AlignVCenter, u".."_s);
        return;
    }

    const Texts &texts = textsOf(*row);
    const bool folder = isFolderLike(*row);
    const bool pale = row->hidden || (!m_cut.isEmpty() &&
                                      m_cut.contains(joined(m_folder, m_listing->path(row->id))));
    if (pale)
        painter.setOpacity(strong ? 0.82 : 0.58);

    if (folder) {
        const int left = isColumns() ? rect.right() - px(plateMargin + 20)
                                     : px(plateMargin + 3 + row->depth * indentWidth);
        drawIcon(painter, QRectF(left, rect.top(), px(16), rect.height()),
                 row->opened ? Icon::ChevronDown : Icon::ChevronRight, pxf(12),
                 strong ? colors.onAccent : colors.tint(hovered ? 0.7 : 0.3));
    }

    const QRect iconPlace = iconRect(line, row->depth);
    if (marked)
        drawIcon(painter, iconPlace, Icon::CheckCircle, pxf(18),
                 strong ? colors.onAccent : colors.accent);
    else if (hovered && m_hoverIcon)
        drawIcon(painter, iconPlace, Icon::Circle, pxf(18), second);
    else if (folder)
        drawIcon(painter, iconPlace, row->opened ? Icon::FolderOpen : Icon::Folder, pxf(18),
                 folderColor);
    else if (!drawPicture(painter, iconPlace, *row, texts))
        drawIcon(painter, iconPlace, row->kind == NC_KIND_SYMLINK ? Icon::Link : texts.icon,
                 pxf(18), second);

    for (const Place &place : places) {
        QRect where(place.left, rect.top(), place.width, rect.height());
        if (place.column == Column::Name) {
            if (m_rename && cursor)
                continue;
            painter.setFont(folder ? m_folderFont : m_font);
            painter.setPen(row->target == NC_TARGET_BROKEN && !strong ? colors.danger : text);
            where.setLeft(nameLeft(row->depth));
            if (!texts.line.isEmpty())
                where.setHeight(px(lineHeight));
            painter.drawText(where, Qt::AlignVCenter | Qt::AlignLeft, texts.name);
            if (!texts.place.isEmpty()) {
                painter.setFont(m_smallFont);
                painter.setPen(second);
                painter.drawText(where.adjusted(texts.nameWidth + px(12), 0, 0, 0),
                                 Qt::AlignVCenter | Qt::AlignLeft, texts.place);
            }
            continue;
        }
        if (!texts.line.isEmpty())
            where.setHeight(px(lineHeight));
        const QString &value = place.column == Column::Kind   ? texts.kind
                               : place.column == Column::Size ? texts.size
                                                              : texts.modified;
        painter.setFont(m_smallFont);
        painter.setPen(second);
        painter.drawText(where,
                         Qt::AlignVCenter |
                             (isRightAligned(place.column) ? Qt::AlignRight : Qt::AlignLeft),
                         value);
    }
    if (!texts.line.isEmpty()) {
        // The line has the whole width: it says more than a date.
        painter.setFont(m_smallFont);
        QRect where(nameLeft(0), rect.top() + px(lineHeight - 6), 0, px(20));
        where.setRight(places.constLast().left + places.constLast().width);
        if (texts.wantedWidth > 0) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(strong ? withAlpha(colors.onAccent, 0.24)
                                    : withAlpha(colors.accent, 0.34));
            painter.drawRoundedRect(QRect(where.left() + texts.wantedLeft - px(2), where.top(),
                                          texts.wantedWidth + px(4), where.height()),
                                    px(4), px(4));
        }
        painter.setPen(second);
        painter.drawText(where, Qt::AlignVCenter | Qt::AlignLeft, texts.line);
        painter.drawText(where, Qt::AlignVCenter | Qt::AlignRight, texts.lineRest);
    }
    painter.setOpacity(1);
}

/// A file that is on its way: pale, with a plate that fills from the left.
void FileList::drawExpected(QPainter &painter, int index, const QRect &rect,
                            const QList<Place> &places) {
    const Colors &colors = Theme::the().colors();
    const ExpectedFile &file = m_expected.at(index);
    const QRectF plate = QRectF(rect).adjusted(px(plateMargin), 1, -px(plateMargin), -1);
    QPainterPath shape;
    shape.addRoundedRect(plate, px(plateRadius), px(plateRadius));
    if (file.done > 0) {
        QRectF filled = plate;
        filled.setWidth(plate.width() * qBound(0.0, file.done, 1.0));
        painter.save();
        painter.setClipRect(filled);
        painter.fillPath(shape, withAlpha(colors.accent, 0.16));
        painter.restore();
    }
    painter.setOpacity(0.5);
    drawIcon(painter, QRectF(px(plateMargin + 18), rect.top(), px(28), rect.height()),
             file.folder ? Icon::Folder : iconForName(readable(file.name)), pxf(18),
             file.folder ? colors.accent : colors.second);
    painter.setFont(file.folder ? m_folderFont : m_font);
    painter.setPen(colors.text);
    const Place &name = places.constFirst();
    painter.drawText(QRect(name.left, rect.top(), name.width, rect.height()), Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(readable(file.name), Qt::ElideMiddle,
                                                      name.width - px(10)));
    painter.setOpacity(1);
}

// ---- Keys ----

bool FileList::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        // Letters look for a name here, and so do the space and the backspace after them.
        auto *key = static_cast<QKeyEvent *>(event);
        const bool plain = !(key->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
        const bool typing = !m_typed.isEmpty() && m_typedAt.elapsed() < typingPause;
        const QString text = key->text();
        const bool letter = plain && !(key->modifiers() & Qt::KeypadModifier) && !text.isEmpty() &&
                            text.front().isPrint() && text.front() != u' ';
        const bool more =
            plain && typing && (key->key() == Qt::Key_Space || key->key() == Qt::Key_Backspace);
        if (letter || more) {
            event->accept();
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

void FileList::keyPressEvent(QKeyEvent *event) {
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const bool other =
        event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const int line = lineOf(m_cursor);
    const auto row = m_cursor && m_listing ? m_listing->entry(*m_cursor) : std::nullopt;
    if (other) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    if (isGrid() && moveInGrid(event->key(), shift))
        return;

    switch (event->key()) {
    case Qt::Key_Up:
        setCursorLine(line - 1, shift);
        return;
    case Qt::Key_Down:
        setCursorLine(line + 1, shift);
        return;
    case Qt::Key_PageUp:
        setCursorLine(line - qMax(1, linesOnScreen() - 1), shift);
        return;
    case Qt::Key_PageDown:
        setCursorLine(line + qMax(1, linesOnScreen() - 1), shift);
        return;
    case Qt::Key_Home:
        setCursorLine(0, shift);
        return;
    case Qt::Key_End:
        setCursorLine(lineCount() - 1, shift);
        return;
    case Qt::Key_Right:
        if (isColumns()) {
            if (row && isFolderLike(*row))
                emit activated(row->id);
        } else if (row && isFolderLike(*row)) {
            if (!row->opened)
                emit folderOpenWanted(row->id);
            else if (const auto next = rowAtLine(line + 1); next && next->depth > row->depth)
                setCursorLine(line + 1);
        }
        return;
    case Qt::Key_Left:
        if (isColumns()) {
            emit parentWanted();
        } else if (row && row->opened) {
            const QByteArray path = cursorPath();
            m_listing->closeFolder(row->id);
            contentsChanged(path);
        } else if (m_cursor) {
            if (const auto parent = m_listing->parent(*m_cursor))
                setCursor(parent);
        }
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        m_typed.clear();
        if (row)
            emit activated(row->id);
        else if (hasParentLine())
            emit parentWanted();
        return;
    case Qt::Key_Escape:
        if (!m_typed.isEmpty() && m_typedAt.elapsed() < typingPause)
            m_typed.clear();
        else if (m_listing && m_listing->marks().count > 0)
            changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        else
            emit escaped();
        return;
    case Qt::Key_Backspace:
        m_typed.chop(1);
        m_typedAt.start();
        return;
    default:
        break;
    }
    const QString text = event->text();
    if (!text.isEmpty() && text.front().isPrint() && !(event->modifiers() & Qt::KeypadModifier))
        typed(text);
    else
        QAbstractScrollArea::keyPressEvent(event);
}

/// More letters make the search narrower; the same letter again goes to the next name with it.
void FileList::typed(const QString &text) {
    if (!m_listing)
        return;
    if (m_typed.isEmpty() || m_typedAt.elapsed() > typingPause)
        m_typed.clear();
    m_typedAt.start();
    const bool same = !m_typed.isEmpty() && m_typed == QString(m_typed.size(), text.front());
    m_typed += text;

    const int first = hasParentLine() ? 1 : 0;
    const int row = qMax(0, lineOf(m_cursor) - first);
    const bool onRow = m_cursor.has_value();
    // The whole text first: "aa" may really be the start of a name.
    auto found =
        m_listing->findStart(m_typed, static_cast<size_t>(row + (m_typed.size() == 1 && onRow)));
    if (!found && same)
        found = m_listing->findStart(text, static_cast<size_t>(row + 1));
    if (found)
        setCursorLine(static_cast<int>(*found) + first);
}

void FileList::focusInEvent(QFocusEvent *event) {
    QAbstractScrollArea::focusInEvent(event);
    emit focused();
}

// ---- The mouse ----

void FileList::setHoverLine(int line, bool onIcon) {
    if (line == m_hoverLine && onIcon == m_hoverIcon)
        return;
    const int before = m_hoverLine;
    m_hoverLine = line;
    m_hoverIcon = onIcon;
    for (const int changed : {before, line})
        if (changed >= 0)
            viewport()->update(lineRect(changed).adjusted(-1, -1, 1, 1));
}

bool FileList::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave && m_held == 0)
        setHoverLine(-1, false);
    return QAbstractScrollArea::viewportEvent(event);
}

void FileList::mousePressEvent(QMouseEvent *event) {
    setFocus(Qt::MouseFocusReason);
    const QPoint position = event->position().toPoint();
    const int line = lineAt(position);
    m_pressedLine = -1;
    m_clickClears = false;
    if (event->button() != Qt::LeftButton)
        return;
    if (line < 0) {
        const bool add = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
        if (!add)
            changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        startBand(position, add);
        return;
    }

    const auto row = rowAtLine(line);
    const QRect icon = row ? iconRect(line, row->depth) : QRect();
    if (row && m_view == View::List && isFolderLike(*row) && position.x() < icon.left()) {
        setCursorLine(line);
        QKeyEvent key(QEvent::KeyPress, row->opened ? Qt::Key_Left : Qt::Key_Right, Qt::NoModifier);
        if (row->opened)
            keyPressEvent(&key);
        else
            emit folderOpenWanted(row->id);
        return;
    }

    const bool onIcon = row && icon.contains(position);
    if (event->modifiers() & Qt::ShiftModifier) {
        setCursorLine(line, true);
    } else if (row && (onIcon || event->modifiers() & Qt::ControlModifier)) {
        changeMarks([&](Listing &listing) {
            // The first click with Ctrl adds to what is under the cursor.
            if (!onIcon && listing.marks().count == 0 && m_cursor && *m_cursor != row->id)
                listing.mark(*m_cursor, true);
            listing.mark(row->id, !row->marked);
        });
        setCursorLine(line);
    } else {
        m_pressedLine = line;
        m_pressedAt = position;
        // A click on a marked file may be the start of a drag of all marked files.
        if (row && row->marked)
            m_clickClears = true;
        else if (m_listing->marks().count > 0)
            changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        setCursorLine(line);
    }
}

void FileList::mouseMoveEvent(QMouseEvent *event) {
    const QPoint position = event->position().toPoint();
    if (event->buttons() & Qt::LeftButton && m_banding) {
        m_bandTo = position;
        const int below = position.y() - viewport()->height();
        m_dropScrollStep = position.y() < 0 ? position.y() / 4 - 1 : below > 0 ? below / 4 + 1 : 0;
        if (m_dropScrollStep == 0)
            m_dropScroll.stop();
        else if (!m_dropScroll.isActive())
            m_dropScroll.start();
        updateBand();
        return;
    }
    if (event->buttons() & Qt::LeftButton) {
        const bool far =
            (position - m_pressedAt).manhattanLength() >= QApplication::startDragDistance();
        if (m_pressedLine >= 0 && far && rowAtLine(m_pressedLine))
            startDrag();
        return;
    }
    const int line = lineAt(position);
    const auto row = rowAtLine(line);
    setHoverLine(line, row && iconRect(line, row->depth).contains(position));
}

void FileList::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && m_pressedLine >= 0 && m_clickClears)
        changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
    m_pressedLine = -1;
    m_clickClears = false;
    if (m_banding) {
        m_banding = false;
        m_dropScroll.stop();
        viewport()->update();
    }
}

void FileList::mouseDoubleClickEvent(QMouseEvent *event) {
    const QPoint position = event->position().toPoint();
    const int line = lineAt(position);
    const auto row = rowAtLine(line);
    const QRect icon = row ? iconRect(line, row->depth) : QRect();
    const bool besideName =
        row && (isGrid() ? icon.contains(position) : position.x() < icon.right());
    if (event->button() != Qt::LeftButton || line < 0 || besideName || event->modifiers()) {
        mousePressEvent(event);
        return;
    }
    m_pressedLine = -1;
    if (row)
        emit activated(row->id);
    else
        emit parentWanted();
}

void FileList::wheelEvent(QWheelEvent *event) {
    if (isGrid() && event->modifiers() & Qt::ControlModifier) {
        const int turned = event->angleDelta().y();
        if (turned != 0)
            setTileSide(m_tile + (turned > 0 ? 16 : -16));
        event->accept();
        return;
    }
    if (!event->pixelDelta().isNull())
        verticalScrollBar()->setValue(verticalScrollBar()->value() - event->pixelDelta().y());
    else
        QAbstractScrollArea::wheelEvent(event);
    event->accept();
    const QPoint position = event->position().toPoint();
    const int line = lineAt(position);
    const auto row = rowAtLine(line);
    setHoverLine(line, row && iconRect(line, row->depth).contains(position));
}

void FileList::contextMenuEvent(QContextMenuEvent *event) {
    if (event->reason() != QContextMenuEvent::Mouse) {
        const int line = lineOf(m_cursor);
        const QRect rect = isGrid() ? tileRect(line) : lineRect(line);
        const int left = isGrid() ? rect.left() + px(8) : nameLeft(0);
        emit menuWanted(viewport()->mapToGlobal(QPoint(left, rect.bottom())), m_cursor.has_value());
        return;
    }
    const int line = lineAt(event->pos());
    const auto row = rowAtLine(line);
    if (row) {
        if (!row->marked && m_listing->marks().count > 0)
            changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        setCursorLine(line);
    }
    emit menuWanted(event->globalPos(), row.has_value());
}

// ---- Dragging ----

void FileList::startDrag() {
    const QList<QByteArray> paths = chosenPaths();
    m_pressedLine = -1;
    m_clickClears = false;
    if (paths.isEmpty())
        return;

    // Other programs cannot find a file that is in an archive.
    const bool packed = !m_listing->archive().isEmpty();
    auto *files = new QMimeData;
    QList<QUrl> urls;
    for (const QByteArray &path : paths)
        urls.append(QUrl::fromLocalFile(readable(path)));
    if (!packed)
        files->setUrls(urls);
    files->setData(pathsMimeType, paths.join('\0'));

    const Colors &colors = Theme::the().colors();
    const QString text = paths.size() == 1 ? readable(nameOf(paths.constFirst()))
                                           : tr("%1 items").arg(formatCount(paths.size()));
    const QFontMetrics metrics(m_font);
    const QString shown = metrics.elidedText(text, Qt::ElideMiddle, px(260));
    const QSize size(metrics.horizontalAdvance(shown) + px(24), px(32));
    QPixmap picture(size * devicePixelRatio());
    picture.setDevicePixelRatio(devicePixelRatio());
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.accent);
    painter.drawRoundedRect(QRect(QPoint(), size), px(8), px(8));
    painter.setPen(colors.onAccent);
    painter.setFont(m_font);
    painter.drawText(QRect(QPoint(), size), Qt::AlignCenter, shown);
    painter.end();

    auto *drag = new QDrag(this);
    drag->setMimeData(files);
    drag->setPixmap(picture);
    drag->setHotSpot(QPoint(-px(12), -px(8)));
    holdStill(true);
    if (packed)
        drag->exec(Qt::CopyAction);
    else
        drag->exec(Qt::CopyAction | Qt::MoveAction | Qt::LinkAction, Qt::MoveAction);
    holdStill(false);
}

QByteArray FileList::dropFolderAt(const QPoint &position, int *line) const {
    *line = -1;
    const int at = lineAt(position);
    if (at < 0)
        return m_folder;
    const auto row = rowAtLine(at);
    if (!row) {
        *line = at;
        return parentOf(m_folder);
    }
    if (isFolderLike(*row)) {
        *line = at;
        return joined(m_folder, m_listing->path(row->id));
    }
    // A file in an opened folder stands for that folder.
    if (const auto parent = m_listing->parent(row->id)) {
        *line = lineOf(parent);
        return joined(m_folder, m_listing->path(*parent));
    }
    return m_folder;
}

/// Nothing can be put into an archive.
bool FileList::canChange(const QByteArray &folder) const {
    const QByteArray archive = m_listing ? m_listing->archive() : QByteArray();
    return m_listing &&
           (archive.isEmpty() || (folder != archive && !Archives::contains(archive, folder)));
}

/// Ctrl and Alt copy, Shift moves. Without a key files are moved on the same disk and copied to
/// another one. Files of another program are copied, because it may still need them.
Qt::DropAction FileList::dropActionFor(const QDropEvent *event, const QByteArray &target) const {
    if (!(event->possibleActions() & Qt::MoveAction))
        return Qt::CopyAction;
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
        return Qt::CopyAction;
    if (event->modifiers() & Qt::ShiftModifier)
        return Qt::MoveAction;
    if (!event->mimeData()->hasFormat(pathsMimeType))
        return Qt::CopyAction;
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    return !paths.isEmpty() && onSameDisk(paths.constFirst(), target) ? Qt::MoveAction
                                                                      : Qt::CopyAction;
}

void FileList::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls() || event->mimeData()->hasFormat(pathsMimeType)) {
        event->setDropAction(dropActionFor(event, m_folder));
        event->accept();
    }
}

void FileList::dragMoveEvent(QDragMoveEvent *event) {
    const QPoint position = event->position().toPoint();
    int line = -1;
    const QByteArray target = dropFolderAt(position, &line);
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    bool useful = !paths.isEmpty() && canChange(target);
    const Qt::DropAction action = dropActionFor(event, target);
    for (const QByteArray &path : paths)
        if (target == path || target.startsWith(path + '/') ||
            (parentOf(path) == target && action == Qt::MoveAction))
            useful = false;

    if (line != m_dropLine)
        m_dropOpen.start();
    m_dropping = useful;
    m_dropLine = line;
    const int edge = px(lineHeight);
    m_dropScrollStep = position.y() < edge                          ? -px(8)
                       : position.y() > viewport()->height() - edge ? px(8)
                                                                    : 0;
    if (m_dropScrollStep != 0 && !m_dropScroll.isActive())
        m_dropScroll.start();
    else if (m_dropScrollStep == 0)
        m_dropScroll.stop();
    viewport()->update();
    if (useful) {
        event->setDropAction(action);
        event->accept();
    } else {
        event->ignore();
    }
}

void FileList::dragLeaveEvent(QDragLeaveEvent *) {
    m_dropping = false;
    m_dropLine = -1;
    m_dropOpen.stop();
    m_dropScroll.stop();
    viewport()->update();
}

void FileList::dropEvent(QDropEvent *event) {
    int line = -1;
    const QByteArray target = dropFolderAt(event->position().toPoint(), &line);
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    const Qt::DropAction action = dropActionFor(event, target);
    dragLeaveEvent(nullptr);
    if (paths.isEmpty() || !canChange(target))
        return;
    // The files are moved here, so the program they came from must not delete them.
    event->setDropAction(event->source() ? action : Qt::CopyAction);
    event->accept();
    emit dropped(paths, target, action);
}

// ---- Changing a name in its row ----

void FileList::startRename() {
    if (m_rename) {
        // The name, then all of it, then the extension, then the name again.
        const QString text = m_rename->text();
        const auto dot = static_cast<int>(text.lastIndexOf(u'.'));
        const auto length = static_cast<int>(text.size());
        const int start = m_rename->selectionStart();
        const auto selected = static_cast<int>(m_rename->selectedText().size());
        if (dot <= 0 || (start == 0 && selected == dot))
            m_rename->selectAll();
        else if (start == 0 && selected == length)
            m_rename->setSelection(dot + 1, length - dot - 1);
        else
            m_rename->setSelection(0, dot);
        return;
    }
    const auto row = m_cursor && m_listing ? m_listing->entry(*m_cursor) : std::nullopt;
    if (!row || !canChange(m_folder))
        return;
    ensureVisible(lineOf(m_cursor));
    const Colors &colors = Theme::the().colors();
    const QString name = displayName(*row);
    m_renamePath = joined(m_folder, m_listing->path(row->id));
    m_rename = new QLineEdit(name, viewport());
    m_rename->setFrame(false);
    m_rename->setFont(isFolderLike(*row) ? m_folderFont : m_font);
    m_rename->setStyleSheet(
        u"QLineEdit { background: %1; color: %2; border: 1px solid %3; "
        "border-radius: %4px; padding: 0 %5px; selection-background-color: %3; "
        "selection-color: %6; }"_s
            .arg(colors.raised.name(), colors.text.name(QColor::HexArgb), colors.accent.name())
            .arg(px(6))
            .arg(px(5))
            .arg(colors.onAccent.name()));
    m_rename->installEventFilter(this);
    m_renameProblem = new QLabel(viewport());
    m_renameProblem->setFont(uiFont(12, Weight::Medium));
    m_renameProblem->setStyleSheet(
        u"QLabel { background: %1; color: %2; border-radius: %3px; padding: %4px %5px; }"_s
            .arg(colors.raised.name(), colors.danger.name())
            .arg(px(6))
            .arg(px(3))
            .arg(px(8)));
    m_renameProblem->hide();
    connect(m_rename, &QLineEdit::textChanged, m_renameProblem, &QWidget::hide);
    placeRename();
    m_rename->show();
    m_rename->setFocus();
    const auto dot = static_cast<int>(name.lastIndexOf(u'.'));
    if (dot > 0 && !isFolderLike(*row))
        m_rename->setSelection(0, dot);
    else
        m_rename->selectAll();
    viewport()->update();
}

void FileList::placeRename() {
    if (!m_rename || !m_cursor)
        return;
    const auto row = m_listing->entry(*m_cursor);
    if (!row)
        return;
    if (isGrid()) {
        const QRect tile = tileRect(lineOf(m_cursor));
        const QRect name = tileName(tile);
        m_rename->setAlignment(Qt::AlignHCenter);
        m_rename->setGeometry(tile.left() + px(2), name.top() - px(3), tile.width() - px(4),
                              px(lineHeight - 6));
        m_renameProblem->move(tile.left() + px(2), name.top() + px(lineHeight - 6));
        return;
    }
    const QRect line = lineRect(lineOf(m_cursor));
    const Place name = places().constFirst();
    const int left = nameLeft(row->depth) - px(6);
    m_rename->setGeometry(left, line.top() + px(3), name.left + name.width - left,
                          px(lineHeight - 6));
    m_renameProblem->move(left, line.top() + px(lineHeight + 2));
}

/// Ends the change of a name. `go` opens the name of the next (1) or previous (-1) entry after it.
/// A name that cannot be used keeps the field open, unless the person has gone elsewhere
/// (`leaving`).
void FileList::finishRename(bool accept, int go, bool leaving) {
    if (!m_rename || m_renameEnding)
        return;
    const QString name = m_rename->text();
    const auto row = m_cursor && m_listing ? m_listing->entry(*m_cursor) : std::nullopt;
    const bool changed = accept && row && name != displayName(*row);
    if (changed) {
        QString problem;
        const QByteArray wanted = name.toUtf8();
        if (name.trimmed().isEmpty())
            problem = tr("A name cannot be empty");
        else if (name.contains(u'/'))
            problem = tr("A name cannot contain /");
        else if (wanted == "." || wanted == "..")
            problem = tr("This name is reserved");
        else if (wanted.size() > 255)
            problem = tr("This name is too long");
        else if (const QByteArray folder = parentOf('/' + m_listing->path(*m_cursor)).sliced(1);
                 m_listing->find(folder.isEmpty() ? wanted : folder + '/' + wanted))
            problem = tr("This name is already taken");
        if (!problem.isEmpty() && leaving) {
            finishRename(false);
            return;
        }
        if (!problem.isEmpty()) {
            m_renameProblem->setText(problem);
            m_renameProblem->adjustSize();
            m_renameProblem->show();
            m_renameProblem->raise();
            m_rename->setFocus();
            return;
        }
    }

    m_renameEnding = true;
    m_rename->deleteLater();
    m_renameProblem->deleteLater();
    m_rename = nullptr;
    m_renameProblem = nullptr;
    m_renameEnding = false;
    if (m_active)
        setFocus();
    const QByteArray path = m_renamePath;
    viewport()->update();
    if (changed)
        emit renameWanted(path, name);
    if (go != 0) {
        const int line = lineOf(m_cursor) + go;
        if (rowAtLine(line)) {
            setCursorLine(line);
            startRename();
            return;
        }
    }
    emit released();
}

bool FileList::eventFilter(QObject *watched, QEvent *event) {
    if (watched != m_rename)
        return QAbstractScrollArea::eventFilter(watched, event);
    if (event->type() == QEvent::FocusOut &&
        static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) {
        // Later: a field that is just losing the focus must not be deleted.
        QMetaObject::invokeMethod(
            this, [this] { finishRename(true, 0, true); }, Qt::QueuedConnection);
    } else if (event->type() == QEvent::KeyPress) {
        switch (static_cast<QKeyEvent *>(event)->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Tab:
            finishRename(true);
            return true;
        case Qt::Key_Escape:
            finishRename(false);
            return true;
        case Qt::Key_Down:
            finishRename(true, 1);
            return true;
        case Qt::Key_Up:
            finishRename(true, -1);
            return true;
        default:
            break;
        }
    }
    return QAbstractScrollArea::eventFilter(watched, event);
}
