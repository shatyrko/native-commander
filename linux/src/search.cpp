#include "search.h"

#include "format.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QPointer>
#include <QThreadPool>

namespace {

/// How often the window asks how far a search is.
constexpr int lookEvery = 40;
/// A search that is through sooner shows its results only once, in their final order.
constexpr int firstListAfter = 150;

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

/// The second since 1970 after which something must have changed; 0 for any time.
int64_t secondsFor(SearchQuery::Changed changed) {
    const QDateTime today = QDate::currentDate().startOfDay();
    switch (changed) {
    case SearchQuery::Changed::Today:
        return today.toSecsSinceEpoch();
    case SearchQuery::Changed::Week:
        return today.addDays(-6).toSecsSinceEpoch();
    case SearchQuery::Changed::Month:
        return today.addDays(-29).toSecsSinceEpoch();
    case SearchQuery::Changed::Year:
        return today.addYears(-1).toSecsSinceEpoch();
    default:
        return 0;
    }
}

std::pair<uint64_t, uint64_t> sizesFor(SearchQuery::Size size) {
    constexpr uint64_t megabyte = 1000 * 1000;
    switch (size) {
    case SearchQuery::Size::Small:
        return {0, megabyte};
    case SearchQuery::Size::Medium:
        return {megabyte, 100 * megabyte};
    case SearchQuery::Size::Large:
        return {100 * megabyte, 1000 * megabyte};
    case SearchQuery::Size::Huge:
        return {1000 * megabyte, 0};
    default:
        return {0, 0};
    }
}

} // namespace

bool SearchQuery::isEmpty() const {
    return name.trimmed().isEmpty() && contents.isEmpty() && extensions.isEmpty() &&
           kinds == Kinds::All && changed == Changed::AnyTime && size == Size::Any;
}

SearchQuery SearchQuery::flat(bool hidden) {
    SearchQuery query;
    query.kinds = Kinds::Files;
    query.hidden = hidden;
    return query;
}

std::shared_ptr<Search> Search::start(const QByteArray &folder, const SearchQuery &query,
                                      QString *problem) {
    const QByteArray name = query.name.toUtf8();
    const QByteArray contents = query.contents.toUtf8();
    const QByteArray extensions = query.extensions.toUtf8();
    const auto [least, most] = sizesFor(query.size);
    NcQuery wanted{};
    wanted.name = bytes(name);
    wanted.name_length = length(name);
    wanted.contents = bytes(contents);
    wanted.contents_length = length(contents);
    wanted.extensions = bytes(extensions);
    wanted.extensions_length = length(extensions);
    wanted.min_size = least;
    wanted.max_size = most;
    wanted.changed_after = secondsFor(query.changed);
    wanted.kinds = static_cast<uint8_t>(query.kinds);
    wanted.regex = query.regex;
    wanted.case_sensitive = query.caseSensitive;
    wanted.only_here = query.onlyHere;
    wanted.hidden = query.hidden;
    wanted.skip_ignored = query.skipIgnored;
    wanted.archives = query.archives;

    NcError error;
    NcSearch *handle = nc_search_start(bytes(folder), length(folder), &wanted, &error);
    if (!handle) {
        *problem = QString::fromUtf8(error.message);
        return nullptr;
    }
    return std::shared_ptr<Search>(new Search(folder, query, handle));
}

Search::Search(const QByteArray &folder, const SearchQuery &query, NcSearch *handle)
    : m_folder(folder), m_query(query), m_handle(handle, nc_search_free) {
    m_sinceList.start();
    m_timer.setInterval(lookEvery);
    connect(&m_timer, &QTimer::timeout, this, &Search::look);
    m_timer.start();
}

Search::~Search() = default;

void Search::look() {
    const NcSearchProgress progress = this->progress();
    if (!progress.running)
        m_timer.stop();
    emit progressed();
    const bool news = progress.version != m_listedVersion || !m_listedOnce;
    // A long list takes a while to make, and that must stay a small part of the time.
    const qint64 pause = m_listedOnce ? qMax<qint64>(250, 5 * m_listTook) : firstListAfter;
    if (news && (!progress.running || m_sinceList.elapsed() >= pause))
        list();
}

void Search::list() {
    if (m_listing) {
        // The one that is being made may be too old by the time it comes.
        m_listedVersion = 0;
        m_timer.start();
        return;
    }
    m_listing = true;
    m_listedVersion = progress().version;
    QElapsedTimer timer;
    timer.start();
    QThreadPool::globalInstance()->start([timer, handle = m_handle, folder = m_folder,
                                          self = QPointer<Search>(this)] {
        std::shared_ptr<Listing> listing = Listing::adopt(nc_search_listing(handle.get()), folder);
        // Only the thread of the window may ask whether the search still exists.
        QMetaObject::invokeMethod(qApp, [self, timer, listing] {
            if (!self)
                return;
            self->m_listing = false;
            self->m_listedOnce = true;
            self->m_listTook = timer.elapsed();
            self->m_sinceList.start();
            if (listing)
                emit self->listed(listing);
            self->m_timer.start();
        });
    });
}

void Search::lookAgain() {
    QThreadPool::globalInstance()->start([handle = m_handle, self = QPointer<Search>(this)] {
        nc_search_look_again(handle.get());
        QMetaObject::invokeMethod(qApp, [self] {
            if (self)
                self->m_timer.start();
        });
    });
}

void Search::renamed(const QByteArray &from, const QByteArray &to) {
    const QByteArray start = joined(m_folder, "x").chopped(1);
    if (!from.startsWith(start) || !to.startsWith(start))
        return;
    const QByteArray before = from.sliced(start.size());
    const QByteArray after = to.sliced(start.size());
    nc_search_renamed(m_handle.get(), bytes(before), length(before), bytes(after), length(after));
    m_timer.start();
}
