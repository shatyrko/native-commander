#include "listing.h"

#include "stopwatch.h"

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

} // namespace

Listing::Opened Listing::open(const QByteArray &path) {
    const Stopwatch stopwatch;
    NcError error;
    NcListing *handle = nc_listing_open(bytes(path), static_cast<size_t>(path.size()), 0, &error);
    Opened opened;
    if (handle)
        opened.listing = std::shared_ptr<Listing>(new Listing(handle));
    else
        opened.error = QString::fromUtf8(error.message);
    opened.milliseconds = stopwatch.milliseconds();
    return opened;
}

bool Listing::sort(NcSortKey key, NcDirection direction) {
    return nc_listing_sort(m_handle.get(), key, direction);
}

bool Listing::filter(const QString &text) {
    const QByteArray utf8 = text.toUtf8();
    return nc_listing_filter(m_handle.get(), bytes(utf8), static_cast<size_t>(utf8.size()));
}

std::optional<NcRow> Listing::row(size_t row) const {
    NcRow out;
    if (!nc_listing_row(m_handle.get(), row, &out))
        return std::nullopt;
    return out;
}

std::optional<size_t> Listing::rowOfId(uint32_t id) const {
    size_t row = 0;
    if (!nc_listing_row_of_id(m_handle.get(), id, &row))
        return std::nullopt;
    return row;
}

QString displayName(const NcRow &row) {
    return QString::fromUtf8(reinterpret_cast<const char *>(row.display_name),
                             static_cast<qsizetype>(row.display_name_length));
}

bool isFolderLike(const NcRow &row) {
    return row.kind == NC_KIND_FOLDER || row.target == NC_TARGET_FOLDER;
}
