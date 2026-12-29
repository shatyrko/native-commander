#pragma once

#include "file_info.h"
#include "file_list.h"

#include <QElapsedTimer>
#include <QTimer>

#include <optional>

/// What stands beside the list of a pane in the view "Columns": the folders above to its left, and to
/// its right what is under the cursor, a folder or a file. The list itself stays the one of the
/// pane, so everything works in it as ever; the others only show, and a click in one of them takes
/// the pane there.
class Columns : public QObject {
    Q_OBJECT

public:
    /// `pane` is the parent of the lists.
    Columns(FileList *list, QWidget *pane);

    void setOn(bool on);
    bool isOn() const { return m_on; }
    /// Puts the list of the pane and all others into this part of the pane.
    void place(const QRect &area);

    /// Before the list gets another folder: what it shows now may become the column beside it.
    void leave();
    /// The list shows another folder.
    void arrive();
    /// This folder has changed on the disk.
    void readAgain(const QByteArray &folder);
    /// The folders that are shown beside the one of the pane.
    QSet<QByteArray> folders() const;
    /// Takes over the colours, the order and the rest from the list of the pane.
    void updateLooks();
    /// Where the lines between the columns are.
    const QList<int> &borders() const { return m_borders; }

    /// The columns to the left, from the outermost, and the one to the right; for tests.
    QList<FileList *> above() const;
    FileList *below() const { return m_below.list->isHidden() ? nullptr : m_below.list; }
    FileInfo *info() const { return m_info; }

signals:
    /// Somebody chose something in another column.
    void folderWanted(const QByteArray &folder, const QByteArray &cursor);
    void dropped(const QList<QByteArray> &paths, const QByteArray &folder, Qt::DropAction action);
    /// Other folders are shown now.
    void foldersChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Side {
        FileList *list = nullptr;
        QByteArray folder; ///< What it shows or will show soon; empty if it is not used.
        QByteArray cursor;
        int request = 0;
    };
    struct Kept {
        std::shared_ptr<Listing> listing;
        int scroll = 0;
    };

    Side newSide();
    void show(Side &side, const QByteArray &folder, const QByteArray &cursor);
    void read(const QByteArray &folder, FileList *list, int request);
    void present(Side &side, std::shared_ptr<Listing> listing, int scroll);
    void updateLooksOf(FileList *list);
    void lookBelow();
    void arrange();

    FileList *m_list;
    QWidget *m_pane;
    bool m_on = false;
    QRect m_area;
    QList<int> m_borders;

    QList<Side> m_above; ///< From the outermost; only those with a folder are used.
    Side m_below;
    FileInfo *m_info;
    /// What was shown a moment ago, so that nothing flickers while a folder is read again.
    QHash<QByteArray, Kept> m_kept;

    QTimer m_wait;
    QTimer m_slow;
    QElapsedTimer m_moved;
};
