#pragma once

#include "controls.h"
#include "shelf_view.h"

#include <QTimer>

/// The Drop Zone as a panel beside the panes.
class ShelfPanel : public QWidget {
    Q_OBJECT

public:
    explicit ShelfPanel(Shelf &shelf, QWidget *parent = nullptr);

    ShelfView *view() const { return m_view; }

signals:
    void hideWanted();
    void sectionWanted();
    void menuWanted(const QPoint &globalPosition);
    /// Asks where to, for the button that was pressed.
    void whereToWanted(bool move, const QWidget *button);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void update();
    void place();

    Shelf &m_shelf;
    ShelfView *m_view;
    IconButton *m_section;
    IconButton *m_more;
    IconButton *m_hide;
    Button *m_copy;
    Button *m_move;
};

/// The Drop Zone below its button, as large as what is in it. It comes when the pointer rests on
/// the button or files are dragged over it, and goes with the pointer.
class ShelfPeek : public QWidget {
    Q_OBJECT

public:
    ShelfPeek(Shelf &shelf, IconButton *button, QWidget *window);

    ShelfView *view() const { return m_view; }
    /// Not while the panel itself is there.
    void setUseful(bool useful);
    bool isOpen() const { return !isHidden(); }
    void close();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void open(bool dragging);
    void place();
    void pointerIs(bool here);

    Shelf &m_shelf;
    IconButton *m_button;
    ShelfView *m_view;
    QTimer m_wait;
    bool m_useful = true;
    bool m_here = false;
    bool m_dragging = false;
};
