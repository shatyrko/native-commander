#pragma once

#include "archives.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QThread>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

struct NcPdf;
class QPdfDocument;

/// A PDF file whose pages can be taken. It does not change, so many threads may use it at once.
class PdfFile {
public:
    struct Opened {
        std::shared_ptr<const PdfFile> file;
        NcErrorCode code = NC_OK;
        QString problem; ///< For people.
    };
    /// Reads all of it, also out of an archive. Takes long; call it on a background thread.
    static Opened open(const QByteArray &path, const QString &password = {});
    ~PdfFile();
    PdfFile(const PdfFile &) = delete;
    PdfFile &operator=(const PdfFile &) = delete;

    const QByteArray &path() const { return m_path; }
    /// Where its contents are; somewhere else if it is in an archive.
    const QByteArray &place() const { return m_copy.isEmpty() ? m_path : m_copy; }
    const QString &password() const { return m_password; }
    int pageCount() const { return m_pages; }
    /// It has a password, or does not want to be printed or changed.
    bool isLocked() const { return m_isLocked; }
    /// Nothing if it is a light one.
    const NcPdf *raw() const { return m_raw; }
    /// The same without its contents, which can be large. Whoever needs them opens it again.
    std::shared_ptr<const PdfFile> light() const;

private:
    PdfFile() = default;

    NcPdf *m_raw = nullptr;
    QByteArray m_path;
    QByteArray m_copy;
    QString m_password;
    int m_pages = 0;
    bool m_isLocked = false;
};
using PdfFiles = QList<std::shared_ptr<const PdfFile>>;

/// One page of a new file. The first file and the first page are 0.
struct PdfPage {
    int file = 0;
    int page = 0;
    int turns = 0; ///< Quarters to the right.
    bool operator==(const PdfPage &) const = default;
};

/// The contents of a new PDF file, or nothing with a `problem`, which is empty if somebody has
/// stopped it. Takes long.
QByteArray makePdf(const PdfFiles &files, const QList<PdfPage> &pages, const Archives::GoOn &goOn,
                   QString &problem);

/// How fine the pictures of a smaller file are.
struct PdfFineness {
    int dots = 150;   ///< For each inch of paper.
    int quality = 70; ///< Of photographs, from 1 to 100.
};
/// A smaller file, and where its largest new picture is.
struct PdfShrunk {
    QByteArray bytes; ///< Nothing if there was a problem, or if somebody has stopped it.
    int pictures = 0; ///< So many have changed.
    int page = 0;
    QRectF where; ///< Of that picture, as a part of the page.
};
/// The same pages in fewer bytes. Letters, lines and links stay as they are. Takes long.
PdfShrunk shrinkPdf(const PdfFile &file, PdfFineness fineness, const Archives::GoOn &goOn,
                    QString &problem);
/// The same piece of that picture from the old and from the new file, where most is to be seen, in
/// this size in pixels. Without Qt PDF there are none.
std::pair<QImage, QImage> beforeAndAfter(const PdfFile &file, const PdfShrunk &made, QSize pixels,
                                         qreal perInch);

/// The pages that somebody means by "1-3, 7, 10-", counted from 0, each of them once and in this
/// order. "5-2" goes backwards. Nothing if it cannot be understood or there are no such pages.
std::optional<QList<int>> pagesOfText(const QString &text, int count);
/// The same the other way round.
QString textOfPages(const QList<int> &pages);

/// Draws pages in the background, one after the other. Without Qt PDF there are no pictures.
class PagePainter : public QObject {
    Q_OBJECT

public:
    struct Wish {
        int file = 0;
        int page = 0;
        int side = 0; ///< The longer one, in pixels of the screen.
        bool operator==(const Wish &) const = default;
    };

    explicit PagePainter(PdfFiles files, QObject *parent = nullptr);
    ~PagePainter() override;
    /// The first one comes first. Everything that was wished before is forgotten.
    void setWishes(QList<Wish> wishes);

signals:
    /// Without a picture if the page cannot be drawn.
    void painted(const PagePainter::Wish &wish, const QImage &picture);

private:
    void paintNext();

    PdfFiles m_files;
    std::mutex m_lock;
    QList<Wish> m_wishes;
    std::atomic<bool> m_goOn = true;
    QThread m_thread;
    /// Lives on that thread.
    QObject *m_there;
    QHash<int, std::shared_ptr<QPdfDocument>> m_open;
};
