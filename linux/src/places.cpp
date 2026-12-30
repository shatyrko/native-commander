#include "places.h"

#include "clipboard.h"
#include "file_drag.h"
#include "format.h"
#include "latin_key.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QContextMenuEvent>
#include <QFuture>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPromise>
#include <QScrollBar>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThreadPool>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {

Icon iconFor(const QByteArray &path) {
    if (path == homeFolder())
        return Icon::Home;
    const auto is = [&](QStandardPaths::StandardLocation place) {
        return readable(path) == QStandardPaths::writableLocation(place);
    };
    if (is(QStandardPaths::DesktopLocation))
        return Icon::Desktop;
    if (is(QStandardPaths::DownloadLocation))
        return Icon::Download;
    if (is(QStandardPaths::PicturesLocation))
        return Icon::Image;
    if (is(QStandardPaths::MusicLocation))
        return Icon::Music;
    if (is(QStandardPaths::MoviesLocation))
        return Icon::Film;
    return Icon::Folder;
}

QString titleFor(const QByteArray &path) {
    if (path == homeFolder())
        return Places::tr("Home");
    return path.size() <= 1 ? u"/"_s : readable(nameOf(path));
}

} // namespace

Places::Places(Store &store, QWidget *parent) : QAbstractScrollArea(parent), m_store(store) {
    setFrameShape(QFrame::NoFrame);
    // Only the command that moves the keys here gives it the focus, never a click.
    setFocusPolicy(Qt::NoFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAcceptDrops(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    m_diskTimer.setInterval(5'000);
    connect(&m_diskTimer, &QTimer::timeout, this, [this] {
        if (isVisible())
            askForDisks();
    });
    m_diskTimer.start();
    connect(&Theme::the(), &Theme::changed, this, &Places::rebuild);
    rebuild();
    askForDisks();
}

/// Disks where a person has files: not the many small mounts of the system itself.
QList<Places::Disk> Places::readDisks() {
    QList<Disk> disks;
    for (const QStorageInfo &storage : QStorageInfo::mountedVolumes()) {
        const QByteArray path = QFile::encodeName(storage.rootPath());
        const bool root = path == "/";
        const bool removable = path.startsWith("/run/media/") || path.startsWith("/media/");
        const bool ours = removable || path.startsWith("/mnt/") || path == "/mnt";
        if (!storage.isValid() || !storage.isReady() || !(root || ours))
            continue;
        const QString label = storage.name();
        disks.append({path,
                      root              ? tr("File System")
                      : label.isEmpty() ? titleFor(path)
                                        : label,
                      static_cast<quint64>(qMax<qint64>(0, storage.bytesAvailable())),
                      static_cast<quint64>(qMax<qint64>(0, storage.bytesTotal())), removable});
    }
    return disks;
}

/// On another thread: a network disk that does not answer would stop the window.
void Places::askForDisks() {
    if (m_isFixed)
        return;
    // Something may have changed since the question that is on its way.
    m_askAgain = m_asking;
    if (m_asking)
        return;
    m_asking = true;
    using Answer = std::pair<QList<Disk>, QList<ServerState>>;
    auto promise = std::make_shared<QPromise<Answer>>();
    promise->future().then(this, [this](const Answer &answer) {
        m_asking = false;
        if (!m_isFixed)
            present(answer.first, answer.second);
        if (m_askAgain)
            askForDisks();
    });
    QThreadPool::globalInstance()->start([promise, kept = m_store.settings.servers] {
        promise->start();
        promise->addResult(Answer(readDisks(), ServerSystem::the().look(kept)));
        promise->finish();
    });
}

void Places::setDisks(const QList<Disk> &disks) {
    m_isFixed = true;
    present(disks, m_servers);
}

void Places::setServers(const QList<ServerState> &servers) {
    m_isFixed = true;
    present(m_disks, servers);
}

void Places::present(const QList<Disk> &disks, const QList<ServerState> &servers) {
    if (disks == m_disks && servers == m_servers)
        return;
    m_disks = disks;
    m_servers = servers;
    QMap<QByteArray, QString> names;
    for (const ServerState &state : servers)
        if (!state.root.isEmpty() && !names.contains(state.root))
            names.insert(state.root, nameOfRoot(state.server));
    setServerNames(names);
    rebuild();
    emit serversChanged();
}

// ---- Servers ----

void Places::setConnecting(const Server &server, bool connecting) {
    m_connecting.removeIf([&](const Server &one) { return one.address == server.address; });
    if (connecting)
        m_connecting.append(server);
    rebuild();
}

std::optional<ServerState> Places::server(const QString &address) const {
    for (const ServerState &state : m_servers)
        if (state.server.address == address)
            return state;
    return std::nullopt;
}

std::optional<ServerState> Places::serverWith(const QByteArray &folder) const {
    for (const ServerState &state : m_servers)
        if (!state.root.isEmpty() && (folder == state.root || folder.startsWith(state.root + '/')))
            return state;
    return std::nullopt;
}

std::optional<ServerState> Places::serverWithKeys() const {
    if (!hasFocus() || m_keyLine < 0 || m_lines.at(m_keyLine).root.isEmpty())
        return std::nullopt;
    return serverWith(m_lines.at(m_keyLine).root);
}

void Places::addServers(const std::function<void(const QString &)> &section,
                        const std::function<void(Line, double)> &add) {
    QList<ServerState> all = m_servers;
    for (const Server &server : std::as_const(m_connecting))
        if (!this->server(server.address))
            all.append({server, false, {}, {}});
    if (all.isEmpty())
        return;
    section(tr("Servers"));
    for (const ServerState &state : std::as_const(all)) {
        Line line;
        line.kind = Line::Kind::Place;
        line.title = nameOfServer(state.server);
        line.server = state.server.address;
        line.root = state.root;
        line.path = state.start;
        line.icon = Icon::Server;
        line.leaving = !state.root.isEmpty() && m_leaving.contains(state.root);
        line.connecting =
            std::any_of(m_connecting.cbegin(), m_connecting.cend(),
                        [&](const Server &one) { return one.address == state.server.address; });
        line.note = line.connecting ? tr("Connecting…")
                    : line.leaving  ? tr("Disconnecting…")
                                    : QString();
        line.removable = line.connecting || !state.root.isEmpty();
        add(line, 36);
    }
}

/// What a click does, and Enter.
void Places::go(int line) {
    const Line to = m_lines.at(line);
    if (!to.path.isEmpty())
        emit folderWanted(to.path);
    else if (!to.connecting)
        emit serverWanted(to.server);
}

std::optional<Places::Disk> Places::removableWith(const QByteArray &folder) const {
    for (const Disk &disk : m_disks)
        if (disk.removable && (folder == disk.path || folder.startsWith(disk.path + '/')))
            return disk;
    return std::nullopt;
}

std::optional<Places::Disk> Places::removableWithKeys() const {
    if (!hasFocus() || m_keyLine < 0 || !m_lines.at(m_keyLine).removable ||
        !m_lines.at(m_keyLine).server.isEmpty())
        return std::nullopt;
    return removableWith(m_lines.at(m_keyLine).path);
}

bool Places::hasRemovable() const {
    return std::any_of(m_disks.cbegin(), m_disks.cend(),
                       [](const Disk &disk) { return disk.removable; });
}

std::optional<Places::Disk> Places::onlyRemovable() const {
    std::optional<Disk> only;
    for (const Disk &disk : m_disks) {
        if (!disk.removable)
            continue;
        if (only)
            return std::nullopt;
        only = disk;
    }
    return only;
}

void Places::setEjecting(const QByteArray &disk, bool ejecting) {
    if (ejecting)
        m_leaving.insert(disk);
    else
        m_leaving.remove(disk);
    rebuild();
}

void Places::rebuild() {
    m_lines.clear();
    int top = px(10);
    const auto add = [&](Line line, double height) {
        line.top = top;
        line.height = px(height);
        top += line.height;
        m_lines.append(line);
    };
    const auto section = [&](const QString &title) {
        if (!m_lines.isEmpty())
            add({}, 14);
        Line line;
        line.kind = Line::Kind::Section;
        line.title = title;
        add(line, 30);
    };
    const auto disk = [&](const Disk &from) {
        Line line;
        line.kind = Line::Kind::Place;
        line.title = from.name;
        line.leaving = m_leaving.contains(from.path);
        line.note = line.leaving ? tr("Ejecting…") : tr("%1 free").arg(formatSize(from.free));
        line.removable = from.removable;
        line.path = from.path;
        line.icon = from.removable ? Icon::Usb : Icon::Disk;
        line.used = from.total > 0
                        ? 1 - static_cast<double>(from.free) / static_cast<double>(from.total)
                        : -1;
        add(line, 42);
    };

    section(tr("Locations"));
    for (const Disk &from : std::as_const(m_disks))
        if (from.path == "/")
            disk(from);
    if (m_disks.isEmpty()) {
        Line line;
        line.kind = Line::Kind::Place;
        line.title = tr("File System");
        line.path = "/";
        line.icon = Icon::Disk;
        add(line, 42);
    }

    section(tr("Favorites"));
    for (qsizetype i = 0; i < m_store.settings.favorites.size(); ++i) {
        const Favorite &favorite = m_store.settings.favorites.at(i);
        Line line;
        line.kind = Line::Kind::Place;
        line.title = favorite.name.isEmpty() ? titleFor(favorite.path) : favorite.name;
        line.path = favorite.path;
        line.icon = iconFor(favorite.path);
        line.favorite = static_cast<int>(i);
        add(line, 36);
    }

    if (m_disks.size() > 1) {
        section(tr("Devices"));
        for (const Disk &from : std::as_const(m_disks))
            if (from.path != "/")
                disk(from);
    }

    addServers(section, add);

    if (m_store.settings.recentShown && !m_recent.isEmpty()) {
        section(tr("Recent"));
        for (const QByteArray &path : std::as_const(m_recent)) {
            Line line;
            line.kind = Line::Kind::Place;
            line.title = titleFor(path);
            line.note = readableShort(parentOf(path));
            line.path = path;
            line.icon = Icon::Clock;
            add(line, 36);
        }
    }
    m_hovered = m_pressed = m_dropLine = -1;
    m_keyLine = qMin(m_keyLine, static_cast<int>(m_lines.size()) - 1);
    updateScrollBar();
    viewport()->update();
}

void Places::setCurrent(const QByteArray &folder) {
    m_current = folder;
    viewport()->update();
}

void Places::setRecent(const QList<QByteArray> &folders) {
    if (folders != m_recent) {
        m_recent = folders;
        rebuild();
    }
}

void Places::addFavorite(const QByteArray &folder) {
    for (const Favorite &favorite : std::as_const(m_store.settings.favorites))
        if (favorite.path == folder)
            return;
    m_store.settings.favorites.append({folder, QString()});
    m_store.save();
    rebuild();
}

QList<Places::Entry> Places::entries() const {
    QList<Entry> entries;
    QString section;
    for (const Line &line : m_lines) {
        if (line.kind == Line::Kind::Section)
            section = line.title;
        else if (line.kind == Line::Kind::Place)
            entries.append(
                {line.title, line.path, line.icon, std::exchange(section, QString()), line.server});
    }
    return entries;
}

void Places::updateScrollBar() {
    const int length =
        m_lines.isEmpty() ? 0 : m_lines.constLast().top + m_lines.constLast().height + px(10);
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(36));
    verticalScrollBar()->setRange(0, qMax(0, length - viewport()->height()));
}

void Places::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

int Places::lineAt(int y) const {
    const int at = y + verticalScrollBar()->value();
    for (qsizetype i = 0; i < m_lines.size(); ++i)
        if (at >= m_lines.at(i).top && at < m_lines.at(i).top + m_lines.at(i).height)
            return m_lines.at(i).kind == Line::Kind::Place ? static_cast<int>(i) : -1;
    return -1;
}

QRect Places::ejectRect(const Line &line) const {
    const int side = px(24);
    const QRect where(0, line.top - verticalScrollBar()->value(), viewport()->width(), line.height);
    // Below the title of a disk is a bar.
    const int bar = line.used >= 0 ? px(6) : 0;
    return QRect(where.right() - px(12) - side, where.top() + (where.height() - bar - side) / 2,
                 side, side);
}

QRect Places::ejectRectOf(const QByteArray &disk) const {
    for (const Line &line : m_lines)
        if (line.removable && line.path == disk)
            return ejectRect(line);
    return {};
}

QRect Places::buttonRectOf(const QString &address) const {
    for (const Line &line : m_lines)
        if (line.removable && line.server == address)
            return ejectRect(line);
    return {};
}

bool Places::isOnEject(const QPoint &at) const {
    const int line = lineAt(at.y());
    return line >= 0 && m_lines.at(line).removable && ejectRect(m_lines.at(line)).contains(at);
}

void Places::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(viewport()->rect(), colors.side);
    const int offset = verticalScrollBar()->value();
    for (qsizetype i = 0; i < m_lines.size(); ++i) {
        const Line &line = m_lines.at(i);
        const QRect where(0, line.top - offset, viewport()->width(), line.height);
        if (line.kind == Line::Kind::Gap || !where.intersects(viewport()->rect()))
            continue;
        if (line.kind == Line::Kind::Section) {
            painter.setFont(uiFont(13, Weight::Bold));
            painter.setPen(colors.second);
            painter.drawText(where.adjusted(px(18), 0, -px(12), 0), Qt::AlignVCenter, line.title);
            continue;
        }

        const QRectF plate = QRectF(where).adjusted(px(8), 1, -px(8), -1);
        const bool current = !line.path.isEmpty() && line.path == m_current;
        // A server that is not connected is only a possibility.
        const bool pale = !line.server.isEmpty() && line.root.isEmpty();
        QColor fill;
        if (current)
            fill = withAlpha(colors.accent, 0.22);
        else if (i == m_hovered)
            fill = colors.tint(0.07);
        const bool ring = i == m_dropLine || (i == m_keyLine && hasFocus());
        if (fill.isValid() || ring) {
            painter.setBrush(fill.isValid() ? QBrush(fill) : QBrush(Qt::NoBrush));
            painter.setPen(ring ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
            painter.drawRoundedRect(plate, px(8), px(8));
        }
        const bool disk = line.used >= 0;
        const QRect text = where.adjusted(px(48), 0, -px(18), disk ? -px(6) : 0);
        drawIcon(painter, QRect(px(18), text.top(), px(20), text.height()), line.icon, pxf(18),
                 current ? colors.accent
                 : pale  ? colors.tint(0.4)
                         : colors.icon);
        const QFont titleFont = uiFont(14, Weight::Medium);
        const QFont noteFont = uiFont(12);
        const int title = QFontMetrics(titleFont).horizontalAdvance(line.title);
        QRect note = text;
        if (line.removable) {
            const QRect button = ejectRect(line);
            note.setRight(button.left() - px(2));
            const bool over = i == m_hovered && m_overEject && !line.leaving;
            if (over) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(colors.tint(0.13));
                painter.drawRoundedRect(button, px(6), px(6));
            }
            drawIcon(painter, button, line.connecting ? Icon::X : Icon::Eject, pxf(15),
                     line.leaving ? colors.tint(0.3)
                     : over       ? colors.text
                                  : colors.icon);
        }
        const int room = note.width() - title - px(12);
        painter.setFont(titleFont);
        painter.setPen(pale ? colors.second : colors.text);
        painter.drawText(
            text, Qt::AlignVCenter,
            painter.fontMetrics().elidedText(line.title, Qt::ElideMiddle, note.width()));
        if (!line.note.isEmpty() && room > px(40)) {
            painter.setFont(noteFont);
            painter.setPen(colors.second);
            painter.drawText(note, Qt::AlignVCenter | Qt::AlignRight,
                             painter.fontMetrics().elidedText(
                                 line.note,
                                 // The end of a path says more than its beginning.
                                 line.note.contains(u'/') ? Qt::ElideLeft : Qt::ElideRight, room));
        }
        if (disk) {
            const QRectF bar(text.left(), where.bottom() - pxf(8), text.width(), pxf(3));
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.tint(0.13));
            painter.drawRoundedRect(bar, pxf(1.5), pxf(1.5));
            QRectF used = bar;
            used.setWidth(bar.width() * qBound(0.0, line.used, 1.0));
            painter.setBrush(line.used >= 0.95   ? colors.danger
                             : line.used >= 0.85 ? colors.warning
                                                 : colors.tint(0.45));
            painter.drawRoundedRect(used, pxf(1.5), pxf(1.5));
        }
    }
}

// ---- The mouse and the keys ----

void Places::setHover(int line) {
    if (line != m_hovered) {
        m_hovered = line;
        viewport()->update();
    }
}

bool Places::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave)
        setHover(-1);
    return QAbstractScrollArea::viewportEvent(event);
}

void Places::mouseMoveEvent(QMouseEvent *event) {
    const QPoint at = event->position().toPoint();
    const bool overEject = isOnEject(at);
    if (std::exchange(m_overEject, overEject) != overEject)
        viewport()->update();
    setHover(lineAt(at.y()));
}

void Places::mousePressEvent(QMouseEvent *event) {
    m_pressed = event->button() == Qt::LeftButton ? lineAt(event->position().toPoint().y()) : -1;
    m_ejectPressed = isOnEject(event->position().toPoint());
}

void Places::mouseReleaseEvent(QMouseEvent *event) {
    const int line = lineAt(event->position().toPoint().y());
    if (line >= 0 && line == m_pressed) {
        const Line on = m_lines.at(line);
        if (!m_ejectPressed)
            go(line);
        else if (!isOnEject(event->position().toPoint()))
            ;
        else if (on.connecting)
            emit stopWanted(on.server);
        else if (!on.root.isEmpty())
            emit disconnectWanted(on.root);
        else
            emit ejectWanted(on.path);
    }
    m_pressed = -1;
}

void Places::contextMenuEvent(QContextMenuEvent *event) {
    const int line = lineAt(event->pos().y());
    if (line < 0)
        return;
    const Line on = m_lines.at(line);
    if (on.server.isEmpty())
        emit menuWanted(on.path, on.favorite, event->globalPos());
    else
        emit serverMenuWanted(on.server, event->globalPos());
}

void Places::takeKeys() {
    m_keyLine = -1;
    for (qsizetype i = 0; i < m_lines.size() && m_keyLine < 0; ++i)
        if (m_lines.at(i).path == m_current && !m_current.isEmpty() &&
            m_lines.at(i).kind == Line::Kind::Place)
            m_keyLine = static_cast<int>(i);
    if (m_keyLine < 0)
        moveKeys(1);
    setFocus();
}

void Places::moveKeys(int by) {
    int line = m_keyLine + by;
    while (line >= 0 && line < m_lines.size() && m_lines.at(line).kind != Line::Kind::Place)
        line += by;
    if (line < 0 || line >= m_lines.size())
        return;
    m_keyLine = line;
    const Line &to = m_lines.at(line);
    QScrollBar *bar = verticalScrollBar();
    if (to.top < bar->value())
        bar->setValue(to.top);
    else if (to.top + to.height > bar->value() + viewport()->height())
        bar->setValue(to.top + to.height - viewport()->height());
    viewport()->update();
}

bool Places::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        event->setAccepted(isKeyOfPanel(static_cast<QKeyEvent *>(event)));
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void Places::keyPressEvent(QKeyEvent *event) {
    switch (event->key()) {
    case Qt::Key_Up:
        moveKeys(-1);
        return;
    case Qt::Key_Down:
        moveKeys(1);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_keyLine >= 0)
            go(m_keyLine);
        emit keysReturned();
        return;
    case Qt::Key_Escape:
    case Qt::Key_Tab:
        emit keysReturned();
        return;
    default:
        QAbstractScrollArea::keyPressEvent(event);
    }
}

void Places::focusOutEvent(QFocusEvent *) {
    viewport()->update();
}

// ---- Dropping files ----

void Places::dragEnterEvent(QDragEnterEvent *event) {
    if (!pathsIn(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void Places::dragMoveEvent(QDragMoveEvent *event) {
    m_dropLine = lineAt(event->position().toPoint().y());
    viewport()->update();
    event->accept();
}

void Places::dragLeaveEvent(QDragLeaveEvent *) {
    m_dropLine = -1;
    viewport()->update();
}

/// On a place: the files go there. Beside the places: a folder becomes a favorite.
void Places::dropEvent(QDropEvent *event) {
    const int line = lineAt(event->position().toPoint().y());
    const QList<QByteArray> paths = pathsIn(event->mimeData());
    dragLeaveEvent(nullptr);
    if (line >= 0 && m_lines.at(line).path.isEmpty())
        return;
    if (line >= 0) {
        const bool copy =
            event->modifiers() & (Qt::ControlModifier | Qt::AltModifier) || !event->source() ||
            !(event->possibleActions() & Qt::MoveAction) ||
            (isFromShelf(event->mimeData()) && !(event->modifiers() & Qt::ShiftModifier));
        event->setDropAction(event->source() && !copy ? Qt::MoveAction : Qt::CopyAction);
        event->accept();
        emit dropped(paths, m_lines.at(line).path, copy ? Qt::CopyAction : Qt::MoveAction);
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    for (const QByteArray &path : paths)
        if (QFileInfo(QFile::decodeName(path)).isDir())
            addFavorite(path);
}
