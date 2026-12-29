#include "folder_digest.h"

#include "listing.h"

#include <native_commander.h>

#include <QFuture>
#include <QPromise>
#include <QThreadPool>

#include <sys/vfs.h>

namespace {

/// How often the window asks how far the counting is.
constexpr int lookEvery = 60;
constexpr size_t mostParts = 40;

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

/// Whether the files come over a network, or from a program that may do anything to get them.
bool isFarAway(const QByteArray &folder) {
    struct statfs info{};
    if (::statfs(folder.constData(), &info) != 0)
        return false;
    switch (static_cast<quint32>(info.f_type)) {
    case 0x6969:     // NFS
    case 0x517B:     // SMB
    case 0xFF534D42: // CIFS
    case 0xFE534D42: // SMB 2 and 3
    case 0x65735546: // FUSE
    case 0x01021997: // 9P
    case 0x00C36400: // Ceph
    case 0x5346414F: // AFS
        return true;
    default:
        return false;
    }
}

FolderFacts::Sum sumFrom(const NcSum &sum) {
    return {sum.files, sum.bytes};
}

QList<FolderFacts::Entry> entriesFrom(const NcDigestEntry *first, size_t count) {
    QList<FolderFacts::Entry> entries;
    entries.reserve(static_cast<qsizetype>(count));
    for (size_t i = 0; i < count; ++i) {
        const NcDigestEntry &entry = first[i];
        entries.append({QByteArray(reinterpret_cast<const char *>(entry.below),
                                   static_cast<qsizetype>(entry.below_length)),
                        sumFrom(entry.sum), entry.modified, entry.is_folder});
    }
    return entries;
}

} // namespace

FolderDigest::FolderDigest(const QByteArray &folder, Reach reach, QObject *parent)
    : QObject(parent), m_folder(folder) {
    begin(reach, [folder] {
        NcError error;
        return nc_digest_start(bytes(folder), length(folder), &error);
    });
}

FolderDigest::FolderDigest(const QByteArray &folder, Reach reach, const Inside &inside,
                           QObject *parent)
    : QObject(parent), m_folder(folder) {
    begin(reach, [folder, inside] {
        QList<NcText> texts;
        texts.reserve(inside.folders.size());
        for (const QByteArray &path : inside.folders)
            texts.append({bytes(path), length(path)});
        NcError error;
        return nc_digest_start_of(bytes(folder), length(folder), texts.constData(),
                                  static_cast<size_t>(texts.size()), inside.otherDisks, &error);
    });
}

/// The first look at a folder may take long, for example at one on a sleeping disk, so even that
/// happens in the background.
void FolderDigest::begin(Reach reach, const std::function<NcDigest *()> &start) {
    m_facts.isRunning = true;
    m_timer.setInterval(lookEvery);
    connect(&m_timer, &QTimer::timeout, this, &FolderDigest::look);
    struct Begun {
        Handle handle;
        bool leftOut = false;
    };
    auto promise = std::make_shared<QPromise<Begun>>();
    promise->future().then(this, [this](const Begun &begun) {
        m_handle = begun.handle;
        m_leftOut = begun.leftOut;
        look();
        if (!m_done)
            m_timer.start();
    });
    QThreadPool::globalInstance()->start([promise, folder = m_folder, reach, start] {
        promise->start();
        Begun begun;
        begun.leftOut = reach == Reach::NotFar && isFarAway(folder);
        if (!begun.leftOut)
            begun.handle = Handle(start(), nc_digest_free);
        promise->addResult(begun);
        promise->finish();
    });
}

bool FolderDigest::takeInto(Listing &listing) const {
    return m_handle && listing.takeSizes(m_handle.get());
}

FolderDigest::~FolderDigest() = default;

void FolderDigest::look() {
    const std::unique_ptr<NcDigestView, decltype(&nc_digest_view_free)> view(
        nc_digest_view(m_handle.get(), mostParts), nc_digest_view_free);
    m_facts.isRunning = view && view->running;
    if (view) {
        m_facts.isKnown = true;
        m_facts.total = sumFrom(view->total);
        m_facts.onDisk = view->on_disk;
        m_facts.folders = view->folders;
        m_facts.unreadable = view->unreadable;
        m_facts.otherDisks = view->other_disks;
        for (size_t i = 0; i < m_facts.classes.size(); ++i)
            m_facts.classes.at(i) = sumFrom(view->classes[i]);
        m_facts.parts = entriesFrom(view->parts, view->part_count);
        m_facts.largest = entriesFrom(view->largest, view->largest_count);
        m_facts.latest = entriesFrom(view->latest, view->latest_count);
    }
    if (!m_facts.isRunning) {
        m_done = true;
        m_timer.stop();
    }
    emit progressed();
}
