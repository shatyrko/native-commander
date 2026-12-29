#pragma once

#include "file_panel.h"

#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>

class FileList;

/// A big view of the file under the cursor, on top of the panes. The arrows go to the next file,
/// and the cursor of the pane goes with them. It deletes itself.
class QuickView : public QWidget {
    Q_OBJECT

public:
    QuickView(QWidget *window, FileList *list);
    ~QuickView() override;

    void open();
    void done();

    const Preview *shown() const { return m_panel->view()->shown(); }
    FilePanel *panel() const { return m_panel; }

signals:
    void openWanted(const QByteArray &path);
    void editWanted(const QByteArray &path);
    void unlockWanted(const QByteArray &path);
    void closed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void go(int by, bool repeated);
    void look();
    void presented();
    void nameIt();
    void openIt();
    void place();
    QRect cardRect() const;
    void setWide(bool wide);
    void move(bool opening);

    QWidget *m_window;
    QPointer<FileList> m_list;
    QPointer<QWidget> m_before;
    int m_direction = 1;
    QTimer m_wait;
    QByteArray m_path;

    QWidget *m_card;
    FilePanel *m_panel;
    IconButton *m_wideButton;

    bool m_wide = false;
    QPoint m_moved;
    QPoint m_grabbedAt;
    bool m_grabbed = false;
    bool m_opened = false;
    bool m_closing = false;

    QVariantAnimation m_motion;
    QPixmap m_moving;
    QRect m_from;
};
