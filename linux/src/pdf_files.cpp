#include "pdf_files.h"

#include "format.h"

#include "native_commander_documents.h"

#include <QCoreApplication>
#include <QFile>
#include <QPainter>

#ifdef NC_PDF
#include <QBuffer>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#else
class QPdfDocument {};
#endif

#include <cerrno>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

/// Bytes of a file in an archive.
constexpr quint64 mostUnpacked = quint64(1) << 30;

QString problemText(const NcError &error) {
    const auto text = [](const char *what) { return QCoreApplication::translate("PdfFile", what); };
    switch (error.code) {
    case NC_ERROR_LOCKED:
        return text("It needs a password.");
    case NC_ERROR_WRONG_PASSWORD:
        return text("The password is wrong.");
    case NC_ERROR_DAMAGED:
        return text("The file is damaged, or it is no PDF.");
    case NC_ERROR_TOO_LARGE:
        return text("The file is larger than 1 GB.");
    case NC_ERROR_NOT_FOUND:
        return text("The file is not there any more.");
    case NC_ERROR_PERMISSION_DENIED:
        return text("You may not read this file.");
    default:
        return QString::fromUtf8(error.message);
    }
}

const uint8_t *bytesOf(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

} // namespace

// ---- PdfFile ----

PdfFile::Opened PdfFile::open(const QByteArray &path, const QString &password) {
    const std::shared_ptr<PdfFile> file(new PdfFile);
    file->m_path = path;
    file->m_password = password;
    if (::access(path.constData(), F_OK) != 0 && errno == ENOTDIR) {
        const Archives::Taken taken = Archives::takeOutForMyself(path, mostUnpacked);
        if (taken.file.isEmpty())
            return {{}, taken.code == NC_OK ? NC_ERROR_OTHER : taken.code, taken.problem};
        file->m_copy = taken.file;
    }
    const QByteArray place = file->place();
    const QByteArray secret = password.toUtf8();
    NcError error{};
    file->m_raw = nc_pdf_open(bytesOf(place), static_cast<size_t>(place.size()), bytesOf(secret),
                              static_cast<size_t>(secret.size()), &error);
    if (!file->m_raw)
        return {{}, static_cast<NcErrorCode>(error.code), problemText(error)};
    file->m_pages = static_cast<int>(nc_pdf_page_count(file->m_raw));
    file->m_isLocked = nc_pdf_is_locked(file->m_raw);
    return {file, NC_OK, {}};
}

std::shared_ptr<const PdfFile> PdfFile::light() const {
    const std::shared_ptr<PdfFile> file(new PdfFile);
    file->m_path = m_path;
    file->m_password = m_password;
    file->m_pages = m_pages;
    file->m_isLocked = m_isLocked;
    return file;
}

PdfFile::~PdfFile() {
    nc_pdf_free(m_raw);
    if (!m_copy.isEmpty())
        QFile::remove(readable(m_copy));
}

namespace {
/// Asks the flag of a job whether to go on. Without one it always goes on.
bool goesOn(void *context) {
    const auto *wanted = static_cast<const Archives::GoOn *>(context);
    return !*wanted || (*wanted)->load();
}

QByteArray taken(const NcBytes &made, const NcError &error, QString &problem) {
    const QByteArray bytes(reinterpret_cast<const char *>(made.data),
                           static_cast<qsizetype>(made.length));
    nc_bytes_free(made);
    if (error.code != NC_OK && error.code != NC_ERROR_STOPPED)
        problem = problemText(error);
    return bytes;
}
} // namespace

QByteArray makePdf(const PdfFiles &files, const QList<PdfPage> &pages, const Archives::GoOn &goOn,
                   QString &problem) {
    QList<const NcPdf *> sources;
    for (const auto &file : files)
        sources << file->raw();
    QList<NcTake> takes;
    takes.reserve(pages.size());
    for (const PdfPage &page : pages)
        takes.append({static_cast<uint32_t>(page.file), static_cast<uint32_t>(page.page),
                      static_cast<uint32_t>(page.turns & 3)});
    NcError error{};
    const NcBytes made = nc_pdf_assemble(sources.constData(), static_cast<size_t>(sources.size()),
                                         takes.constData(), static_cast<size_t>(takes.size()),
                                         goesOn, const_cast<Archives::GoOn *>(&goOn), &error);
    return taken(made, error, problem);
}

PdfShrunk shrinkPdf(const PdfFile &file, PdfFineness fineness, const Archives::GoOn &goOn,
                    QString &problem) {
    NcError error{};
    NcShrunk facts{};
    const NcBytes made = nc_pdf_shrink(file.raw(), static_cast<uint32_t>(fineness.dots),
                                       static_cast<uint32_t>(fineness.quality), &facts, goesOn,
                                       const_cast<Archives::GoOn *>(&goOn), &error);
    return {taken(made, error, problem), static_cast<int>(facts.pictures),
            static_cast<int>(facts.page), QRectF(facts.left, facts.top, facts.width, facts.height)};
}

#ifdef NC_PDF
namespace {
/// Pages are transparent where nothing is printed.
QImage onPaper(const QImage &page) {
    QImage paper(page.size(), QImage::Format_RGB32);
    paper.fill(Qt::white);
    QPainter(&paper).drawImage(0, 0, page);
    return paper;
}

/// The place of this size in a gray picture in which neighbours differ most.
QPoint liveliest(const QImage &picture, const QRect &inside, QSize size) {
    const int width = picture.width();
    // The sum of all differences above and to the left of each dot.
    QList<qint64> sums(static_cast<qsizetype>(width + 1) * (picture.height() + 1), 0);
    const auto at = [&](int x, int y) -> qint64 & {
        return sums[static_cast<qsizetype>(y) * (width + 1) + x];
    };
    for (int y = 0; y < picture.height(); ++y) {
        const uchar *line = picture.constScanLine(y);
        const uchar *next = picture.constScanLine(qMin(y + 1, picture.height() - 1));
        for (int x = 0; x < width; ++x) {
            const int right = line[qMin(x + 1, width - 1)];
            const int here = qAbs(line[x] - right) + qAbs(line[x] - next[x]);
            at(x + 1, y + 1) = at(x, y + 1) + at(x + 1, y) - at(x, y) + here;
        }
    }
    QPoint best = inside.topLeft();
    qint64 most = -1;
    const int step = qMax(1, qMin(size.width(), size.height()) / 6);
    for (int y = inside.top(); y <= qMax(inside.top(), inside.bottom() - size.height()); y += step)
        for (int x = inside.left(); x <= qMax(inside.left(), inside.right() - size.width());
             x += step) {
            const int right = qMin(x + size.width(), width);
            const int bottom = qMin(y + size.height(), picture.height());
            const qint64 sum = at(right, bottom) - at(x, bottom) - at(right, y) + at(x, y);
            if (sum > most) {
                most = sum;
                best = {x, y};
            }
        }
    return best;
}
} // namespace
#endif

std::pair<QImage, QImage> beforeAndAfter(const PdfFile &file, const PdfShrunk &made, QSize pixels,
                                         qreal perInch) {
#ifdef NC_PDF
    QPdfDocument before;
    before.setPassword(file.password());
    before.load(readable(file.place()));
    const QSizeF paper = before.pagePointSize(made.page);
    const QSize whole = (paper * (perInch / 72)).toSize();
    if (before.status() != QPdfDocument::Status::Ready || whole.isEmpty())
        return {};
    // Looking for the place in a small picture is quick.
    constexpr int side = 600;
    const QSize small = whole.boundedTo(whole.scaled(side, side, Qt::KeepAspectRatio));
    const qreal scale = static_cast<qreal>(whole.width()) / small.width();
    const QRectF part(made.where.left() * small.width(), made.where.top() * small.height(),
                      made.where.width() * small.width(), made.where.height() * small.height());
    const QImage gray =
        onPaper(before.render(made.page, small)).convertToFormat(QImage::Format_Grayscale8);
    const QPointF place =
        QPointF(liveliest(gray, part.toAlignedRect() & gray.rect(), pixels / scale)) * scale;
    const QPoint corner(qBound(0, qRound(place.x()), qMax(0, whole.width() - pixels.width())),
                        qBound(0, qRound(place.y()), qMax(0, whole.height() - pixels.height())));
    QPdfDocumentRenderOptions options;
    options.setScaledSize(whole);
    options.setScaledClipRect({corner, pixels});

    QBuffer buffer;
    buffer.setData(made.bytes);
    buffer.open(QIODevice::ReadOnly);
    QPdfDocument after;
    after.load(&buffer);
    if (after.status() != QPdfDocument::Status::Ready)
        return {};
    return {onPaper(before.render(made.page, pixels, options)),
            onPaper(after.render(made.page, pixels, options))};
#else
    Q_UNUSED(file)
    Q_UNUSED(made)
    Q_UNUSED(pixels)
    Q_UNUSED(perInch)
    return {};
#endif
}

// ---- Pages as a text ----

std::optional<QList<int>> pagesOfText(const QString &text, int count) {
    QList<int> pages;
    QList<bool> isThere(count, false);
    QString plain = text;
    // People also write a long dash.
    plain.replace(u'–', u'-').replace(u';', u',');
    for (const QString &part : plain.split(u',', Qt::SkipEmptyParts)) {
        const QString words = part.simplified();
        if (words.isEmpty())
            continue;
        // "1 3 5" as well as "1 - 3".
        const QString tight = QString(words).replace(u" - "_s, u"-"_s);
        for (const QString &word : tight.split(u' ')) {
            const qsizetype dash = word.indexOf(u'-');
            bool isFine = true;
            const auto number = [&isFine](const QString &digits, int otherwise) {
                if (digits.isEmpty())
                    return otherwise;
                bool isNumber = false;
                const int value = digits.toInt(&isNumber);
                isFine = isFine && isNumber;
                return value;
            };
            if (word == "-"_L1)
                return {};
            const int from = number(dash < 0 ? word : word.first(dash), 1);
            const int to = dash < 0 ? from : number(word.sliced(dash + 1), count);
            if (!isFine || from < 1 || to < 1 || from > count || to > count)
                return {};
            const int step = from <= to ? 1 : -1;
            for (int page = from; page != to + step; page += step) {
                if (!isThere.at(page - 1))
                    pages << page - 1;
                isThere[page - 1] = true;
            }
        }
    }
    return pages;
}

QString textOfPages(const QList<int> &pages) {
    QStringList parts;
    for (qsizetype i = 0; i < pages.size();) {
        qsizetype end = i + 1;
        const int step = end < pages.size() && pages.at(end) == pages.at(i) - 1 ? -1 : 1;
        while (end < pages.size() && pages.at(end) == pages.at(end - 1) + step)
            ++end;
        const int from = pages.at(i) + 1;
        const int to = pages.at(end - 1) + 1;
        if (end - i > 2 || (end - i == 2 && step > 0))
            parts << u"%1-%2"_s.arg(from).arg(to);
        else
            for (qsizetype at = i; at < end; ++at)
                parts << QString::number(pages.at(at) + 1);
        i = end;
    }
    return parts.join(u", "_s);
}

// ---- PagePainter ----

PagePainter::PagePainter(PdfFiles files, QObject *parent)
    : QObject(parent), m_files(std::move(files)), m_there(new QObject) {
    m_there->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_there, &QObject::deleteLater);
    m_thread.setObjectName("pdf pages");
    m_thread.start(QThread::LowPriority);
}

PagePainter::~PagePainter() {
    m_goOn = false;
    // They belong to that thread.
    QMetaObject::invokeMethod(m_there, [this] { m_open.clear(); }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

void PagePainter::setWishes(QList<Wish> wishes) {
#ifdef NC_PDF
    {
        const std::scoped_lock lock(m_lock);
        m_wishes = std::move(wishes);
        if (m_wishes.isEmpty())
            return;
    }
    QMetaObject::invokeMethod(m_there, [this] { paintNext(); }, Qt::QueuedConnection);
#else
    Q_UNUSED(wishes)
#endif
}

void PagePainter::paintNext() {
#ifdef NC_PDF
    while (m_goOn) {
        Wish wish;
        {
            const std::scoped_lock lock(m_lock);
            if (m_wishes.isEmpty())
                return;
            wish = m_wishes.takeFirst();
        }
        std::shared_ptr<QPdfDocument> &document = m_open[wish.file];
        if (!document) {
            document = std::make_shared<QPdfDocument>();
            const PdfFile &file = *m_files.at(wish.file);
            document->setPassword(file.password());
            document->load(readable(file.place()));
        }
        QImage paper;
        const QSizeF size = document->pagePointSize(wish.page);
        if (document->status() == QPdfDocument::Status::Ready && !size.isEmpty()) {
            const QSize pixels = size.scaled(QSizeF(wish.side, wish.side), Qt::KeepAspectRatio)
                                     .toSize()
                                     .expandedTo(QSize(1, 1));
            paper = onPaper(document->render(wish.page, pixels));
        }
        emit painted(wish, paper);
    }
#endif
}
