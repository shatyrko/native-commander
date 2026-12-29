#pragma once

#include <QStringList>
#include <QWidget>

/// The tabs of a pane. With one tab the pane hides it.
class TabStrip : public QWidget {
    Q_OBJECT

public:
    explicit TabStrip(QWidget *parent = nullptr);

    void setTabs(const QStringList &titles, int current);
    void setOn(bool active);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void chosen(int index);
    void closeWanted(int index);
    void moved(int from, int to);
    void newWanted();
    void menuWanted(int index, const QPoint &globalPosition);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    double tabWidth() const;
    QRectF tabRect(int index) const;
    QRectF closeRect(int index) const;
    QRectF plusRect() const;
    int tabAt(const QPointF &position) const;

    QStringList m_titles;
    int m_current = 0;
    bool m_active = false;
    int m_hovered = -1;
    bool m_hoverClose = false;
    bool m_hoverPlus = false;
    int m_pressed = -1;
    bool m_dragging = false;
    double m_pressedX = 0;
    double m_dragX = 0;
};
