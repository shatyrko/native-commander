#pragma once

#include "store.h"

#include <QHash>
#include <QObject>
#include <QSet>

/// The Drop Zone: files on their way from one place to another, in sections. It holds only where
/// they are; the files stay in their folders.
class Shelf : public QObject {
    Q_OBJECT

public:
    static constexpr int mostItems = 300;
    static constexpr int mostSections = 6;

    /// What the disk says about an item.
    struct Fact {
        bool known = false;
        bool exists = false;
        bool folder = false;
        quint64 size = 0;
        qint64 modified = 0;

        bool operator==(const Fact &) const = default;
    };
    /// A place between the items of a section. An index of -1 is the end.
    struct Spot {
        int section = 0;
        int index = -1;
    };

    explicit Shelf(Store &store, QObject *parent = nullptr);

    const QList<ShelfSection> &sections() const { return m_store.settings.shelf; }
    int count() const;
    bool contains(const QByteArray &path) const;
    QList<QByteArray> paths() const;
    /// The one that got something last, which is where the next things go.
    int latest() const { return qBound(0, m_latest, static_cast<int>(sections().size()) - 1); }

    /// What is there already goes to the new place. Returns how many of them are on the shelf now.
    int put(const QList<QByteArray> &paths, Spot spot);
    void remove(const QList<QByteArray> &paths);
    void clear();
    int addSection(const QString &name);
    void renameSection(int section, const QString &name);
    void removeSection(int section);
    void setFolded(int section, bool folded);
    /// One place up or down, also into the next section.
    void shift(const QList<QByteArray> &paths, int by);
    /// Brings back what was removed last.
    void takeBack();

    /// Asks the disk about everything, without waiting for it.
    void look();
    Fact fact(const QByteArray &path) const { return m_facts.value(path); }
    QList<QByteArray> missing() const;
    /// These are being moved: when they are gone from their old place, they leave the shelf.
    void leaving(const QList<QByteArray> &paths);
    void renamed(const QByteArray &from, const QByteArray &to);

signals:
    void changed();
    /// The disk has said something new.
    void looked();

private:
    QList<ShelfSection> &all() { return m_store.settings.shelf; }
    void keep();
    void saved();

    Store &m_store;
    QList<ShelfSection> m_before;
    QHash<QByteArray, Fact> m_facts;
    QSet<QByteArray> m_leaving;
    int m_latest = 0;
    bool m_looking = false;
    bool m_lookAgain = false;
};
