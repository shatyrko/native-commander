#include "thumbnails.h"

#include "archives.h"
#include "folder_digest.h"
#include "format.h"
#include "stopwatch.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFuture>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPromise>
#include <QSaveFile>

#ifdef NC_PDF
#include <QPdfDocument>
#endif

#include <algorithm>
#include <cerrno>
#include <memory>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

/// Bytes of pictures in the memory, if the screen does not show more than that.
constexpr qsizetype usualRoom = qsizetype(128) * 1024 * 1024;
/// The side of the pictures on the disk.
constexpr int keptSide = 512;
/// Making them again is not worth it below this.
constexpr double slow = 40;
/// A photograph has less. What is larger waits until somebody looks at it.
constexpr quint64 mostFar = quint64(12) * 1024 * 1024;
/// Bytes of a picture in an archive, which has to be unpacked before it can be read.
constexpr quint64 mostUnpacked = quint64(64) * 1024 * 1024;
constexpr qint64 mostOnDisk = qint64(200) * 1024 * 1024;

QString endingOf(const QString &name) {
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot <= 0 ? QString() : name.sliced(dot + 1).toLower();
}

QByteArray keyOf(const Thumbnails::Wish &wish) {
    return wish.path + '\0' + QByteArray::number(wish.modified) + ' ' +
           QByteArray::number(wish.size);
}

QImage readPicture(const QByteArray &path, int side) {
    QFile file(readable(path));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    const bool drawn = reader.format().startsWith("svg");
    // Twice as much as needed: the reader takes the nearest pixel, the rest is made smooth below.
    const QSize wanted = size.scaled(QSize(side, side) * (drawn ? 1 : 2), Qt::KeepAspectRatio);
    if (size.isValid() && (drawn || size.width() > wanted.width()))
        reader.setScaledSize(wanted.expandedTo(QSize(1, 1)));
    return reader.read();
}

#ifdef NC_PDF
QImage readFirstPage(const QByteArray &path, int side) {
    QPdfDocument document;
    if (document.load(readable(path)) != QPdfDocument::Error::None || document.pageCount() == 0)
        return {};
    const QSizeF size = document.pagePointSize(0);
    if (size.isEmpty())
        return {};
    const QImage page =
        document.render(0, size.scaled(QSizeF(side, side), Qt::KeepAspectRatio).toSize());
    // Pages are transparent where nothing is printed.
    QImage paper(page.size(), QImage::Format_ARGB32_Premultiplied);
    paper.fill(Qt::white);
    QPainter(&paper).drawImage(0, 0, page);
    return paper;
}
#endif

QImage readFile(const QByteArray &path, int side) {
#ifdef NC_PDF
    if (endingOf(readable(path)) == "pdf"_L1)
        return readFirstPage(path, side);
#endif
    return readPicture(path, side);
}

QImage read(const QByteArray &path, int side) {
    if (::access(path.constData(), F_OK) == 0 || errno != ENOTDIR)
        return readFile(path, side);
    const QByteArray copy = Archives::takeOutForMyself(path, mostUnpacked).file;
    if (copy.isEmpty())
        return {};
    const QImage picture = readFile(copy, side);
    QFile::remove(readable(copy));
    return picture;
}

/// The same picture inside of the square, with corners that are a little round.
QImage fitted(QImage picture, int side) {
    if (picture.isNull())
        return picture;
    if (picture.width() > side || picture.height() > side)
        picture = picture.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const double radius = side < 80 ? side / 10.0 : 6;
    if (picture.width() < 3 * radius || picture.height() < 3 * radius)
        return picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage round(picture.size(), QImage::Format_ARGB32_Premultiplied);
    round.fill(Qt::transparent);
    QPainter painter(&round);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    picture.setDevicePixelRatio(1);
    painter.setBrush(picture);
    painter.drawRoundedRect(round.rect(), radius, radius);
    return round;
}

/// A name that says nothing about the file.
QString placeOf(const QString &folder, const QByteArray &key) {
    const QByteArray hash = QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex();
    return folder + u'/' + QLatin1StringView(hash.first(2)) + u'/' +
           QLatin1StringView(hash.sliced(2, 38));
}

void keep(const QString &place, const QImage &picture) {
    QDir().mkpath(QFileInfo(place).path());
    QSaveFile file(place);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (picture.save(&file, picture.hasAlphaChannel() ? "png" : "jpg", 88))
        file.commit();
}

QImage make(const Thumbnails::Wish &wish, int side, const QString &folder) {
    const QString place =
        folder.isEmpty() || side > keptSide ? QString() : placeOf(folder, keyOf(wish));
    if (!place.isEmpty() && QFile::exists(place)) {
        QImageReader reader(place);
        reader.setDecideFormatFromContent(true);
        if (const QImage kept = reader.read(); !kept.isNull())
            return fitted(kept, side);
    }
    // Over a network nothing large is fetched only for a small picture, and nothing twice.
    const bool far = isFarAway(wish.path);
    if (far && wish.size > mostFar)
        return {};
    const Stopwatch stopwatch;
    QImage picture = read(wish.path, far ? qMax(side, keptSide) : side);
    if (!place.isEmpty() && !picture.isNull() && (far || stopwatch.milliseconds() > slow)) {
        // It was slow, so the bigger one is made at once: it will do for all sizes.
        if (!far)
            picture = read(wish.path, keptSide);
        if (picture.width() > keptSide || picture.height() > keptSide)
            picture =
                picture.scaled(keptSide, keptSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        keep(place, picture);
    }
    return fitted(picture, side);
}

/// The oldest ones go when there are too many.
void tidy(const QString &folder) {
    struct Old {
        QString path;
        qint64 size;
        QDateTime made;
    };
    QList<Old> all;
    qint64 sum = 0;
    QDirIterator files(folder, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QFileInfo info = files.nextFileInfo();
        all.append({info.filePath(), info.size(), info.lastModified()});
        sum += info.size();
    }
    if (sum <= mostOnDisk)
        return;
    std::sort(all.begin(), all.end(),
              [](const Old &one, const Old &other) { return one.made < other.made; });
    for (const Old &old : std::as_const(all)) {
        if (sum <= mostOnDisk * 3 / 4)
            break;
        if (QFile::remove(old.path))
            sum -= old.size;
    }
}

} // namespace

Thumbnails &Thumbnails::the() {
    // It must be gone before the program is: threads would still be reading.
    static Thumbnails *one = [] {
        auto *made = new Thumbnails;
        made->setParent(QCoreApplication::instance());
        return made;
    }();
    return *one;
}

Thumbnails::Thumbnails() {
    m_kept.setMaxCost(usualRoom);
    m_pool.setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 2, 6));
    m_pool.setThreadPriority(QThread::LowPriority);
}

Thumbnails::~Thumbnails() {
    m_queues.clear();
    m_pool.clear();
    m_pool.waitForDone();
}

bool Thumbnails::isPossible(const QString &name) {
    static const QSet<QString> endings = [] {
        QSet<QString> all;
        for (const QByteArray &format : QImageReader::supportedImageFormats())
            all.insert(QString::fromLatin1(format));
#ifdef NC_PDF
        all.insert(u"pdf"_s);
#else
        all.remove(u"pdf"_s);
#endif
        return all;
    }();
    const QString ending = endingOf(name);
    return !ending.isEmpty() && endings.contains(ending);
}

QImage Thumbnails::find(const Wish &wish) const {
    const Kept *kept = m_kept.object(keyOf(wish));
    return kept ? kept->picture : QImage();
}

bool Thumbnails::isDone(const Wish &wish, int side) const {
    const QByteArray key = keyOf(wish);
    const Kept *kept = m_kept.object(key);
    return (kept && kept->side == side) || m_impossible.contains(key);
}

void Thumbnails::want(QObject *who, const QList<Wish> &wishes, int side) {
    QList<Wish> missing;
    for (const Wish &wish : wishes)
        if (!isDone(wish, side))
            missing.append(wish);
    if (!m_queues.contains(who)) {
        if (missing.isEmpty())
            return;
        connect(who, &QObject::destroyed, this, [this](QObject *gone) { m_queues.remove(gone); });
    }
    // Everything on the screen has to fit, or the pictures would push each other out for ever.
    const qsizetype shown = wishes.size() * side * side * 4;
    m_kept.setMaxCost(qMax(usualRoom, shown * 2));
    m_queues.insert(who, {missing, side});
    goOn();
}

void Thumbnails::goOn() {
    for (auto queue = m_queues.begin(); queue != m_queues.end(); ++queue) {
        while (!queue->wishes.isEmpty() && m_running.size() < m_pool.maxThreadCount()) {
            const Wish wish = queue->wishes.takeFirst();
            const int side = queue->side;
            const QByteArray key = keyOf(wish);
            if (m_running.contains(key) || isDone(wish, side))
                continue;
            m_running.insert(key);
            auto promise = std::make_shared<QPromise<QImage>>();
            promise->future().then(this, [this, wish, side, key](const QImage &picture) {
                m_running.remove(key);
                if (picture.isNull())
                    m_impossible.insert(key);
                else
                    m_kept.insert(key, new Kept{picture, side}, picture.sizeInBytes());
                emit ready(wish.path);
                goOn();
            });
            m_pool.start([promise, wish, side, folder = m_folder] {
                promise->start();
                promise->addResult(make(wish, side, folder));
                promise->finish();
            });
        }
    }
}

void Thumbnails::tryAgain() {
    m_impossible.clear();
}

void Thumbnails::setFolder(const QString &folder) {
    m_folder = folder;
    if (!folder.isEmpty())
        m_pool.start([folder] { tidy(folder); });
}
