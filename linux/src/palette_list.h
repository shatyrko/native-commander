#pragma once

#include "palette.h"

#include <QAbstractScrollArea>

class PaletteList : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit PaletteList(QWidget *parent);

    void setFound(QList<Found> found);
    void move(int by);
    const Found *current() const;
    const QList<Found> &all() const { return m_found; }
    int line() const { return m_current; }
    int wantedHeight(int most) const;

signals:
    void chosen();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    int lineAt(int y) const;
    void updateScrollBar();

    QList<Found> m_found;
    int m_current = 0;
    QPoint m_lastPointer;
};
