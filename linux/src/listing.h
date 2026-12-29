#pragma once

#include <native_commander.h>

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>
#include <optional>

/// What a pane shows, kept by the core and freed with this object: a folder, the folders opened in
/// it and the marks. See native_commander.h for the rules about threads: it may move from one
/// thread to another, but only one thread may change it.
class Listing {
public:
    struct Opened {
        std::shared_ptr<Listing> listing; ///< Null if the folder could not be read.
        QString error;
        NcErrorCode code = NC_OK;
        double milliseconds = 0;
    };

    /// Where a search has found an entry.
    struct Hit {
        QString place; ///< Its folder, seen from the one that was searched.
        QString line;  ///< The first line that fits; empty if nobody looked for contents.
        quint64 lineNumber = 0;
        quint64 lineCount = 0;
    };

    /// May take long; call it on a background thread.
    static Opened open(const QByteArray &path);
    /// Takes over a listing of the core; null stays null.
    /// `folder` is what the paths in it begin with. Asks the disk whether that is in an archive.
    static std::shared_ptr<Listing> adopt(NcListing *handle, const QByteArray &folder);

    bool sort(NcSortKey key, NcDirection direction);
    bool filter(const QString &text);
    void showHidden(bool shown);

    size_t count() const { return nc_listing_count(m_handle.get()); }
    size_t total() const { return nc_listing_total(m_handle.get()); }
    size_t totalFolders() const { return nc_listing_total_folders(m_handle.get()); }
    bool isComplete() const { return nc_listing_is_complete(m_handle.get()); }
    /// The archive in which the folder is, or which is shown as a folder; empty for all others.
    /// Nothing can be changed in there.
    const QByteArray &archive() const { return m_archive; }
    /// Whether an entry lies in an archive. A search can find such entries in any folder.
    bool isPacked(uint32_t id) const { return nc_listing_is_packed(m_handle.get(), id); }
    /// Whether the contents of an entry can be read without unpacking much that is before it.
    bool isQuick(uint32_t id) const;

    /// The texts in the row belong to this listing.
    std::optional<NcRow> row(size_t row) const;
    std::optional<NcRow> entry(uint32_t id) const;
    std::optional<size_t> rowOfId(uint32_t id) const;
    Hit hit(uint32_t id) const;
    std::optional<uint32_t> parent(uint32_t id) const;
    /// The path of an entry inside of the folder, and the entry for such a path.
    QByteArray path(uint32_t id) const;
    std::optional<uint32_t> find(const QByteArray &path) const;
    std::optional<size_t> findStart(const QString &text, size_t fromRow) const;

    /// These two and takeOver use up the other listing: nobody else may hold it.
    bool openFolder(uint32_t id, Listing &contents);
    bool refreshFolder(uint32_t id, Listing &contents);
    void takeOver(Listing &old);
    bool closeFolder(uint32_t id);
    QList<uint32_t> openedFolders() const;

    void mark(uint32_t id, bool marked);
    void markRows(size_t first, size_t last, bool marked);
    bool markAll(NcMarkAll how);
    size_t markPattern(const QString &pattern, bool withFolders, bool marked);
    size_t markSameExtension(uint32_t id, bool marked);
    static size_t markDifferences(Listing &one, Listing &other);
    NcMarks marks() const { return nc_listing_marks(m_handle.get()); }
    QList<uint32_t> chosen() const;

    /// How large folders are, as far as it was counted. The rows stay where they are.
    bool takeSizes(const NcDigest *digest);

private:
    struct Free {
        void operator()(NcListing *handle) const { nc_listing_free(handle); }
    };

    explicit Listing(NcListing *handle) : m_handle(handle) {}

    std::unique_ptr<NcListing, Free> m_handle;
    QByteArray m_archive;
};

QString displayName(const NcRow &row);
QByteArray exactName(const NcRow &row);
bool isFolderLike(const NcRow &row);
