#pragma once

#include <QWidget>

/// The card of a panel beside the panes. What is put into it fills it.
class SideCard : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
};
