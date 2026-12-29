#pragma once

#include "file_list.h"
#include "folder_watcher.h"

#include <QJsonObject>
#include <QTimer>
#include <QWidget>

class PathBar;
class TabStrip;

/// One side of the window: tabs, the path, how much is marked, and the list.
class Pane : public QWidget {
    Q_OBJECT

public:
    explicit Pane(QWidget *parent = nullptr);

    FileList *list() const { return m_list; }
    const QByteArray &folder() const { return tab().folder; }
    bool isReading() const { return m_reading; }
    double readMilliseconds() const { return m_readMilliseconds; }

    /// Shows a folder in the current tab. The cursor goes to the entry with this name.
    void open(const QByteArray &folder, const QByteArray &cursor = {});
    /// Opens the folder of a file and puts the cursor on it.
    void reveal(const QByteArray &path);
    void reread();
    /// Puts the cursor on this entry as soon as it can be seen.
    void expectCursor(const QByteArray &path);

    void goUp();
    void goBack();
    void goForward();
    bool canGoBack() const { return !tab().back.isEmpty(); }
    bool canGoForward() const { return !tab().forward.isEmpty(); }
    void editPath();

    void newTab(const QByteArray &folder, bool goThere = true);
    void closeTab(int index = -1);
    void closeOtherTabs(int index);
    void reopenTab();
    bool canReopenTab() const { return !m_closed.isEmpty(); }
    void nextTab(int by);
    int tabCount() const { return static_cast<int>(m_tabs.size()); }
    QByteArray tabFolder(int index) const { return m_tabs.at(index).folder; }
    void setTabStripAlways(bool always);

    void setActive(bool active);
    bool isActive() const { return m_active; }

    QJsonObject state() const;
    void restore(const QJsonObject &state, const QByteArray &otherwise);

signals:
    /// `error` is empty if the folder was read.
    void opened(const QString &error);
    void folderChanged();
    void fileActivated(const QByteArray &path);
    void activationWanted();
    void entryMenuWanted(const QPoint &globalPosition, bool onEntry);
    void columnMenuWanted(const QPoint &globalPosition);
    void pathMenuWanted(const QByteArray &path, const QPoint &globalPosition);
    void tabMenuWanted(int index, const QPoint &globalPosition);
    void marksMenuWanted(const QPoint &globalPosition);
    void stateChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    struct Tab {
        QByteArray folder;
        QByteArray cursor;
        int scroll = 0;
        QList<QByteArray> back;
        QList<QByteArray> forward;
        Column sort = Column::Name;
        Qt::SortOrder order = Qt::AscendingOrder;
    };

    Tab &tab() { return m_tabs[m_current]; }
    const Tab &tab() const { return m_tabs.at(m_current); }
    void leaveTab();
    void enterTab(int index);
    void load(const QByteArray &folder, const QByteArray &cursor, int scroll = -1);
    void present(const QByteArray &folder, const Listing::Opened &result);
    void refresh(const QByteArray &folder);
    void openInside(uint32_t id);
    void folderChangedOnDisk(const QByteArray &folder);
    void watchFolders();
    void updateTabs();
    void updateCount();
    void place();
    int topHeight() const;
    QRect countRect() const;
    QRect plusRect() const;

    QList<Tab> m_tabs;
    int m_current = 0;
    QList<Tab> m_closed;

    TabStrip *m_strip;
    PathBar *m_path;
    FileList *m_list;
    FolderWatcher m_watcher;
    QSet<QByteArray> m_changedWhileHeld;
    QSet<QByteArray> m_refreshing;
    QSet<QByteArray> m_refreshAgain;
    QTimer m_slow;

    bool m_active = false;
    bool m_stripAlways = false;
    bool m_reading = false;
    double m_readMilliseconds = 0;
    /// Counts the folders that were asked for, so that a slow answer to an older one is ignored.
    int m_request = 0;
    QByteArray m_wantedCursor;
    int m_wantedScroll = -1;
    QByteArray m_expectedCursor;
    QString m_count;
    QString m_countRest;
};
