#include "folder_watcher.h"

#include <QSocketNotifier>

#include <array>

#include <sys/inotify.h>
#include <unistd.h>

namespace {
constexpr uint32_t interesting = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
                                 IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF |
                                 IN_ONLYDIR | IN_EXCL_UNLINK;
/// The first change is shown almost at once, a storm of them four times per second.
constexpr int pauseMilliseconds = 120;
constexpr int stormMilliseconds = 250;
} // namespace

FolderWatcher::FolderWatcher(QObject *parent)
    : QObject(parent), m_handle(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
    m_pause.setSingleShot(true);
    connect(&m_pause, &QTimer::timeout, this, [this] {
        const QSet<QByteArray> changed = std::exchange(m_changed, {});
        for (const QByteArray &folder : changed)
            emit this->changed(folder);
    });
    if (m_handle < 0)
        return;
    m_notifier = new QSocketNotifier(m_handle, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &FolderWatcher::read);
}

FolderWatcher::~FolderWatcher() {
    delete m_notifier;
    if (m_handle >= 0)
        close(m_handle);
}

void FolderWatcher::watch(const QSet<QByteArray> &folders) {
    if (m_handle < 0)
        return;
    QSet<QByteArray> missing = folders;
    for (auto it = m_folders.begin(); it != m_folders.end();) {
        if (missing.remove(it.value())) {
            ++it;
        } else {
            inotify_rm_watch(m_handle, it.key());
            it = m_folders.erase(it);
        }
    }
    for (const QByteArray &folder : std::as_const(missing)) {
        const int id = inotify_add_watch(m_handle, folder.constData(), interesting);
        if (id >= 0)
            m_folders.insert(id, folder);
    }
}

void FolderWatcher::read() {
    alignas(inotify_event) std::array<char, 16 * 1024> buffer;
    ssize_t length = 0;
    while ((length = ::read(m_handle, buffer.data(), buffer.size())) > 0) {
        for (ssize_t at = 0; at < length;) {
            const auto *event = reinterpret_cast<const inotify_event *>(buffer.data() + at);
            at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
            if (event->mask & IN_Q_OVERFLOW) {
                for (const QByteArray &folder : std::as_const(m_folders))
                    m_changed.insert(folder);
                continue;
            }
            const auto folder = m_folders.constFind(event->wd);
            if (folder != m_folders.cend())
                m_changed.insert(*folder);
            if (event->mask & IN_IGNORED)
                m_folders.remove(event->wd);
        }
    }
    if (!m_changed.isEmpty() && !m_pause.isActive())
        m_pause.start(m_changed.size() > 1 ? stormMilliseconds : pauseMilliseconds);
}
