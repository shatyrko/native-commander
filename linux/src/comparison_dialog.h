#pragma once

#include "comparison.h"
#include "dialog.h"

#include <QAbstractScrollArea>

struct Settings;

/// What is different between the two folders: a line for each file, both sides, and what will
/// happen to it.
class ComparisonList : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit ComparisonList(QWidget *parent = nullptr);

    /// It belongs to somebody else and is asked for the lines that can be seen.
    void setComparison(Comparison *comparison);
    /// The lines are others now.
    void refresh();
    /// Shown instead of lines.
    void setMessage(const QString &message);

    void moveTo(qsizetype line, bool extend);
    void move(qsizetype by, bool extend) { moveTo(m_current + by, extend); }
    void chooseAll();
    qsizetype current() const { return m_current; }
    int page() const;
    /// Something for all chosen lines.
    void wish(Comparison::Wish wish);
    void wishNext();
    /// Deletes on the side on which it is, if it is only on one.
    void wishAway();

    /// Where the parts of a line are, also for the titles above.
    struct Parts {
        QRect name;
        QRect left;
        QRect chip;
        QRect right;
    };
    static Parts partsOf(const QRect &line);

signals:
    void touched();
    void showWanted(Comparison::Hand hand, const QByteArray &below);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void updateScrollBar();
    QRect rectOf(qsizetype line) const;
    qsizetype lineAt(const QPoint &point) const;
    void wishNextFrom(qsizetype line);
    QList<qsizetype> chosen() const;
    void paintLine(QPainter &painter, const QRect &where, const Comparison::Line &line,
                   bool isChosen, bool isCurrent, bool isOdd) const;

    Comparison *m_comparison = nullptr;
    QString m_message;
    qsizetype m_count = 0;
    qsizetype m_current = 0;
    qsizetype m_anchor = 0;
};

/// The kinds of differences with their numbers. A click shows or hides one kind.
class DifferenceChips : public QWidget {
    Q_OBJECT

public:
    explicit DifferenceChips(QWidget *parent = nullptr);

    void setCounts(const std::array<quint64, 8> &counts);
    uint mask() const { return m_mask; }
    /// The place of a chip; empty if there is nothing of that kind.
    QRect rectOf(Comparison::Difference kind) const;
    QSize sizeHint() const override;

signals:
    void chosen(uint mask);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    std::array<quint64, 8> m_counts{};
    uint m_mask = ~1U; ///< Everything but what is the same.
};

/// Compares two folders and makes them alike, one way or both. Nothing happens before the person
/// has seen what will happen.
class ComparisonDialog : public Dialog {
    Q_OBJECT

public:
    /// `toRight` is what it suggests at first: from the pane that has the keys to the other one.
    ComparisonDialog(QWidget *window, Operations &operations, const Settings &settings,
                     const QByteArray &left, const QByteArray &right, bool toRight);
    ~ComparisonDialog() override;

    ComparisonList *list() const { return m_list; }
    DifferenceChips *chips() const { return m_chips; }
    Choice *course() const { return m_course; }
    Switch *mirror() const { return m_mirror; }
    Switch *contents() const { return m_contents; }
    TextField *without() const { return m_without; }
    Button *start() const { return m_start; }
    const Comparison *comparison() const { return m_comparison.get(); }

signals:
    /// Files on a server, which are deleted at once: somebody has to ask about that.
    void removeWanted(const QList<QByteArray> &paths);
    void showWanted(Comparison::Hand hand, const QByteArray &path);

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    struct Prepared {
        Comparison::Hand to;
        Operations::PlanId plan;
    };

    void compare();
    void arrange();
    void look();
    void tell();
    void prepare();
    void lookAtPlans();
    void go();
    void dropPlans();
    const QByteArray &root(Comparison::Hand hand) const;

    Operations &m_operations;
    const Settings &m_settings;
    QByteArray m_roots[2];
    std::unique_ptr<Comparison> m_comparison;
    QList<Prepared> m_plans;
    bool m_isPreparing = false;
    /// The person has read that something is replaced for good.
    bool m_isAgreed = false;
    quint64 m_version = 0;

    Choice *m_course;
    Switch *m_mirror;
    Switch *m_contents;
    TextField *m_without;
    DifferenceChips *m_chips;
    ComparisonList *m_list;
    Label *m_summary;
    Label *m_warning;
    Button *m_start;
    QTimer m_later;
};
