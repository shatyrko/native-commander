#pragma once

#include <QImage>
#include <QWidget>

/// A picture that fits its place, can be made larger and moved.
class PictureView : public QWidget {
    Q_OBJECT

public:
    explicit PictureView(QWidget *parent = nullptr);

    /// `whole` is the size in the file; the picture may be a smaller copy of it.
    void setPicture(const QImage &picture, const QSize &whole);
    /// The same picture with every pixel; the place and the size stay.
    void setWholePicture(const QImage &picture);
    void zoom(double factor);
    void resetZoom();
    /// Of the real size, as a person reads it.
    int percent() const;

signals:
    void zoomed();
    /// The small copy is not sharp enough any more.
    void wholeWanted();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    double fitting() const;
    double scale() const { return m_scale > 0 ? m_scale : fitting(); }
    void zoomAt(double factor, const QPointF &point);
    void keepInside();
    QRectF target() const;

    QImage m_picture;
    QPixmap m_drawn; ///< The picture in the size of the screen, made once.
    QSize m_whole;
    double m_scale = 0; ///< Pixels of the window for one of the picture; 0 fits it.
    QPointF m_shift;
    QPointF m_grabbedAt;
    bool m_grabbed = false;
};
