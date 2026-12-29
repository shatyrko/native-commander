#pragma once

#include "icons.h"
#include "store.h"

#include <QAbstractScrollArea>
#include <QSet>
#include <QTimer>
#include <optional>

/// The panel at the left: the file system, favorite folders, disks and the last folders.
class Places : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit Places(Store &store, QWidget *parent = nullptr);

    void setCurrent(const QByteArray &folder);
    void setRecent(const QList<QByteArray> &folders);
    /// Reads the favorites from the settings again.
    void rebuild();
    void addFavorite(const QByteArray &folder);

    struct Disk {
        QByteArray path;
        QString name;
        quint64 free = 0;
        quint64 total = 0;
        bool removable = false;

        bool operator==(const Disk &) const = default;
    };
    /// Shows these disks and never asks the system again, for tests and pictures.
    void setDisks(const QList<Disk> &disks);
    void askForDisks();
    /// The disk that can be taken out and has this folder.
    std::optional<Disk> removableWith(const QByteArray &folder) const;
    /// The one that the keys are on, if they are here.
    std::optional<Disk> removableWithKeys() const;
    bool hasRemovable() const;
    /// If there is only one that can be taken out.
    std::optional<Disk> onlyRemovable() const;
    /// Its line says that it is on its way out.
    void setEjecting(const QByteArray &disk, bool ejecting);
    /// Where its button is in the viewport.
    QRect ejectRectOf(const QByteArray &disk) const;

    /// Everything in it, for the menu of the button that stands for this panel.
    struct Entry {
        QString title;
        QByteArray path;
        Icon icon;
        QString section; ///< Set for the first entry of a section.
    };
    QList<Entry> entries() const;

    /// Moves the keys here; Esc gives them back.
    void takeKeys();

signals:
    void folderWanted(const QByteArray &folder);
    void menuWanted(const QByteArray &folder, int favorite, const QPoint &globalPosition);
    void keysReturned();
    void ejectWanted(const QByteArray &disk);
    void dropped(const QList<QByteArray> &paths, const QByteArray &folder, Qt::DropAction action);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Line {
        enum class Kind { Section, Place, Gap } kind = Kind::Gap;
        QString title;
        QString note;
        QByteArray path;
        Icon icon = Icon::None;
        double used = -1; ///< Of a disk, from 0 to 1.
        bool removable = false;
        bool leaving = false;
        int favorite = -1;
        int top = 0;
        int height = 0;
    };
    static QList<Disk> readDisks();
    void present(const QList<Disk> &disks);
    int lineAt(int y) const;
    /// The button of a disk that can be taken out, in the viewport.
    QRect ejectRect(const Line &line) const;
    bool isOnEject(const QPoint &at) const;
    void updateScrollBar();
    void setHover(int line);
    void moveKeys(int by);

    Store &m_store;
    QList<Line> m_lines;
    QList<Disk> m_disks;
    QList<QByteArray> m_recent;
    QByteArray m_current;
    QSet<QByteArray> m_leaving;
    int m_hovered = -1;
    bool m_overEject = false;
    bool m_ejectPressed = false;
    int m_pressed = -1;
    int m_keyLine = -1;
    int m_dropLine = -1;
    bool m_asking = false;
    bool m_isFixed = false;
    QTimer m_diskTimer;
};
