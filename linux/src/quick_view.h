#pragma once

#include "file_panel.h"

#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>

#include <memory>

class FileList;
class ShelfView;

/// The files that Quick View goes through, one of which is the current one.
class ViewedFiles {
public:
    virtual ~ViewedFiles() = default;
    /// Empty if there is no current file.
    virtual QByteArray path() const = 0;
    /// Which one it is, for example "3 of 12".
    virtual QString position() const = 0;
    virtual bool go(int by) = 0;
    /// Whether these are the files of a pane, which goes along to other folders.
    virtual bool isPane() const = 0;
    /// The next file in this direction, if it is quick to read.
    virtual QByteArray beside(int direction) const = 0;
    /// The icon of the current file in the coordinates of the window.
    virtual QRect icon(const QWidget *window) const = 0;
};

std::unique_ptr<ViewedFiles> viewedIn(FileList *list);
std::unique_ptr<ViewedFiles> viewedIn(ShelfView *view);

/// A big view of the file under the cursor, on top of the panes. The arrows go to the next file,
/// and the cursor of the pane goes with them. It deletes itself.
class QuickView : public QWidget {
    Q_OBJECT

public:
    QuickView(QWidget *window, std::unique_ptr<ViewedFiles> files);
    ~QuickView() override;

    void open();
    void done();
    /// Shows the current file if another one was shown.
    void catchUp();
    bool followsPane() const { return m_files->isPane(); }

    const Preview *shown() const { return m_panel->view()->shown(); }
    FilePanel *panel() const { return m_panel; }

signals:
    void openWanted(const QByteArray &path);
    void editWanted(const QByteArray &path);
    void unlockWanted(const QByteArray &path);
    /// Something inside of a folder, or the folder around the current file.
    void pathWanted(const QByteArray &path);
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
    void updateHint();
    void openIt();
    void place();
    QRect cardRect() const;
    void setWide(bool wide);
    void move(bool opening);

    QWidget *m_window;
    std::unique_ptr<ViewedFiles> m_files;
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
    bool m_going = false;
    bool m_opened = false;
    bool m_closing = false;

    QVariantAnimation m_motion;
    QPixmap m_moving;
    QRect m_from;
};
