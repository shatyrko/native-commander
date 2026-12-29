#pragma once

#include "shelf.h"

#include <QAbstractScrollArea>

/// The items of the Drop Zone, section by section. Files are dragged into it and out of it.
class ShelfView : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit ShelfView(Shelf &shelf, QWidget *parent = nullptr);

    /// What is selected, from top to bottom.
    QList<QByteArray> chosen() const;
    QList<QByteArray> chosenOrAll() const;
    const QByteArray &cursor() const { return m_cursor; }
    void setCursor(const QByteArray &path);
    bool moveCursor(int by);
    /// The item after the cursor, or before it.
    QByteArray beside(int by) const;
    /// Where the cursor stands among the items that are not folded away, from 0.
    int position() const { return static_cast<int>(visible().indexOf(m_cursor)); }
    int visibleCount() const { return static_cast<int>(visible().size()); }
    QRect iconRect() const;
    int contentHeight() const;
    /// The line of an item in the coordinates of the viewport; empty if it is folded away.
    QRect rectOf(const QByteArray &path) const;
    void takeKeys();

signals:
    void openWanted(const QByteArray &path);
    void viewWanted();
    void transferWanted(bool move);
    void removeWanted(const QList<QByteArray> &paths);
    void clipboardWanted(const QList<QByteArray> &paths, bool cut);
    void menuWanted(const QPoint &globalPosition);
    void sectionMenuWanted(int section, const QPoint &globalPosition);
    void keysReturned();
    void keysTaken(bool taken);

protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Line {
        int section = 0;
        int index = -1; ///< -1 for the title of the section.
        QByteArray path;
        int top = 0;
        int height = 0;
    };

    void rebuild();
    int lineAt(int y) const;
    int lineOf(const QByteArray &path) const;
    QList<QByteArray> visible() const;
    void select(const QByteArray &path, Qt::KeyboardModifiers held);
    void show(const QByteArray &path);
    Shelf::Spot spotAt(int y, int *mark) const;
    void paintSection(QPainter &painter, const Line &line, const QRect &where) const;
    void paintItem(QPainter &painter, const Line &line, const QRect &where) const;
    void wantPictures();

    Shelf &m_shelf;
    QList<Line> m_lines;
    QSet<QByteArray> m_selected;
    QByteArray m_cursor;
    QByteArray m_anchor; ///< Where a selection with Shift begins.
    int m_hovered = -1;
    QPoint m_pressedAt;
    QByteArray m_pressed;
    bool m_clickSelects = false; ///< Only the release says that it was a click and not a drag.
    bool m_dropping = false;
    int m_dropMark = -1; ///< The height of the line that shows where files would go.
};
