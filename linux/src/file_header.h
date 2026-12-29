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
    /// The column whose left border is near this place, or nothing.
    std::optional<FileList::Place> borderAt(int x) const;
    std::optional<Column> columnAt(int x) const;

    FileList *m_list;
    std::optional<Column> m_hovered;
    std::optional<FileList::Place> m_resizing;
    int m_resizeFrom = 0;
};
