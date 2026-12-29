#pragma once

#include "dialog.h"
#include "operations.h"

#include <QAbstractScrollArea>

/// The names that are taken, each with both files side by side and what will happen.
class ConflictList : public QAbstractScrollArea {
    Q_OBJECT

public:
    ConflictList(const QByteArray &destination, QWidget *parent = nullptr);

    void setConflicts(QList<Operations::Conflict> conflicts);
    const QList<Operations::Conflict> &conflicts() const { return m_conflicts; }
    /// Changes one that is there already, for example because its contents were compared.
    void replace(qsizetype index, const Operations::Conflict &conflict);
    void setOnlyOpen(bool only);
    int openCount() const;
    qsizetype current() const { return m_shown.value(m_current, -1); }
    /// The numbers of the conflicts that can be seen, for asking about them again.
    QList<qsizetype> visible() const;

    void move(int by);
    void answerCurrent(Operations::Answer answer);
    /// Gives this answer to everything in the list that it fits.
    void answerShown(Operations::Answer answer);
    /// Newer files take the place of older ones, and older ones stay out.
    void answerNewer();

signals:
    void answered(qsizetype index, Operations::Answer answer);
    void compareWanted(qsizetype index);
    void currentChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void rebuild();
    void updateScrollBar();
    void give(qsizetype index, Operations::Answer answer);
    void showAnswers(qsizetype index, const QPoint &globalPosition);
    QRect chipRect(int line) const;

    QByteArray m_destination;
    QList<Operations::Conflict> m_conflicts;
    QList<qsizetype> m_shown;
    int m_current = 0;
    bool m_onlyOpen = false;
};

/// Asks about all taken names at once. It works for a plan and for a job that has come upon new
/// ones.
class ConflictsDialog : public Dialog {
    Q_OBJECT

public:
    static ConflictsDialog *forPlan(QWidget *window, Operations &operations,
                                    Operations::PlanId plan, const QByteArray &destination,
                                    const QString &button);
    static ConflictsDialog *forJob(QWidget *window, Operations &operations, Operations::JobId job);

signals:
    /// Everything has an answer and the person wants to go on.
    void accepted();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    ConflictsDialog(QWidget *window, Operations &operations, const QByteArray &destination,
                    const QString &button);
    void load();
    void look();
    void updateState();

    Operations &m_operations;
    Operations::PlanId m_plan = 0;
    Operations::JobId m_job = 0;
    ConflictList *m_list;
    Choice *m_filter;
    Label *m_count;
    Label *m_noTrash;
    Button *m_go = nullptr;
};

QString answerText(Operations::Answer answer);
