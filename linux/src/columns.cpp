#include "columns.h"

#include "format.h"
#include "theme.h"

#include <QFuture>
#include <QMouseEvent>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {
constexpr int columnLeast = 170;
constexpr int columnMost = 300;
/// A cursor that moves faster than this only has to be followed when it stops.
constexpr int hurry = 90;
} // namespace

Columns::Columns(FileList *list, QWidget *pane)
    : QObject(pane), m_list(list), m_pane(pane), m_info(new FileInfo(pane)) {
    m_info->hide();
    m_below = newSide();
    m_wait.setSingleShot(true);
    m_wait.setInterval(hurry);
    connect(&m_wait, &QTimer::timeout, this, &Columns::lookBelow);
    m_slow.setSingleShot(true);
    m_slow.setInterval(200);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        // Better nothing than the files of another folder.
        for (Side &side : m_above)
            if (!side.folder.isEmpty() && side.list->folder() != side.folder)
                side.list->setListing(nullptr, side.folder);
        if (!m_below.folder.isEmpty() && m_below.list->folder() != m_below.folder)
            m_below.list->setListing(nullptr, m_below.folder);
    });
    connect(m_list, &FileList::cursorChanged, this, [this] {
        if (!m_on)
            return;
        const bool fast = m_moved.isValid() && m_moved.elapsed() < hurry;
        m_moved.start();
        if (fast)
            m_wait.start();
        else
            lookBelow();
    });
    connect(m_list, &FileList::sortChanged, this, &Columns::updateLooks);
}

Columns::Side Columns::newSide() {
    Side side;
    side.list = new FileList(m_pane);
    side.list->hide();
    side.list->setView(FileList::View::Columns);
    side.list->setFocusPolicy(Qt::NoFocus);
    side.list->viewport()->installEventFilter(this);
    connect(side.list, &FileList::dropped, this, &Columns::dropped);
    updateLooksOf(side.list);
    return side;
}

void Columns::setOn(bool on) {
    if (on == m_on)
        return;
    m_on = on;
    if (on) {
        arrive();
        return;
    }
    m_wait.stop();
    m_slow.stop();
    m_kept.clear();
    m_borders.clear();
    for (Side &side : m_above) {
        side.folder.clear();
        side.list->hide();
    }
    m_below.folder.clear();
    m_below.list->hide();
    m_info->hide();
    emit foldersChanged();
}

QList<FileList *> Columns::above() const {
    QList<FileList *> lists;
    for (const Side &side : m_above)
        if (!side.folder.isEmpty())
            lists.append(side.list);
    return lists;
}

QSet<QByteArray> Columns::folders() const {
    QSet<QByteArray> folders;
    if (!m_on)
        return folders;
    for (const Side &side : m_above)
        if (!side.folder.isEmpty())
            folders.insert(side.folder);
    if (!m_below.folder.isEmpty())
        folders.insert(m_below.folder);
    return folders;
}

void Columns::updateLooks() {
    for (const Side &side : std::as_const(m_above))
        updateLooksOf(side.list);
    updateLooksOf(m_below.list);
    m_info->setGround(m_list->ground());
}

void Columns::updateLooksOf(FileList *list) {
    list->setHiddenShown(m_list->isHiddenShown());
    list->setStriped(m_list->isStriped());
    list->setPictures(m_list->arePicturesShown());
    list->setTint(m_list->tint());
    list->sortBy(m_list->sortColumn(), m_list->sortOrder());
}

// ---- Which folders ----

void Columns::leave() {
    if (!m_on || !m_list->listing())
        return;
    // In another column nothing is marked: commands are about the list of the pane.
    m_list->listing()->markAll(NC_UNMARK_ALL);
    m_kept.insert(m_list->folder(), {m_list->sharedListing(), m_list->scrollPosition()});
}

void Columns::arrive() {
    if (!m_on)
        return;
    const QByteArray folder = m_list->folder();
    // It stood in another column a moment ago: the rows stay where they were.
    const auto keepPlace = [&](const Side &side) {
        if (side.folder == folder && side.list->listing()) {
            m_list->setScrollPosition(side.list->scrollPosition());
            m_list->showCursor();
        }
    };
    for (const Side &side : std::as_const(m_above))
        keepPlace(side);
    keepPlace(m_below);

    for (Side &side : m_above)
        if (!side.folder.isEmpty() && side.list->listing() && side.list->folder() == side.folder)
            m_kept.insert(side.folder, {side.list->sharedListing(), side.list->scrollPosition()});
    arrange();
    m_moved.invalidate();
    lookBelow();
    m_kept.clear();
}

/// Decides how many columns there is room for, and what is in those to the left.
void Columns::arrange() {
    if (!m_on || m_area.width() <= 0)
        return;
    const int fit = qMax(1, m_area.width() / px(columnLeast));
    const bool beside = fit > 1;
    QList<QByteArray> chain;
    for (QByteArray folder = m_list->folder(); folder.size() > 1 && chain.size() < fit - 2;) {
        folder = parentOf(folder);
        chain.prepend(folder);
    }
    while (m_above.size() < chain.size())
        m_above.append(newSide());

    // A list that has the right folder already is used for it.
    for (qsizetype i = 0; i < chain.size(); ++i)
        for (qsizetype j = i; j < m_above.size(); ++j)
            if (m_above.at(j).folder == chain.at(i) && i != j)
                m_above.swapItemsAt(i, j);
    for (qsizetype i = 0; i < m_above.size(); ++i) {
        Side &side = m_above[i];
        if (i >= chain.size()) {
            side.folder.clear();
            ++side.request;
            side.list->hide();
            continue;
        }
        show(side, chain.at(i), nameOf(i + 1 < chain.size() ? chain.at(i + 1) : m_list->folder()));
    }

    // Names need no more than so much; the last column takes the rest, and a little more than the
    // others, because it may show a picture.
    const double columns = static_cast<double>(chain.size()) + 1 + (beside ? 1.25 : 0);
    const int wide =
        beside ? qMin(qRound(m_area.width() / columns), px(columnMost)) : m_area.width();
    const int line = 1;
    int left = m_area.left();
    m_borders.clear();
    const auto put = [&](QWidget *widget, int width) {
        widget->setGeometry(left, m_area.top(), width, m_area.height());
        left += width;
    };
    for (qsizetype i = 0; i < chain.size(); ++i) {
        put(m_above.at(i).list, wide - line);
        m_above.at(i).list->show();
        m_borders.append(left);
        left += line;
    }
    put(m_list, beside ? wide - line : wide);
    if (beside) {
        m_borders.append(left);
        left += line;
        const QRect rest(left, m_area.top(), m_area.right() - left + 1, m_area.height());
        m_info->setGeometry(rest);
        m_below.list->setGeometry(rest);
    } else {
        m_below.folder.clear();
        m_below.list->hide();
        m_info->hide();
    }
    m_pane->update();
}

void Columns::place(const QRect &area) {
    if (!m_on) {
        m_list->setGeometry(area);
        return;
    }
    const bool changed = area.width() != m_area.width();
    m_area = area;
    arrange();
    if (changed)
        lookBelow();
}

/// What is under the cursor goes into the last column.
void Columns::lookBelow() {
    m_wait.stop();
    if (!m_on || m_borders.isEmpty())
        return;
    const auto row =
        m_list->listing() && m_list->cursor() ? m_list->listing()->entry(*m_list->cursor())
                                              : std::nullopt;
    const QByteArray path = row ? joined(m_list->folder(), m_list->cursorPath()) : QByteArray();
    if (row && isFolderLike(*row)) {
        if (m_below.list->isHidden())
            m_below.list->setListing(nullptr, path);
        show(m_below, path, {});
        m_info->hide();
        m_below.list->show();
    } else {
        m_below.folder.clear();
        ++m_below.request;
        m_below.list->hide();
        if (row && m_info->path() != path)
            m_info->showFile(path);
        else if (!row)
            m_info->showWords({}, {}, Icon::None);
        m_info->show();
    }
    emit foldersChanged();
}

// ---- Reading ----

void Columns::show(Side &side, const QByteArray &folder, const QByteArray &cursor) {
    side.cursor = cursor;
    const bool same = side.folder == folder && side.list->folder() == folder;
    side.folder = folder;
    if (same && side.list->listing()) {
        if (side.list->cursorPath() != cursor)
            side.list->setCursorPath(cursor);
        return;
    }
    ++side.request;
    if (const auto kept = m_kept.constFind(folder); kept != m_kept.cend()) {
        present(side, kept->listing, kept->scroll);
        return;
    }
    if (!m_slow.isActive())
        m_slow.start();
    read(folder, side.list, side.request);
}

void Columns::read(const QByteArray &folder, FileList *list, int request) {
    auto promise = std::make_shared<QPromise<Listing::Opened>>();
    promise->future().then(this, [this, list, request](const Listing::Opened &result) {
        const auto answer = [&](Side &side) {
            if (side.list != list || side.request != request || side.folder.isEmpty())
                return;
            const bool again = side.list->folder() == side.folder && side.list->listing();
            present(side, result.listing, again ? side.list->scrollPosition() : -1);
            if (!result.listing)
                side.list->setMessage(result.code == NC_ERROR_PERMISSION_DENIED
                                          ? tr("You do not have permission to open this folder")
                                          : result.error);
        };
        for (Side &side : m_above)
            answer(side);
        answer(m_below);
    });
    QThreadPool::globalInstance()->start([promise, folder] {
        promise->start();
        promise->addResult(Listing::open(folder));
        promise->finish();
    });
}

void Columns::present(Side &side, std::shared_ptr<Listing> listing, int scroll) {
    side.list->setListing(std::move(listing), side.folder, side.cursor);
    if (side.cursor.isEmpty())
        side.list->setCursor(std::nullopt);
    if (scroll >= 0) {
        side.list->setScrollPosition(scroll);
        if (!side.cursor.isEmpty())
            side.list->showCursor();
    }
}

void Columns::readAgain(const QByteArray &folder) {
    const auto again = [&](Side &side) {
        if (side.folder == folder)
            read(folder, side.list, ++side.request);
    };
    for (Side &side : m_above)
        again(side);
    again(m_below);
}

// ---- The mouse ----

bool Columns::eventFilter(QObject *watched, QEvent *event) {
    const bool pressed = event->type() == QEvent::MouseButtonPress ||
                         event->type() == QEvent::MouseButtonDblClick;
    if (!pressed)
        return QObject::eventFilter(watched, event);
    auto *list = qobject_cast<FileList *>(watched->parent());
    if (list && list->listing()) {
        const QByteArray path = list->pathAt(static_cast<QMouseEvent *>(event)->position().toPoint());
        // Beside the names of a folder above there is nothing to choose.
        if (!path.isEmpty() || list == m_below.list)
            emit folderWanted(list->folder(), path);
    }
    return true;
}
