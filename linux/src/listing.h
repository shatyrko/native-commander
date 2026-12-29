#pragma once

#include <native_commander.h>

#include <QByteArray>
#include <QString>

#include <memory>
#include <optional>

/// One folder of the core, freed with this object. See native_commander.h for the rules about
/// threads: it may move from one thread to another, but only one thread may change it.
class Listing {
public:
    struct Opened {
        std::shared_ptr<Listing> listing; ///< Null if the folder could not be read.
        QString error;
        double milliseconds = 0;
    };

    /// May take long; call it on a background thread.
    static Opened open(const QByteArray &path);

    bool sort(NcSortKey key, NcDirection direction);
    bool filter(const QString &text);

    size_t count() const { return nc_listing_count(m_handle.get()); }
    size_t total() const { return nc_listing_total(m_handle.get()); }
    size_t totalFolders() const { return nc_listing_total_folders(m_handle.get()); }
    bool isComplete() const { return nc_listing_is_complete(m_handle.get()); }

    /// The texts in the row belong to this listing.
    std::optional<NcRow> row(size_t row) const;
    std::optional<size_t> rowOfId(uint32_t id) const;

private:
    struct Free {
        void operator()(NcListing *handle) const { nc_listing_free(handle); }
    };

    explicit Listing(NcListing *handle) : m_handle(handle) {}

    std::unique_ptr<NcListing, Free> m_handle;
};

QString displayName(const NcRow &row);
bool isFolderLike(const NcRow &row);
