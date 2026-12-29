#include "arrangement.h"

#include <QJsonArray>

#include <numeric>

using namespace Qt::StringLiterals;

namespace {

/// So close to the middle, in shares of both neighbours, a border stays on it.
constexpr double middleHolds = 0.02;

Qt::Orientation across(Qt::Orientation direction) {
    return direction == Qt::Horizontal ? Qt::Vertical : Qt::Horizontal;
}

double sum(const QList<double> &shares) {
    return std::accumulate(shares.begin(), shares.end(), 0.0);
}

} // namespace

Arrangement::Arrangement(Qt::Orientation outer, const QList<int> &groups) : m_outer(outer) {
    for (const int panes : groups)
        m_groups.append({1, QList<double>(panes, 1)});
}

QList<Arrangement> Arrangement::ready(int count) {
    const auto rows = [](const QList<int> &groups) { return Arrangement(Qt::Vertical, groups); };
    const auto columns = [](const QList<int> &groups) {
        return Arrangement(Qt::Horizontal, groups);
    };
    switch (count) {
    case 1:
        return {beside(1)};
    case 2:
        return {beside(2), stacked(2)};
    case 3:
        return {beside(3),       rows({1, 2}),    rows({2, 1}),
                columns({1, 2}), columns({2, 1}), stacked(3)};
    default:
        return {beside(4),       rows({2, 2}),    rows({1, 3}), rows({3, 1}),
                columns({1, 3}), columns({3, 1}), stacked(4)};
    }
}

int Arrangement::count() const {
    int count = 0;
    for (const Group &group : m_groups)
        count += static_cast<int>(group.panes.size());
    return count;
}

bool Arrangement::looksLike(const Arrangement &other) const {
    const auto same = [](const Group &one, const Group &two) {
        return one.panes.size() == two.panes.size();
    };
    return m_outer == other.m_outer &&
           std::equal(m_groups.begin(), m_groups.end(), other.m_groups.begin(),
                      other.m_groups.end(), same);
}

// ---- Places ----

QList<QRect> Arrangement::split(const QRect &area, Qt::Orientation direction,
                                const QList<double> &shares, int gap, int least) {
    const bool beside = direction == Qt::Horizontal;
    const auto count = static_cast<int>(shares.size());
    const int room = (beside ? area.width() : area.height()) - gap * (count - 1);
    least = qMin(least, room / count);
    const double whole = sum(shares);

    QList<int> lengths;
    for (const double share : shares)
        lengths.append(qMax(least, qRound(room * share / whole)));
    // What the narrow ones got too much, and what rounding has left, the widest one pays.
    int over = std::accumulate(lengths.begin(), lengths.end(), 0) - room;
    while (over != 0) {
        const auto widest = std::max_element(lengths.begin(), lengths.end());
        const int by = over < 0 ? over : qMin(over, *widest - least);
        if (by == 0)
            break;
        *widest -= by;
        over -= by;
    }

    QList<QRect> places;
    int at = beside ? area.left() : area.top();
    for (const int length : lengths) {
        places.append(beside ? QRect(at, area.top(), length, area.height())
                             : QRect(area.left(), at, area.width(), length));
        at += length + gap;
    }
    return places;
}

QList<QRect> Arrangement::groupPlaces(const QRect &area, int gap, int least) const {
    QList<double> shares;
    for (const Group &group : m_groups)
        shares.append(group.share);
    return split(area, m_outer, shares, gap, least);
}

QList<QRect> Arrangement::places(const QRect &area, int gap, int least) const {
    QList<QRect> places;
    const QList<QRect> groups = groupPlaces(area, gap, least);
    for (qsizetype i = 0; i < m_groups.size(); ++i)
        places += split(groups.at(i), across(m_outer), m_groups.at(i).panes, gap, least);
    return places;
}

QList<Arrangement::Border> Arrangement::borders(const QRect &area, int gap, int least) const {
    QList<Border> borders;
    const auto between = [gap](const QRect &before, bool upright) {
        return upright ? QRect(before.right() + 1, before.top(), gap, before.height())
                       : QRect(before.left(), before.bottom() + 1, before.width(), gap);
    };
    const QList<QRect> groups = groupPlaces(area, gap, least);
    const bool beside = m_outer == Qt::Horizontal;
    for (qsizetype i = 0; i < m_groups.size(); ++i) {
        const auto group = static_cast<int>(i);
        if (i + 1 < m_groups.size())
            borders.append({between(groups.at(i), beside), group, -1, beside});
        const QList<QRect> panes =
            split(groups.at(i), across(m_outer), m_groups.at(i).panes, gap, least);
        for (qsizetype j = 0; j + 1 < panes.size(); ++j)
            borders.append({between(panes.at(j), !beside), group, static_cast<int>(j), !beside});
    }
    return borders;
}

// ---- Changing ----

/// Shares what two neighbours have together; `wanted` is the part of the first, from 0 to 1.
void Arrangement::move(double &before, double &after, double wanted) {
    const double both = before + after;
    if (qAbs(wanted - 0.5) < middleHolds)
        wanted = 0.5;
    before = both * qBound(0.02, wanted, 0.98);
    after = both - before;
}

void Arrangement::drag(const Border &border, const QPoint &to, const QRect &area, int gap,
                       int least) {
    if (border.group < 0 || border.group >= m_groups.size())
        return;
    const QList<QRect> groups = groupPlaces(area, gap, least);
    Group &group = m_groups[border.group];
    const auto part = [&](const QRect &one, const QRect &two) {
        const int start = border.upright ? one.left() : one.top();
        const int room = border.upright ? two.right() - one.left() : two.bottom() - one.top();
        const int at = (border.upright ? to.x() : to.y()) - gap / 2 - start;
        const double narrowest = static_cast<double>(least) / qMax(1, room - gap);
        return qBound(qMin(narrowest, 0.5), static_cast<double>(at) / qMax(1, room - gap),
                      qMax(1 - narrowest, 0.5));
    };
    if (border.pane < 0) {
        if (border.group + 1 < m_groups.size())
            move(group.share, m_groups[border.group + 1].share,
                 part(groups.at(border.group), groups.at(border.group + 1)));
        return;
    }
    const QList<QRect> panes =
        split(groups.at(border.group), across(m_outer), group.panes, gap, least);
    if (border.pane + 1 < group.panes.size())
        move(group.panes[border.pane], group.panes[border.pane + 1],
             part(panes.at(border.pane), panes.at(border.pane + 1)));
}

void Arrangement::even(const Border &border) {
    if (border.group < 0 || border.group >= m_groups.size())
        return;
    Group &group = m_groups[border.group];
    if (border.pane < 0 && border.group + 1 < m_groups.size())
        move(group.share, m_groups[border.group + 1].share, 0.5);
    else if (border.pane >= 0 && border.pane + 1 < group.panes.size())
        move(group.panes[border.pane], group.panes[border.pane + 1], 0.5);
}

void Arrangement::evenAll() {
    for (Group &group : m_groups) {
        group.share = 1;
        group.panes.fill(1);
    }
}

/// The new one joins the last group if that is a group already, and is a group of its own
/// otherwise.
void Arrangement::addPane() {
    if (count() >= most)
        return;
    QList<double> &last = m_groups.last().panes;
    if (last.size() > 1) {
        last.append(sum(last) / static_cast<double>(last.size()));
        return;
    }
    double all = 0;
    for (const Group &group : std::as_const(m_groups))
        all += group.share;
    m_groups.append(Group{all / static_cast<double>(m_groups.size()), QList<double>{1}});
}

void Arrangement::removePane(int pane) {
    if (count() <= 1)
        return;
    for (qsizetype i = 0; i < m_groups.size(); ++i) {
        QList<double> &panes = m_groups[i].panes;
        if (pane >= panes.size()) {
            pane -= static_cast<int>(panes.size());
            continue;
        }
        panes.removeAt(pane);
        if (panes.isEmpty())
            m_groups.removeAt(i);
        return;
    }
}

void Arrangement::turn() {
    m_outer = across(m_outer);
}

// ---- Keeping it ----

QJsonObject Arrangement::toJson() const {
    QJsonArray groups;
    for (const Group &group : m_groups) {
        QJsonArray panes;
        for (const double share : group.panes)
            panes.append(share);
        groups.append(QJsonObject{{u"share"_s, group.share}, {u"panes"_s, panes}});
    }
    return {{u"stacked"_s, m_outer == Qt::Vertical}, {u"groups"_s, groups}};
}

Arrangement Arrangement::fromJson(const QJsonObject &from) {
    Arrangement read(from.value("stacked"_L1).toBool() ? Qt::Vertical : Qt::Horizontal, {});
    const auto share = [](const QJsonValue &value) {
        const double number = value.toDouble(1);
        return number > 0.0001 && number < 10000 ? number : 1;
    };
    for (const QJsonValue &value : from.value("groups"_L1).toArray()) {
        Group group{share(value.toObject().value("share"_L1)), {}};
        for (const QJsonValue &pane : value.toObject().value("panes"_L1).toArray())
            group.panes.append(share(pane));
        if (!group.panes.isEmpty())
            read.m_groups.append(group);
    }
    const int count = read.count();
    return count < 1 || count > most ? Arrangement() : read;
}
