#pragma once

#include "file_icons.h"
#include "listing.h"

#include <QAbstractTableModel>

#include <memory>

/// Shows a listing to a Qt view. It holds no rows: each one is fetched from the core when it is
/// drawn, and only the rows on the screen are drawn.
class FileModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column { Name, Size, Modified, Kind, ColumnCount };

    explicit FileModel(QObject *parent = nullptr);

    void setListing(std::shared_ptr<Listing> listing);
    const Listing *listing() const { return m_listing.get(); }

    void setFilter(const QString &text);

    /// The entry in a row, by the id that stays the same when the rows change.
    std::optional<uint32_t> idAt(const QModelIndex &index) const;
    QModelIndex indexOfId(uint32_t id) const;

    double lastSortMilliseconds() const { return m_sortMilliseconds; }
    double lastFilterMilliseconds() const { return m_filterMilliseconds; }

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    void sort(int column, Qt::SortOrder order) override;

private:
    QString text(const NcRow &row, int column) const;

    std::shared_ptr<Listing> m_listing;
    /// Asking for an icon may put it on the list of icons to load.
    mutable FileIcons m_icons;
    double m_sortMilliseconds = 0;
    double m_filterMilliseconds = 0;
};
