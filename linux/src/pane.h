#pragma once

#include "file_list.h"
#include "folder_watcher.h"
#include "search.h"

#include <QJsonObject>
#include <QTimer>
#include <QWidget>

class Columns;
class FolderDigest;
class PathBar;
class SearchBar;
class TabStrip;

/// One side of the window: tabs, the path, how much is marked, and the list.
class Pane : public QWidget {
    Q_OBJECT

public:
    explicit Pane(QWidget *parent = nullptr);
    ~Pane() override;

    FileList *list() const { return m_list; }
    Columns *columns() const { return m_columns; }
    /// After the settings of the list were changed.
    void looksChanged();
    const QByteArray &folder() const { return tab().folder; }
    /// The archive that the list shows a folder of; empty for a folder of the disk.
    QByteArray archive() const;
    bool isReading() const { return m_reading; }
    double readMilliseconds() const { return m_readMilliseconds; }

    /// Shows a folder in the current tab. The cursor goes to the entry with this name.
    void open(const QByteArray &folder, const QByteArray &cursor = {});
    /// Opens the folder of a file and puts the cursor on it.
    void reveal(const QByteArray &path);
    void reread();
    /// Counts how large the selected folders are, or all if none is selected.
    void countSizes();
    bool canCountSizes() const;
    /// Whether that happens in every folder without asking.
    void setSizesCounted(bool always);
    /// Whether the README of a small folder stands below its files.
    void setReadmeShown(bool shown);
    /// Puts the cursor on this entry as soon as it can be seen.
    void expectCursor(const QByteArray &path);

    void goUp();
    void goBack();
    void goForward();
    bool canGoBack() const { return !tab().back.isEmpty(); }
    bool canGoForward() const { return !tab().forward.isEmpty(); }
    void editPath();

    /// Opens the search bar, or goes back into it. `name` is put into the field for the name.
    void startSearch(bool contents, const QString &name = {});
    /// All files in the folder and below it as one list, or back to the folder.
    void toggleFlat();
    bool isFlat() const { return tab().search && tab().search->query().isFlat(); }
    /// Back to the folder in which the search was started.
    void closeSearch();
    /// Whether the search bar is open; it may still be empty.
    bool isSearching() const { return tab().searching; }
    /// Whether the list shows what a search has found and not a folder.
    bool showsFound() const { return tab().search != nullptr; }
    SearchBar *searchBar() const { return m_searchBar; }
    /// Files may have gone or come back since the search.
    void lookAgain();
    /// A file or folder has another name now.
    void renamed(const QByteArray &from, const QByteArray &to);

    void newTab(const QByteArray &folder, bool goThere = true);
    void closeTab(int index = -1);
    /// A disk is not there any more: every tab that shows something of it goes home.
    void leaveDisk(const QByteArray &mounted);
    /// Servers have come or gone, or have other names.
    void showNames();
    void closeOtherTabs(int index);
    void reopenTab();
    bool canReopenTab() const { return !m_closed.isEmpty(); }
    void nextTab(int by);
    int tabCount() const { return static_cast<int>(m_tabs.size()); }
    QByteArray tabFolder(int index) const { return m_tabs.at(index).folder; }
    void setTabStripAlways(bool always);
    /// Whether Enter opens an archive like a folder, and not in its program.
    void setArchivesOpened(bool opened) { m_archivesOpened = opened; }

    /// How the files of the current tab are shown.
    void setView(FileList::View view);
    FileList::View view() const { return tab().view; }

    void setActive(bool active);
    bool isActive() const { return m_active; }
    /// Whether files go here from the active pane. It is shown when that is not obvious.
    void setDestination(bool destination);
    /// The keys go to something that is no pane, for example the terminal.
    void setKeysElsewhere(bool elsewhere);
    bool isDestination() const { return m_destination; }
    /// Colours the ground lightly; an invalid colour takes that away.
    void setTint(const QColor &tint);
    const QColor &tint() const { return m_tint; }

    /// With only the current tab, for a workspace.
    QJsonObject state(bool allTabs = true) const;
    void restore(const QJsonObject &state, const QByteArray &otherwise);

signals:
    /// `error` is empty if the folder was read.
    void opened(const QString &error);
    void folderChanged();
    /// The person went from one folder to another, but not back or forward.
    void moved(const QByteArray &from, const QByteArray &to);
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
    /// Where a person has been: a folder, or what a search has found in it.
    struct Spot {
        QByteArray folder;
        QByteArray cursor;
        std::shared_ptr<Search> search;
    };
    struct Tab {
        QByteArray folder;
        QByteArray cursor;
        int scroll = 0;
        QList<Spot> back;
        QList<Spot> forward;
        Column sort = Column::Name;
        Qt::SortOrder order = Qt::AscendingOrder;
        FileList::View view = FileList::View::List;
        bool searching = false;
        SearchQuery query;
        /// Null as long as there is nothing to look for; then the list shows the folder.
        std::shared_ptr<Search> search;
        /// The folder of the pane when the search bar was opened.
        QByteArray searchedFrom;
    };

    Tab &tab() { return m_tabs[m_current]; }
    const Tab &tab() const { return m_tabs.at(m_current); }
    Spot spot() const { return {tab().folder, m_list->cursorPath(), tab().search}; }
    static void remember(QList<Spot> &spots, const Spot &spot);
    void goTo(const Spot &spot);
    /// Shows what the current tab is about, after changing to another tab or going back.
    void arrive(const QByteArray &cursor, int scroll = -1);
    void searchIn(const QByteArray &folder);
    void runSearch();
    void presentFound(const std::shared_ptr<Listing> &listing);
    void openSearch(const SearchQuery &query);
    static QString titleOf(const Tab &tab);
    void leaveTab();
    void enterTab(int index);
    /// Gives the list the order and the view of the current tab.
    void applyTab();
    void applyView();
    void load(const QByteArray &folder, const QByteArray &cursor, int scroll = -1);
    void present(const QByteArray &folder, const Listing::Opened &result);
    void refresh(const QByteArray &folder);
    void openInside(uint32_t id);
    void folderChangedOnDisk(const QByteArray &folder);
    void watchFolders();
    void countSizesOf(const QList<QByteArray> &folders, bool otherDisks, bool far);
    void countNewSizes();
    void lookForReadme();
    void updateTabs();
    void updateCount();
    void place();
    int topHeight() const;
    void giveUpReading();
    void sayThatItReads();
    static QString reasonOf(const Listing::Opened &result, const QByteArray &folder);
    QRect countRect() const;
    QRect plusRect() const;
    QColor ground() const;

    QList<Tab> m_tabs;
    int m_current = 0;
    QList<Tab> m_closed;

    TabStrip *m_strip;
    PathBar *m_path;
    SearchBar *m_searchBar;
    FileList *m_list;
    Columns *m_columns;
    FolderWatcher m_watcher;
    QSet<QByteArray> m_changedWhileHeld;
    QSet<QByteArray> m_refreshing;
    QSet<QByteArray> m_refreshAgain;
    /// Runs while a folder is read, to say so if it takes long.
    QTimer m_slow;
    /// The folder that is read just now; reading an archive can be stopped.
    QByteArray m_beingRead;
    /// Waits for the end of a word in the search bar.
    QTimer m_typing;
    /// The search whose results are in the list now.
    std::shared_ptr<Search> m_shown;
    bool m_foundWhileHeld = false;

    bool m_active = false;
    bool m_destination = false;
    bool m_keysElsewhere = false;
    QColor m_tint;
    bool m_stripAlways = false;
    bool m_archivesOpened = true;
    bool m_sizesCounted = false;
    bool m_readmeShown = true;
    std::unique_ptr<FolderDigest> m_sizes;
    bool m_sizesAgain = false; ///< Something came while they were being counted.
    bool m_reading = false;
    double m_readMilliseconds = 0;
    /// Counts the folders that were asked for, so that a slow answer to an older one is ignored.
    int m_request = 0;
    /// Nothing was above the folder when it was read.
    bool m_wasTop = false;
    QByteArray m_wantedCursor;
    int m_wantedScroll = -1;
    QByteArray m_expectedCursor;
    QString m_count;
    QString m_countRest;
};
