#pragma once

#include "operations.h"

#include <QAbstractScrollArea>
#include <QPointer>
#include <QWidget>

/// One line at the bottom of the window while something is going on. A click opens the list of all
/// jobs.
class JobBar : public QWidget {
    Q_OBJECT

public:
    explicit JobBar(Operations &operations, QWidget *parent = nullptr);

    /// Whether there is something to show.
    bool isUseful() const { return m_job != 0; }
    QSize sizeHint() const override;
    void refresh();

signals:
    void clicked();
    void usefulChanged();
    void answerWanted(quint64 job);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    enum class Part { None, Bar, Pause, Cancel };
    QRect partRect(Part part) const;
    Part partAt(const QPoint &position) const;

    Operations &m_operations;
    quint64 m_job = 0;
    int m_others = 0;
    Part m_hovered = Part::None;
};

/// All jobs, the newest first: what they do, how far they are, what did not work, and what can be
/// done about it.
class JobList : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit JobList(Operations &operations, QWidget *parent = nullptr);

    int wantedHeight() const;
    void refresh();

signals:
    void answerWanted(quint64 job);
    void folderWanted(const QByteArray &folder, const QByteArray &file);
    /// The disk has no trash: ask whether these may be deleted for good.
    void removeWanted(const QList<QByteArray> &paths);
    /// This archive, or the file in it, needs a password before the job can be tried again.
    void unlockWanted(quint64 job, const QByteArray &path);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool viewportEvent(QEvent *event) override;

private:
    enum class Action {
        Pause,
        Resume,
        Cancel,
        StartNow,
        Retry,
        Answer,
        Remove,
        Open,
        Unfold,
        Dismiss
    };
    struct Spot {
        Action action;
        quint64 job = 0;
        QRect where; ///< In the contents, not in the viewport.
        QString text;
        bool main = false;
    };
    struct Card {
        Operations::Job job;
        QRect where;
        QList<Spot> spots;
        QList<quint64> speeds;
        bool field = false; ///< The large picture of the way.
        bool unfolded = false;
    };

    void build();
    const Spot *spotAt(const QPoint &position) const;
    void run(const Spot &spot);

    Operations &m_operations;
    QList<Card> m_cards;
    QSet<quint64> m_unfolded;
    int m_height = 0;
    QPoint m_pointer{-1, -1};
};

/// The list of the jobs as a card above the bottom of the window. A click beside it closes it.
class JobPanel : public QWidget {
    Q_OBJECT

public:
    JobPanel(QWidget *window, Operations &operations);

    JobList *list() const { return m_list; }
    void open(int bottom);
    void done();

signals:
    void closed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void place();

    QWidget *m_window;
    JobList *m_list;
    int m_bottom = 0;
    QPointer<QWidget> m_before;
};
