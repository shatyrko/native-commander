#pragma once

#include <QJsonObject>
#include <QList>
#include <QRect>

/// How the panes stand in the window: groups beside each other (Horizontal) or below each other
/// (Vertical), and in every group one or more panes in the other direction. That makes rows,
/// columns, "one above two" and "a tall one beside two".
class Arrangement {
public:
    static constexpr int most = 4;

    /// A group with this many panes for each number.
    explicit Arrangement(Qt::Orientation outer = Qt::Horizontal, const QList<int> &groups = {1, 1});

    static Arrangement beside(int count) {
        return Arrangement(Qt::Horizontal, QList<int>(count, 1));
    }
    static Arrangement stacked(int count) {
        return Arrangement(Qt::Vertical, QList<int>(count, 1));
    }
    /// The ready ones for this number of panes, the usual one first.
    static QList<Arrangement> ready(int count);

    int count() const;
    Qt::Orientation outer() const { return m_outer; }
    /// Whether the panes stand in the same way, whatever their sizes are.
    bool looksLike(const Arrangement &other) const;

    /// The places of the panes, by number. They are at least `least` wide and high if there is
    /// room.
    QList<QRect> places(const QRect &area, int gap, int least) const;

    /// The space between two neighbours, which a person can drag.
    struct Border {
        QRect where;
        int group = 0; ///< The one before the border.
        int pane = -1; ///< Inside of that group; -1 for the border between two groups.
        bool upright = true;
    };
    QList<Border> borders(const QRect &area, int gap, int least) const;
    /// Moves a border so that it is at this point. Only its two neighbours change; the middle
    /// between them holds it a little.
    void drag(const Border &border, const QPoint &to, const QRect &area, int gap, int least);
    /// Makes the two neighbours of a border equal.
    void even(const Border &border);
    void evenAll();

    void addPane();
    void removePane(int pane);
    /// Rows become columns and the other way round.
    void turn();

    QJsonObject toJson() const;
    /// The usual one if the object says nothing sensible.
    static Arrangement fromJson(const QJsonObject &from);

private:
    struct Group {
        double share = 1;
        QList<double> panes; ///< Their shares.
    };

    QList<QRect> groupPlaces(const QRect &area, int gap, int least) const;
    static QList<QRect> split(const QRect &area, Qt::Orientation direction,
                              const QList<double> &shares, int gap, int least);
    static void move(double &before, double &after, double wanted);

    Qt::Orientation m_outer;
    QList<Group> m_groups;
};
