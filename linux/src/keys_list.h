#pragma once

#include "commands.h"

#include <QAbstractScrollArea>

/// All commands with their keys. A click on the keys of a command waits for new ones.
class KeysList : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit KeysList(Commands &commands, QWidget *parent = nullptr);

    void setFilter(const QString &text);

signals:
    void changed();
    /// What to do next, or what has happened, for a line below the list.
    void told(const QString &text);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Line {
        QString section;
        Command *command = nullptr;
    };
    /// A place that can be clicked in the line of a command.
    struct Spot {
        enum class What { Key, Add, Reset } what;
        int key = -1;
        QRect where;
    };

    int lineHeight() const;
    QList<Spot> spots(int line) const;
    void updateScrollBar();
    void wait(int line, int key);
    void accept(const QKeySequence &keys);

    Commands &m_commands;
    QList<Line> m_lines;
    int m_hovered = -1;
    QPoint m_pointer;
    int m_waiting = -1;    ///< The line that waits for a key.
    int m_waitingKey = -1; ///< Which of its keys is replaced; -1 for one more.
    QKeySequence m_taken;  ///< Belongs to another command; the same key again takes it.
};
