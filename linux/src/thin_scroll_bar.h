#pragma once

#include <QAbstractScrollArea>
#include <QTimer>
#include <QVariantAnimation>

/// A thin scroll bar on top of the contents. It can be seen while something scrolls or the pointer
/// is on it, and takes no room.
class ThinScrollBar : public QWidget {
    Q_OBJECT

public:
    explicit ThinScrollBar(QAbstractScrollArea *area);

    /// Shows it for a moment.
    void flash();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void place();
    QRectF thumb() const;
    void scrollTo(double thumbTop);

    QAbstractScrollArea *m_area;
    QTimer m_hide;
    QVariantAnimation m_fade;
    double m_strength = 0;
    bool m_over = false;
    double m_grabbed = -1; ///< Where the thumb was taken; negative while it is not.
};
