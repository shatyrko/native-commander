#include "listing.h"

#include "archives.h"
#include "stopwatch.h"

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

QByteArray taken(NcBytes bytes) {
    const QByteArray copy(reinterpret_cast<const char *>(bytes.data),
                          static_cast<qsizetype>(bytes.length));
    nc_bytes_free(bytes);
    return copy;
}

} // namespace

Listing::Opened Listing::open(const QByteArray &path) {
    const Stopwatch stopwatch;
    NcError error;
    NcListing *handle = nc_listing_open(bytes(path), length(path), 0, &error);
    Opened opened;
    if (handle) {
        opened.listing = adopt(handle, path);
    } else {
        opened.error = QString::fromUtf8(error.message);
    }
    opened.code = static_cast<NcErrorCode>(error.code);
    opened.milliseconds = stopwatch.milliseconds();
    return opened;
}

std::shared_ptr<Listing> Listing::adopt(NcListing *handle, const QByteArray &folder) {
    if (!handle)
        return nullptr;
    const std::shared_ptr<Listing> listing(new Listing(handle));
    listing->m_archive = Archives::of(folder);
    return listing;
}

bool Listing::isQuick(uint32_t id) const {
    return !isPacked(id) ||
           Archives::isQuick(m_archive.isEmpty() ? Archives::namedIn(path(id)) : m_archive);
}

Listing::Hit Listing::hit(uint32_t id) const {
    NcFound found;
    if (!nc_listing_found(m_handle.get(), id, &found))
        return {};
    const auto text = [](const uint8_t *data, size_t size) {
        return QString::fromUtf8(reinterpret_cast<const char *>(data),
                                 static_cast<qsizetype>(size));
    };
    return {text(found.place, found.place_length), text(found.line, found.line_length),
            found.line_number, found.line_count};
}

bool Listing::sort(NcSortKey key, NcDirection direction) {
    return nc_listing_sort(m_handle.get(), key, direction);
}

bool Listing::filter(const QString &text) {
    const QByteArray utf8 = text.toUtf8();
    return nc_listing_filter(m_handle.get(), bytes(utf8), length(utf8));
}

void Listing::showHidden(bool shown) {
    nc_listing_show_hidden(m_handle.get(), shown);
}

std::optional<NcRow> Listing::row(size_t row) const {
    NcRow out;
    if (!nc_listing_row(m_handle.get(), row, &out))
        return std::nullopt;
    return out;
}

std::optional<NcRow> Listing::entry(uint32_t id) const {
    NcRow out;
    if (!nc_listing_entry(m_handle.get(), id, &out))
        return std::nullopt;
    return out;
}

std::optional<size_t> Listing::rowOfId(uint32_t id) const {
    size_t row = 0;
    if (!nc_listing_row_of_id(m_handle.get(), id, &row))
        return std::nullopt;
    return row;
}

std::optional<uint32_t> Listing::parent(uint32_t id) const {
    uint32_t parent = 0;
    if (!nc_listing_parent(m_handle.get(), id, &parent))
        return std::nullopt;
    return parent;
}

QByteArray Listing::path(uint32_t id) const {
    return taken(nc_listing_path(m_handle.get(), id));
}

std::optional<uint32_t> Listing::find(const QByteArray &path) const {
    uint32_t id = 0;
    if (path.isEmpty() || !nc_listing_find(m_handle.get(), bytes(path), length(path), &id))
        return std::nullopt;
    return id;
}

std::optional<size_t> Listing::findStart(const QString &text, size_t fromRow) const {
    const QByteArray utf8 = text.toUtf8();
    size_t row = 0;
    if (!nc_listing_find_start(m_handle.get(), bytes(utf8), length(utf8), fromRow, &row))
        return std::nullopt;
    return row;
}

bool Listing::openFolder(uint32_t id, Listing &contents) {
    return nc_listing_open_folder(m_handle.get(), id, contents.m_handle.release());
}

bool Listing::refreshFolder(uint32_t id, Listing &contents) {
    return nc_listing_refresh_folder(m_handle.get(), id, contents.m_handle.release());
}

void Listing::takeOver(Listing &old) {
    nc_listing_take_over(m_handle.get(), old.m_handle.release());
}

bool Listing::closeFolder(uint32_t id) {
    return nc_listing_close_folder(m_handle.get(), id);
}

QList<uint32_t> Listing::openedFolders() const {
    QList<uint32_t> ids(
        static_cast<qsizetype>(nc_listing_opened_folders(m_handle.get(), nullptr, 0)));
    nc_listing_opened_folders(m_handle.get(), ids.data(), static_cast<size_t>(ids.size()));
    return ids;
}

void Listing::mark(uint32_t id, bool marked) {
    nc_listing_mark(m_handle.get(), id, marked);
}

void Listing::markRows(size_t first, size_t last, bool marked) {
    nc_listing_mark_rows(m_handle.get(), first, last, marked);
}

bool Listing::markAll(NcMarkAll how) {
    return nc_listing_mark_all(m_handle.get(), how);
}

size_t Listing::markPattern(const QString &pattern, bool withFolders, bool marked) {
    const QByteArray utf8 = pattern.toUtf8();
    return nc_listing_mark_pattern(m_handle.get(), bytes(utf8), length(utf8), withFolders, marked);
}

size_t Listing::markSameExtension(uint32_t id, bool marked) {
    return nc_listing_mark_same_extension(m_handle.get(), id, marked);
}

size_t Listing::markDifferences(Listing &one, Listing &other) {
    return nc_listing_mark_differences(one.m_handle.get(), other.m_handle.get());
}

QList<uint32_t> Listing::chosen() const {
    QList<uint32_t> ids(static_cast<qsizetype>(nc_listing_chosen(m_handle.get(), nullptr, 0)));
    nc_listing_chosen(m_handle.get(), ids.data(), static_cast<size_t>(ids.size()));
    return ids;
}

bool Listing::takeSizes(const NcDigest *digest) {
    return nc_listing_take_sizes(m_handle.get(), digest);
}

QString displayName(const NcRow &row) {
    return QString::fromUtf8(reinterpret_cast<const char *>(row.display_name),
                             static_cast<qsizetype>(row.display_name_length));
}

QByteArray exactName(const NcRow &row) {
    return QByteArray(reinterpret_cast<const char *>(row.name),
                      static_cast<qsizetype>(row.name_length));
}

bool isFolderLike(const NcRow &row) {
    return row.kind == NC_KIND_FOLDER || row.target == NC_TARGET_FOLDER;
}
