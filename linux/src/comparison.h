#pragma once

#include "operations.h"

#include <QObject>
#include <QTimer>

#include <native_commander_ops.h>

#include <array>
#include <memory>

/// Two folders with everything in them, and what to do about their differences. The core compares
/// them on threads of its own; this object says on the thread of the window what is new. Whoever
/// deletes it ends the comparing.
class Comparison : public QObject {
    Q_OBJECT

public:
    enum class Hand { Left = 0, Right = 1 };
    enum class Difference : quint8 {
        Same,
        OnlyLeft,
        OnlyRight,
        LeftNewer,
        RightNewer,
        Different, ///< Nobody can say which one is newer.
        Kinds,     ///< A file here, a folder there.
        Unreadable,
    };
    enum class Wish : quint8 { Nothing, ToRight, ToLeft, DeleteLeft, DeleteRight };
    enum class Course { ToRight, BothWays, ToLeft };

    struct Side {
        bool isThere = false;
        bool isFolder = false;
        quint64 size = 0;
        quint64 files = 0;
        qint64 modified = 0;
    };
    struct Line {
        QByteArray below; ///< The path from the folders.
        Side left;
        Side right;
        Difference difference = Difference::Same;
        Wish wish = Wish::Nothing;
        bool isOpen = false; ///< The contents are still being read.
    };
    struct State {
        bool isRunning = true;
        bool isMatched = false; ///< The lines are there.
        quint64 files = 0;      ///< Found on both sides.
        double read = 0;        ///< Of the contents, from 0 to 1.
        std::array<quint64, 8> differences{};
        std::array<NcTally, 5> wishes{};
        quint64 newerLost = 0;
        quint64 version = 0;

        const NcTally &wish(Wish wish) const { return wishes.at(static_cast<size_t>(wish)); }
    };

    /// `without` are names that are left out: node_modules; .*
    Comparison(const QByteArray &left, const QByteArray &right, bool contents,
               const QString &without, QObject *parent = nullptr);
    ~Comparison() override;

    const State &state() const { return m_state; }
    /// Why the two cannot be compared at all.
    const QString &problem() const { return m_problem; }

    /// Which differences are shown: bits by Difference.
    void show(uint mask);
    qsizetype count() const;
    QList<Line> lines(qsizetype from, qsizetype count) const;

    /// New first wishes for all lines. With `mirror` one side becomes the same as the other.
    void arrange(Course course, bool mirror);
    /// How many of these shown lines can have the wish.
    qsizetype wish(const QList<qsizetype> &shown, Wish wish);
    void wishNext(qsizetype shown);

    /// A plan for everything that is to be copied to this side.
    Operations::PlanId plan(Operations &operations, Hand to, Operations::Check check,
                            QString *problem) const;
    /// What is to go away on this side.
    QList<QByteArray> unwanted(Hand hand) const;

signals:
    /// Something else is known, or somebody wants something else.
    void changed();

private:
    using Handle = std::shared_ptr<NcComparison>;

    void look();

    Handle m_handle;
    State m_state;
    QString m_problem;
    QTimer m_timer;
    /// What was wanted before the comparing has begun.
    uint m_mask = ~1U;
    Course m_course = Course::ToRight;
    bool m_mirror = false;
};
