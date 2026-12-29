#pragma once

#include "shelf.h"

#include <QVariantAnimation>
#include <QWidget>

/// The way into the Drop Zone while it is hidden: a small area at the right edge of the panes. It
/// is there only while files are dragged over the window.
class ShelfEdge : public QWidget {
    Q_OBJECT

public:
    ShelfEdge(const Shelf &shelf, QWidget *window);

    /// Not while the panel itself is there.
    void setUseful(bool useful);
    /// What the panes cover.
    void setRoom(const QRect &room);

signals:
    void dropped(const QList<QByteArray> &paths);

protected:
    void paintEvent(QPaintEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void come(bool wanted);
    void setOver(bool over);
    void place();

    const Shelf &m_shelf;
    QRect m_room;
    QVariantAnimation m_fade;  ///< From 0 to 1 while it comes.
    QVariantAnimation m_widen; ///< From 0 to 1 while files are over it.
    bool m_useful = true;
    bool m_wanted = false;
    bool m_over = false;
};
