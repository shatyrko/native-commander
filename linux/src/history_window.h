#pragma once

#include "dialog.h"
#include "operations.h"

#include <QAbstractScrollArea>

/// Everything that was done with files, day by day. Each step can be undone, not only the last one.
class HistoryList : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit HistoryList(Operations &operations, QWidget *parent = nullptr);

    void setFilter(const QString &text);
    /// Reads the steps again; the current one stays the current one.
    void refresh();
    const QList<Operations::Step> &steps() const { return m_steps; }
    void setCurrent(quint64 step);
    /// Where a step is in the viewport, and where its button is; empty if there is none.
    QRect rectOf(quint64 step) const;
    QRect buttonOf(quint64 step) const;

signals:
    void folderWanted(const QByteArray &folder, const QByteArray &name);
    void keysReturned();

protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Line {
        QString day; ///< Only for the title of a day.
        int step = -1;
        int top = 0;
        int height = 0;
    };

    void build();
    void updateScrollBar();
    const Line *lineOf(quint64 step) const;
    const Line *lineAt(const QPoint &point) const;
    QRect rectOf(const Line &line) const;
    QRect buttonOf(const Line &line) const;
    void moveCurrent(int by);
    void turnBack(const Operations::Step &step);
    void open(const Operations::Step &step);

    Operations &m_operations;
    QList<Operations::Step> m_steps;
    QList<Line> m_lines;
    QString m_filter;
    quint64 m_current = 0;
    quint64 m_pressed = 0; ///< The step whose button is held down.
    QPoint m_pointer{-1, -1};
    int m_height = 0;
};

class HistoryWindow : public Dialog {
    Q_OBJECT

public:
    HistoryWindow(QWidget *window, Operations &operations);
    HistoryList *list() const { return m_list; }

private:
    HistoryList *m_list;
};
