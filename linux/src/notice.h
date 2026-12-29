#pragma once

#include <QTimer>
#include <QWidget>

#include <functional>

/// A short message above the bottom of the window that goes away by itself: "3 items are in the
/// trash", with one button. It never takes the keys, and it waits while the pointer is on it.
class Notice : public QWidget {
    Q_OBJECT

public:
    explicit Notice(QWidget *window);

    void show(const QString &text, const QString &button = {}, std::function<void()> run = {});
    /// The space below that must stay free.
    void setBottom(int bottom);
    const QString &text() const { return m_text; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void place();
    QRect buttonRect() const;

    QString m_text;
    QString m_button;
    std::function<void()> m_run;
    int m_bottom = 0;
    bool m_overButton = false;
    QTimer m_timer;
};
