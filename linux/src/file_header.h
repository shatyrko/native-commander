#pragma once

#include "file_list.h"

/// The names of the columns above a list. A click sorts, a border can be moved.
class FileHeader : public QWidget {
    Q_OBJECT

public:
    explicit FileHeader(FileList *list);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    /// Above the grid the names stand side by side, only to sort by them.
    QList<FileList::Place> titles() const;
    /// The slider for the size of the pictures; not valid if there is no room for it.
    QRect slider() const;
    void slideTo(int x);
    /// The column whose left border is near this place, or nothing.
    std::optional<FileList::Place> borderAt(int x) const;
    std::optional<Column> columnAt(int x) const;

    FileList *m_list;
    std::optional<Column> m_hovered;
    std::optional<FileList::Place> m_resizing;
    int m_resizeFrom = 0;
    bool m_sliding = false;
};
