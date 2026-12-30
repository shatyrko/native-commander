#include "archives.h"

#include "format.h"
#include "store.h"

#include <QDir>
#include <QFuture>
#include <QMutex>
#include <QPromise>
#include <QSet>
#include <QThreadPool>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

QByteArray taken(NcBytes from) {
    const QByteArray copy(reinterpret_cast<const char *>(from.data),
                          static_cast<qsizetype>(from.length));
    nc_bytes_free(from);
    return copy;
}

QByteArray allCopies() {
    return QFile::encodeName(Store::folder() + "/taken-out"_L1);
}

/// The folder for the copies of this program. As long as it runs, it holds a lock on the folder, so
/// that another one does not take it for an old one.
class Copies {
public:
    QByteArray folder() {
        const QMutexLocker locker(&m_mutex);
        const QByteArray all = allCopies();
        if (all == m_all)
            return m_folder;
        release();
        m_all = all;
        m_folder = joined(all, QByteArray::number(::getpid()));
        QDir().mkpath(readable(all));
        ::chmod(all.constData(), 0700);
        ::mkdir(m_folder.constData(), 0700);
        m_handle = ::open(m_folder.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (m_handle >= 0)
            ::flock(m_handle, LOCK_SH | LOCK_NB);
        return m_folder;
    }

    void remove() {
        const QMutexLocker locker(&m_mutex);
        if (!m_folder.isEmpty() && !m_kept)
            QDir(readable(m_folder)).removeRecursively();
        release();
    }

    void keep() {
        const QMutexLocker locker(&m_mutex);
        m_kept = true;
    }

private:
    void release() {
        if (m_handle >= 0)
            ::close(m_handle);
        m_handle = -1;
        m_all.clear();
        m_folder.clear();
    }

    QMutex m_mutex;
    QByteArray m_all;
    QByteArray m_folder;
    int m_handle = -1;
    bool m_kept = false;
};

Copies &copies() {
    static Copies one;
    return one;
}

bool goesOn(void *context) {
    return static_cast<const std::atomic<bool> *>(context)->load(std::memory_order_relaxed);
}

std::vector<NcText> textsOf(const QList<QByteArray> &paths) {
    std::vector<NcText> texts;
    for (const QByteArray &path : paths)
        texts.push_back({bytes(path), length(path)});
    return texts;
}

Archives::Taken takeInto(const QByteArray &path, const QByteArray &folder, quint64 largest,
                         const Archives::GoOn &goOn) {
    NcError error;
    const NcBytes file =
        nc_archive_take_out(bytes(path), length(path), bytes(folder), length(folder), largest,
                            goOn ? goesOn : nullptr, goOn.get(), &error);
    if (!file.data)
        return {{}, static_cast<NcErrorCode>(error.code), QString::fromUtf8(error.message)};
    return {taken(file), NC_OK, {}};
}

} // namespace

bool Archives::isName(const QByteArray &name) {
    return nc_archive_is_name(bytes(name), length(name));
}

bool Archives::mayBeArchive(const QString &name) {
    static const QSet<QString> endings{
        u"apk"_s,  u"appx"_s, u"cbz"_s, u"cbr"_s,  u"deb"_s,   u"docx"_s, u"epub"_s,
        u"exe"_s,  u"ipa"_s,  u"iso"_s, u"jar"_s,  u"key"_s,   u"kra"_s,  u"numbers"_s,
        u"odp"_s,  u"ods"_s,  u"odt"_s, u"ora"_s,  u"pages"_s, u"pptx"_s, u"rpm"_s,
        u"vsix"_s, u"war"_s,  u"whl"_s, u"xlsx"_s, u"xpi"_s};
    return endings.contains(name.sliced(name.lastIndexOf(u'.') + 1).toLower());
}

QByteArray Archives::of(const QByteArray &path) {
    return taken(nc_archive_of(bytes(path), length(path)));
}

bool Archives::contains(const QByteArray &archive, const QByteArray &path) {
    return !archive.isEmpty() && path.size() > archive.size() && path.startsWith(archive) &&
           path.at(archive.size()) == '/';
}

bool Archives::isInside(const QByteArray &path) {
    return contains(of(path), path);
}

QByteArray Archives::namedIn(const QByteArray &path) {
    for (qsizetype start = 0; start < path.size();) {
        const qsizetype slash = path.indexOf('/', start);
        const qsizetype end = slash < 0 ? path.size() : slash;
        if (isName(path.sliced(start, end - start)))
            return path.first(end);
        start = end + 1;
    }
    return {};
}

bool Archives::isQuick(const QByteArray &archive) {
    const QByteArray name = archive.toLower();
    return name.endsWith(".zip") || name.endsWith(".cbz");
}

std::optional<double> Archives::progress(const QByteArray &path) {
    uint64_t done = 0;
    uint64_t all = 0;
    if (!nc_archive_progress(bytes(path), length(path), &done, &all) || all == 0)
        return std::nullopt;
    return static_cast<double>(done) / static_cast<double>(all);
}

void Archives::stopReading(const QByteArray &path) {
    nc_archive_stop_listing(bytes(path), length(path));
}

void Archives::unlock(QObject *context, const QByteArray &path, const QString &password,
                      std::function<void(const QString &)> done) {
    auto promise = std::make_shared<QPromise<QString>>();
    promise->future().then(context, std::move(done));
    QThreadPool::globalInstance()->start([promise, path, key = password.toUtf8()] {
        promise->start();
        NcError error;
        const bool fits =
            nc_archive_unlock(bytes(path), length(path), bytes(key), length(key), &error);
        promise->addResult(fits ? QString() : QString::fromUtf8(error.message));
        promise->finish();
    });
}

Archives::Taken Archives::takeOut(const QByteArray &path, quint64 largest, const GoOn &goOn) {
    return takeInto(path, copies().folder(), largest, goOn);
}

Archives::Taken Archives::takeOutForMyself(const QByteArray &path, quint64 largest,
                                           const GoOn &goOn) {
    // Apart from the others, so that nobody else is looking at it when it is deleted.
    return takeInto(path, joined(copies().folder(), "own"), largest, goOn);
}

QList<QByteArray> Archives::placesOutside(const QList<QByteArray> &paths) {
    const std::vector<NcText> texts = textsOf(paths);
    const QByteArray folder = joined(copies().folder(), "given");
    return taken(
               nc_archive_places_outside(texts.data(), texts.size(), bytes(folder), length(folder)))
        .split('\0');
}

Archives::Taken Archives::giveOut(const QList<QByteArray> &paths, quint64 largest,
                                  const GoOn &goOn) {
    const std::vector<NcText> texts = textsOf(paths);
    const QByteArray folder = joined(copies().folder(), "given");
    NcError error;
    nc_archive_give_out(texts.data(), texts.size(), bytes(folder), length(folder), largest, goesOn,
                        goOn.get(), &error);
    return {{}, static_cast<NcErrorCode>(error.code), QString::fromUtf8(error.message)};
}

void Archives::removeOldCopies() {
    const QDir all(readable(allCopies()));
    for (const QString &name : all.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString folder = all.filePath(name);
        const int handle =
            ::open(QFile::encodeName(folder).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (handle < 0)
            continue;
        const bool unused = ::flock(handle, LOCK_EX | LOCK_NB) == 0;
        if (unused)
            QDir(folder).removeRecursively();
        ::close(handle);
    }
}

void Archives::removeCopies() {
    copies().remove();
}

void Archives::keepCopies() {
    copies().keep();
}
