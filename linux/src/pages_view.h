#pragma once

#include "pdf_files.h"

#include <QAbstractScrollArea>
#include <QPixmap>
#include <QTimer>

/// Pictures of all pages of one or several files. Pages can be moved, turned and left out; nothing
/// happens to the files.
class PagesView : public QAbstractScrollArea {
    Q_OBJECT

public:
    struct Page {
        int file = 0;
        int page = 0;
        int number = 0; ///< Below the picture, counted from 0 through all files.
        int turns = 0;  ///< Quarters to the right.
        bool isIn = true;
        bool isChosen = false;
        bool operator==(const Page &) const = default;
    };

    explicit PagesView(QWidget *parent = nullptr);

    void setFiles(const PdfFiles &files);
    /// Shown while there are no pages.
    void setMessage(const QString &message);
    const QList<Page> &pages() const { return m_pages; }
    /// The numbers of those that are not left out, in their order.
    QList<int> numbersIn() const;
    /// Only these are in. If they are not in their usual order, they come first.
    void setNumbersIn(const QList<int> &numbers);

    // For the chosen pages.
    void turn(int quarters);
    void switchIn();
    void move(int by);
    void chooseAll();
    void undo();
    bool canUndo() const { return !m_before.isEmpty(); }

    int current() const { return m_current; }
    void moveTo(int page, bool extend);
    int columns() const;
    QRect rectOf(int page) const;
    void zoom(int steps);
    bool handleKey(QKeyEvent *event);

signals:
    /// Other pages, another order, or turned ones.
    void changed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    int side() const;
    QSize cell() const;
    int pageAt(const QPoint &point) const;
    /// Before which page something lands that is dropped here.
    int gapAt(const QPoint &point) const;
    void place(int before);
    void keep();
    void relayout();
    void askForPictures();
    void dragTo(const QPoint &point);
    void paintPage(QPainter &painter, int number) const;

    PdfFiles m_files;
    QList<Page> m_pages;
    QList<QList<Page>> m_before;
    QString m_message;
    int m_current = 0;
    int m_anchor = 0;
    int m_size = 1;
    std::unique_ptr<PagePainter> m_painter;
    struct Drawn {
        int side = 0;
        QPixmap picture;
    };
    QHash<QPair<int, int>, Drawn> m_drawn;
    QTimer m_soon;

    QPoint m_pressedAt;
    bool m_isPressed = false;
    /// The page below the pointer was one of several chosen ones; only a click chooses it alone.
    int m_wasChosen = -1;
    int m_gap = -1; ///< While pages are dragged.
    QPoint m_draggedTo;
    QTimer m_scroll;
};
