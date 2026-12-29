#pragma once

#include "commands.h"

#include <QAbstractScrollArea>
#include <QPointer>

/// The name of a command or of another part of the toolbar, as a person reads it.
QString toolbarItemTitle(const Commands &commands, const QString &item);

/// The toolbar as it is going to be, in as many rows as it needs. Its parts are dragged to other
/// places, or out of it.
class ToolbarStrip : public QWidget {
    Q_OBJECT

public:
    explicit ToolbarStrip(const Commands &commands, QWidget *parent = nullptr);
    ~ToolbarStrip() override;

    void setItems(const QStringList &items);
    const QStringList &items() const { return m_items; }
    int current() const { return m_current; }
    /// The place of a part in this widget.
    QRect rectOf(int index) const { return m_places.value(index); }

    /// Puts something in behind the current part, or takes out what is there only once.
    void toggle(const QString &item);

    /// Something is held above the strip, at a point of the screen. Tells whether it would stay.
    bool hover(const QPoint &globalPosition);
    void endHover();
    bool drop(const QString &item, const QPoint &globalPosition);

    QSize sizeHint() const override;

signals:
    void changed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void layOut();
    int indexAt(const QPoint &point) const;
    /// Between which parts something would go in.
    int gapAt(const QPoint &point) const;
    void insert(int index, const QString &item);
    void removeAt(int index);
    void stopDrag();

    const Commands &m_commands;
    QStringList m_items;
    QList<QRect> m_places;
    int m_height = 0;
    int m_current = -1;
    int m_gap = -1;
    QPoint m_pressedAt;
    int m_pressed = -1;
    QPointer<QWidget> m_held; ///< The picture at the pointer. It belongs to the window.
};

/// Everything that can be in a toolbar. A click puts it in or takes it out, and it can be dragged.
class ToolbarParts : public QAbstractScrollArea {
    Q_OBJECT

public:
    ToolbarParts(const Commands &commands, ToolbarStrip &strip, QWidget *parent = nullptr);
    ~ToolbarParts() override;

    void setFilter(const QString &text);
    /// Moves the keys to the first line that can be chosen.
    void takeKeys();
    /// The place of a part in the viewport, scrolled to if it cannot be seen.
    QRect show(const QString &item);

signals:
    void keysReturned();

protected:
    bool viewportEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Line {
        QString section;
        QString item;
    };

    QRect rectOf(int line) const;
    int lineAt(const QPoint &point) const;
    void updateScrollBar();
    void setCurrent(int line);

    const Commands &m_commands;
    ToolbarStrip &m_strip;
    QList<Line> m_lines;
    int m_hovered = -1;
    int m_current = -1;
    int m_pressed = -1;
    QPoint m_pressedAt;
    QPointer<QWidget> m_held;
};
