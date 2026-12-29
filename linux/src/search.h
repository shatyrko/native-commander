#pragma once

#include "listing.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

/// What to look for, as the search bar asks for it.
struct SearchQuery {
    enum class Kinds { All = 0, Files = 1, Folders = 2 };
    enum class Changed { AnyTime, Today, Week, Month, Year };
    enum class Size { Any, Small, Medium, Large, Huge };

    QString name;
    QString contents;
    QString extensions; ///< "pdf, tar.gz"
    Kinds kinds = Kinds::All;
    Changed changed = Changed::AnyTime;
    Size size = Size::Any;
    bool regex = false;
    bool caseSensitive = false;
    bool onlyHere = false;
    bool hidden = false;
    bool skipIgnored = false;
    bool archives = false;

    bool operator==(const SearchQuery &) const = default;
    /// Whether there is nothing to look for yet.
    bool isEmpty() const;
    /// Every file, and nothing else is asked for: the folder and all below it as one list.
    static SearchQuery flat(bool hidden);
    bool isFlat() const { return *this == flat(hidden); }
};

/// A search in a folder and everything below it. It runs on threads of the core; this object says
/// on the thread of the window what is new. What it finds becomes a listing like that of a folder.
class Search : public QObject {
    Q_OBJECT

public:
    /// Null if a regular expression is wrong; `problem` then says why.
    static std::shared_ptr<Search> start(const QByteArray &folder, const SearchQuery &query,
                                         QString *problem);
    ~Search() override;

    const QByteArray &folder() const { return m_folder; }
    const SearchQuery &query() const { return m_query; }
    NcSearchProgress progress() const { return nc_search_progress(m_handle.get()); }
    void stop() { nc_search_stop(m_handle.get()); }

    /// Asks for everything that was found until now. The answer is `listed`.
    void list();
    /// After something was done with files: what is gone leaves the results.
    void lookAgain();
    /// Something in the folder has another name. Both are full paths.
    void renamed(const QByteArray &from, const QByteArray &to);

signals:
    void progressed();
    void listed(std::shared_ptr<Listing> listing);

private:
    using Handle = std::shared_ptr<NcSearch>;

    Search(const QByteArray &folder, const SearchQuery &query, NcSearch *handle);
    void look();

    QByteArray m_folder;
    SearchQuery m_query;
    /// Shared with the threads that make a listing.
    Handle m_handle;
    QTimer m_timer;
    QElapsedTimer m_sinceList;
    quint64 m_listedVersion = 0;
    qint64 m_listTook = 0;
    bool m_listing = false;
    bool m_listedOnce = false;
};
