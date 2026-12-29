#include "file_model.h"

#include "stopwatch.h"

#include <QDateTime>
#include <QGuiApplication>
#include <QLocale>
#include <QPalette>

#include <algorithm>
#include <limits>

namespace {

NcSortKey sortKey(int column) {
    switch (column) {
    case FileModel::Size:
        return NC_SORT_SIZE;
    case FileModel::Modified:
        return NC_SORT_MODIFIED;
    case FileModel::Kind:
        return NC_SORT_KIND;
    default:
        return NC_SORT_NAME;
    }
}

} // namespace

FileModel::FileModel(QObject *parent) : QAbstractTableModel(parent) {
    connect(&m_icons, &FileIcons::changed, this, [this] {
        if (rowCount() > 0)
            emit dataChanged(index(0, Name), index(rowCount() - 1, Name), {Qt::DecorationRole});
    });
}

void FileModel::setListing(std::shared_ptr<Listing> listing) {
    beginResetModel();
    m_listing = std::move(listing);
    endResetModel();
}

void FileModel::setFilter(const QString &text) {
    if (!m_listing)
        return;
    beginResetModel();
    const Stopwatch stopwatch;
    m_listing->filter(text);
    m_filterMilliseconds = stopwatch.milliseconds();
    endResetModel();
}

std::optional<uint32_t> FileModel::idAt(const QModelIndex &index) const {
    if (!m_listing || !index.isValid())
        return std::nullopt;
    const auto row = m_listing->row(static_cast<size_t>(index.row()));
    return row ? std::optional(row->id) : std::nullopt;
}

QModelIndex FileModel::indexOfId(uint32_t id) const {
    if (!m_listing)
        return {};
    const auto row = m_listing->rowOfId(id);
    return row ? index(static_cast<int>(*row), Name) : QModelIndex();
}

int FileModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid() || !m_listing)
        return 0;
    constexpr size_t most = std::numeric_limits<int>::max();
    return static_cast<int>(std::min(m_listing->count(), most));
}

int FileModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant FileModel::data(const QModelIndex &index, int role) const {
    // A view asks for about ten roles for every cell; those that are not used cost nothing here.
    const bool wantsRow = role == Qt::DisplayRole || role == Qt::ForegroundRole ||
                          (role == Qt::DecorationRole && index.column() == Name);
    if (wantsRow && m_listing && index.isValid()) {
        const auto row = m_listing->row(static_cast<size_t>(index.row()));
        if (!row)
            return {};
        if (role == Qt::DisplayRole)
            return text(*row, index.column());
        if (role == Qt::DecorationRole)
            return m_icons.icon(*row, displayName(*row));
        if (row->hidden)
            return QGuiApplication::palette().brush(QPalette::PlaceholderText);
        return {};
    }
    if (role == Qt::TextAlignmentRole && index.column() == Size)
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    return {};
}

QVariant FileModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal)
        return {};
    if (role == Qt::TextAlignmentRole)
        return QVariant((section == Size ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    if (role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name:
        return tr("Name");
    case Size:
        return tr("Size");
    case Modified:
        return tr("Modified");
    case Kind:
        return tr("Kind");
    default:
        return {};
    }
}

void FileModel::sort(int column, Qt::SortOrder order) {
    if (!m_listing)
        return;
    emit layoutAboutToBeChanged({}, VerticalSortHint);

    // The cursor and the selection stay on their files, not on their row numbers.
    const QModelIndexList before = persistentIndexList();
    std::vector<uint32_t> ids;
    ids.reserve(static_cast<size_t>(before.size()));
    for (const QModelIndex &index : before)
        ids.push_back(idAt(index).value_or(0));

    const Stopwatch stopwatch;
    m_listing->sort(sortKey(column), order == Qt::AscendingOrder ? NC_ASCENDING : NC_DESCENDING);
    m_sortMilliseconds = stopwatch.milliseconds();

    QModelIndexList after;
    after.reserve(before.size());
    for (size_t i = 0; i < ids.size(); ++i)
        after.append(indexOfId(ids[i]).siblingAtColumn(before[static_cast<qsizetype>(i)].column()));
    changePersistentIndexList(before, after);
    emit layoutChanged({}, VerticalSortHint);
}

QString FileModel::text(const NcRow &row, int column) const {
    const QLocale locale;
    switch (column) {
    case Name:
        return displayName(row);
    case Size:
        return row.has_size ? locale.formattedDataSize(static_cast<qint64>(row.size), 1,
                                                       QLocale::DataSizeSIFormat)
                            : QString();
    case Modified:
        return row.has_modified
                   ? locale.toString(QDateTime::fromSecsSinceEpoch(row.modified_seconds),
                                     QLocale::ShortFormat)
                   : QString();
    case Kind:
        break;
    default:
        return {};
    }

    switch (row.kind) {
    case NC_KIND_FOLDER:
        return tr("Folder");
    case NC_KIND_SYMLINK:
        return row.target == NC_TARGET_BROKEN ? tr("Broken link") : tr("Link");
    case NC_KIND_FILE: {
        const QString name = displayName(row);
        const qsizetype dot = name.lastIndexOf(u'.');
        return dot > 0 && dot + 1 < name.size() ? name.sliced(dot + 1).toUpper() : tr("File");
    }
    default:
        return tr("Other");
    }
}
