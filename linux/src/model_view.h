#pragma once

#include "model.h"

#include <QTimer>
#include <QWidget>

/// A model that can be turned with the mouse, moved with the right button, and made larger with the
/// wheel.
class ModelView : public QWidget {
    Q_OBJECT

public:
    explicit ModelView(QWidget *parent = nullptr);

    void setModel(std::shared_ptr<const Model> model);
    void zoom(double factor);
    /// As it was at first.
    void reset();
    /// In parts of a full turn.
    void turn(double across, double along);
    const NcView &looks() const { return m_looks; }

signals:
    void zoomed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void changeLooks();

    std::shared_ptr<const Model> m_model;
    NcView m_looks{};
    QImage m_drawn;
    /// Edges become smooth when nothing has moved for a moment.
    QTimer m_rest;
    QPointF m_last;
    Qt::MouseButton m_grabbed = Qt::NoButton;
};
