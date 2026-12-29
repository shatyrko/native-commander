#include "shelf.h"

#include "format.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;

Shelf::Shelf(Store &store, QObject *parent) : QObject(parent), m_store(store) {
    if (all().isEmpty())
        all().append(ShelfSection());
}

int Shelf::count() const {
    int count = 0;
    for (const ShelfSection &section : sections())
        count += static_cast<int>(section.paths.size());
    return count;
}

bool Shelf::contains(const QByteArray &path) const {
    return std::any_of(sections().begin(), sections().end(),
                       [&](const ShelfSection &section) { return section.paths.contains(path); });
}

QList<QByteArray> Shelf::paths() const {
    QList<QByteArray> paths;
    for (const ShelfSection &section : sections())
        paths += section.paths;
    return paths;
}

void Shelf::keep() {
    m_before = all();
}

void Shelf::saved() {
    m_store.save();
    emit changed();
    look();
}

// ---- What a person does ----

int Shelf::put(const QList<QByteArray> &paths, Spot spot) {
    spot.section = qBound(0, spot.section, static_cast<int>(all().size()) - 1);
    ShelfSection &to = all()[spot.section];
    qsizetype at = spot.index < 0 ? to.paths.size() : qMin<qsizetype>(spot.index, to.paths.size());
    QSet<QByteArray> coming;
    QList<QByteArray> wanted;
    int added = 0;
    for (const QByteArray &path : paths) {
        if (coming.contains(path))
            continue;
        if (!contains(path) && count() + added >= mostItems)
            continue;
        added += contains(path) ? 0 : 1;
        coming.insert(path);
        wanted.append(path);
    }
    for (ShelfSection &section : all())
        for (qsizetype i = section.paths.size() - 1; i >= 0; --i)
            if (coming.contains(section.paths.at(i))) {
                section.paths.removeAt(i);
                if (&section == &to && i < at)
                    --at;
            }
    for (qsizetype i = 0; i < wanted.size(); ++i)
        to.paths.insert(at + i, wanted.at(i));
    to.folded = false;
    m_latest = spot.section;
    if (!wanted.isEmpty())
        saved();
    return static_cast<int>(wanted.size());
}

void Shelf::remove(const QList<QByteArray> &paths) {
    keep();
    const QSet<QByteArray> gone(paths.begin(), paths.end());
    for (ShelfSection &section : all())
        section.paths.removeIf([&](const QByteArray &path) { return gone.contains(path); });
    saved();
}

void Shelf::clear() {
    keep();
    for (ShelfSection &section : all())
        section.paths.clear();
    saved();
}

int Shelf::addSection(const QString &name) {
    if (all().size() >= mostSections)
        return -1;
    all().append({name, false, {}});
    m_latest = static_cast<int>(all().size()) - 1;
    saved();
    return m_latest;
}

void Shelf::renameSection(int section, const QString &name) {
    if (section < 0 || section >= all().size())
        return;
    all()[section].name = name;
    saved();
}

void Shelf::removeSection(int section) {
    if (section < 0 || section >= all().size())
        return;
    keep();
    all().removeAt(section);
    if (all().isEmpty())
        all().append(ShelfSection());
    m_latest = latest();
    saved();
}

void Shelf::setFolded(int section, bool folded) {
    if (section < 0 || section >= all().size())
        return;
    all()[section].folded = folded;
    m_store.save();
    emit changed();
}

void Shelf::shift(const QList<QByteArray> &paths, int by) {
    if (paths.isEmpty())
        return;
    // They stay together, so the first or the last of them says where they stand.
    const QByteArray &edge = by < 0 ? paths.constFirst() : paths.constLast();
    Spot spot{-1, 0};
    for (int i = 0; i < all().size() && spot.section < 0; ++i)
        if (const qsizetype at = all().at(i).paths.indexOf(edge); at >= 0)
            spot = {i, static_cast<int>(at)};
    if (spot.section < 0)
        return;
    if (by < 0) {
        if (spot.index == 0) {
            if (spot.section == 0)
                return;
            spot = {spot.section - 1, -1};
        } else {
            --spot.index;
        }
    } else if (spot.index + 1 >= all().at(spot.section).paths.size()) {
        if (spot.section + 1 >= all().size())
            return;
        spot = {spot.section + 1, 0};
    } else {
        spot.index += 2;
    }
    put(paths, spot);
}

void Shelf::takeBack() {
    if (m_before.isEmpty())
        return;
    all() = std::exchange(m_before, {});
    saved();
}

// ---- What the disk says ----

namespace {

QHash<QByteArray, Shelf::Fact> readFacts(const QList<QByteArray> &paths) {
    QHash<QByteArray, Shelf::Fact> facts;
    for (const QByteArray &path : paths) {
        const QFileInfo info(QFile::decodeName(path));
        Shelf::Fact fact;
        fact.known = true;
        // A link that leads nowhere is there, too.
        fact.exists = info.exists() || info.isSymLink();
        fact.folder = info.isDir();
        fact.size = static_cast<quint64>(qMax<qint64>(0, info.size()));
        fact.modified = info.lastModified().toSecsSinceEpoch();
        facts.insert(path, fact);
    }
    return facts;
}

} // namespace

void Shelf::look() {
    if (m_looking) {
        m_lookAgain = true;
        return;
    }
    const QList<QByteArray> wanted = paths();
    if (wanted.isEmpty()) {
        m_facts.clear();
        return;
    }
    m_looking = true;
    // A network disk may let this wait for long.
    auto promise = std::make_shared<QPromise<QHash<QByteArray, Fact>>>();
    promise->future().then(this, [this](const QHash<QByteArray, Fact> &facts) {
        m_looking = false;
        const bool news = facts != m_facts;
        m_facts = facts;
        QList<QByteArray> gone;
        for (auto it = facts.cbegin(); it != facts.cend(); ++it)
            if (!it->exists && m_leaving.contains(it.key()))
                gone.append(it.key());
        for (const QByteArray &path : std::as_const(gone))
            m_leaving.remove(path);
        if (!gone.isEmpty()) {
            for (ShelfSection &section : all())
                section.paths.removeIf([&](const QByteArray &path) { return gone.contains(path); });
            m_store.save();
            emit changed();
        }
        if (news)
            emit looked();
        if (std::exchange(m_lookAgain, false))
            look();
    });
    QThreadPool::globalInstance()->start([promise, wanted] {
        promise->start();
        promise->addResult(readFacts(wanted));
        promise->finish();
    });
}

QList<QByteArray> Shelf::missing() const {
    QList<QByteArray> missing;
    for (const QByteArray &path : paths())
        if (const Fact about = fact(path); about.known && !about.exists)
            missing.append(path);
    return missing;
}

void Shelf::leaving(const QList<QByteArray> &paths) {
    for (const QByteArray &path : paths)
        if (contains(path))
            m_leaving.insert(path);
}

void Shelf::renamed(const QByteArray &from, const QByteArray &to) {
    bool any = false;
    for (ShelfSection &section : all())
        for (QByteArray &path : section.paths)
            if (path == from || path.startsWith(from + '/')) {
                path = to + path.sliced(from.size());
                any = true;
            }
    if (any)
        saved();
}
