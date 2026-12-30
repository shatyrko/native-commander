#pragma once

#include "archives.h"
#include "arrangement.h"
#include "commands.h"
#include "conversion.h"
#include "file_work.h"
#include "listing.h"
#include "operations.h"
#include "pane.h"
#include "pdf_dialog.h"
#include "places.h"
#include "settings_window.h"
#include "share.h"
#include "store.h"
#include "toolbar.h"
#include "visits.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

class EjectDialog;
class FileInfo;
class FilePanel;
class FilesOutside;
class JobBar;
class JobPanel;
class Notice;
class QuickView;
class SideCard;
class Shelf;
class ShelfEdge;
class ShelfPanel;
class ShelfPeek;
class ShelfView;
class TerminalPanel;
class ViewedFiles;

/// The window: places at the left, the toolbar, and two panes. It knows all commands.
class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(Store &store, QWidget *parent = nullptr);
    ~MainWindow() override;

    /// Shows what was open last time, or the given folders.
    void start(const QByteArray &left, const QByteArray &right);

    Pane *pane(int index) const { return m_panes.at(index); }
    int paneCount() const { return static_cast<int>(m_panes.size()); }
    Pane *active() const { return pane(m_active); }
    /// Where files go from the active pane: the one that was active before it. With a single pane
    /// that is the pane itself.
    Pane *other() const { return pane(m_destination); }
    FileList *list() const { return active()->list(); }
    QLineEdit *filter() const { return m_toolbar->filter(); }
    Commands &commands() { return m_commands; }
    Toolbar *toolbar() const { return m_toolbar; }
    Operations &operations() { return m_operations; }
    Notice *notice() const { return m_notice; }

    void activate(int index);
    void setOnePane(bool one);
    const Arrangement &arrangement() const { return m_arrangement; }
    /// Starts a new view with panes that stand like this, all in the home folder. The old view can
    /// be brought back.
    void startView(const Arrangement &arrangement);
    void addPane();
    void removePane(int index);
    void setDestination(int index);
    /// Panes, their places and folders. With only one tab for each pane, for a workspace.
    QJsonObject view(bool allTabs = true) const;
    void showView(const QJsonObject &view);
    void setZoom(int percent);
    /// Shows the file under the cursor in place of the destination.
    void setPreviewShown(bool shown);
    bool isPreviewShown() const { return m_previewShown; }
    FilePanel *preview() const { return m_preview; }
    FileInfo *inspector() const { return m_inspector; }
    TerminalPanel *terminal() const { return m_terminal; }
    bool isTerminalShown() const { return m_terminalShown; }
    Shelf *shelf() const { return m_shelf; }
    ShelfPanel *shelfPanel() const { return m_shelfPanel; }
    ShelfPeek *shelfPeek() const { return m_shelfPeek; }
    Places *places() const { return m_places; }
    /// Stores everything on a disk and lets go of it. If it is in use, a dialog says by whom.
    void eject(const QByteArray &mounted);
    /// Which set of keys a person knows.
    void askForKeys();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /// What is below the pointer between the cards and at the border of the window.
    enum class Grip {
        None,
        Panes,
        PlacesWidth,
        InspectorWidth,
        ShelfWidth,
        TerminalHeight,
        Border
    };

    void addCommands();
    void addFileCommands();
    void addOperationCommands();
    void addDiskCommands();
    void tryToEject(const QByteArray &mounted, const QString &name);
    void ejected(const QByteArray &mounted, const QString &name);

    void addServerCommands();
    void compareFolders();
    /// `problem` is why the last try did not work.
    void askForServer(const Server &server, const QString &problem);
    void keepServer(const Server &server);
    void serversChanged();
    void goToServer(const QString &address);
    void connectServer(const Server &server);
    void stopConnecting(const QString &address);
    void disconnectServer(const QByteArray &root, const QString &name, bool force);
    void showServerMenu(const QString &address, const QPoint &at);

    void addNavigationCommands();
    void addMarkCommands();
    void addViewCommands();
    void connectPane(Pane *pane);
    void setUpBeside();
    void followCursor();
    void lookBeside();
    void editHere();
    void setPaneCount(int count);
    void updateDestination();
    void walkInStep(const Pane *leader, const QByteArray &from, const QByteArray &to);
    void showLayouts();
    void askForWorkspaceName(int index);
    void place();
    Grip gripAt(const QPoint &position, Qt::Edges *edges = nullptr,
                Arrangement::Border *between = nullptr) const;
    void updateFolder();
    void updateFilterCount();
    void rememberFolder(const QByteArray &folder);
    void saveState();
    void applySettings();
    void openFile(const QByteArray &path);
    void openPath(const QByteArray &path);
    void editFile(const QByteArray &path);
    QuickView *showQuickView(std::unique_ptr<ViewedFiles> files);
    void goTo(const QByteArray &path);

    void addShelfCommands();
    void setUpShelf();
    void connectShelf(ShelfView *view);
    void setShelfShown(bool shown);
    void addToShelf(const QList<QByteArray> &paths);
    void putOnShelf(const QList<QByteArray> &paths);
    void removeFromShelf(const QList<QByteArray> &paths);
    void shelfEmptied(int count);
    void openFromShelf(const QByteArray &path);
    QList<QByteArray> openFolders() const;
    QString sectionName(int section) const;
    void showWhereTo(bool move, const QWidget *button);
    void showShelfItemMenu(ShelfView *view, const QPoint &at);
    void showSectionMenu(int section, const QPoint &at);
    void showShelfMenu(const QPoint &at);
    void askForSection(int section);

    void addTerminalCommands();
    void setUpTerminal();
    QByteArray folderForTerminal() const;
    void setTerminalShown(bool shown, bool begin = true);
    void setTerminalLarge(bool large);
    void moveTerminal(const QVariant &away);
    void goInTerminal();
    bool askAboutTerminals();

    void addDocumentCommands();
    QList<QByteArray> chosenFiles() const;
    void lookForVaults();
    void convertToMarkdown(const QList<QByteArray> &files);
    void copyTextOf(const QList<QByteArray> &files);
    void sendToObsidian(const QList<QByteArray> &paths);
    void tellAboutNotes(const QList<Conversion::Outcome> &done, const QString &text);

    void addConvertCommands();
    void convertPictures(const QList<QByteArray> &files);
    void showChecksums(const QList<QByteArray> &files);
    void openPdfPages(const QList<QByteArray> &files);
    void openPdfShrink(const QList<QByteArray> &files);
    /// Opens them in the background and says what cannot be read. `then` runs if there are some.
    void openPdfFiles(const QList<QByteArray> &files, PdfOpening::Keeps keeps,
                      std::function<void(const PdfFiles &files, const QStringList &problems)> then);
    /// The contents of a new file, or nothing with a problem. Runs on another thread.
    using MakesPdf = std::function<QByteArray(const Archives::GoOn &goOn, QString &problem)>;
    static FileWork::Task pdfTask(const QByteArray &folder, const QString &stem, MakesPdf make);
    void makePdfFiles(const QString &title, const QList<FileWork::Task> &tasks, int atOnce = 4);
    /// Where new files go: the folder of the old ones and that of the other pane. Empty if nothing
    /// can be written there. If both are, it tells the person.
    std::pair<QByteArray, QByteArray> placesForNew(const QList<QByteArray> &files);
    void tellAboutMade(const QList<Made> &made, const QByteArray &before);

    void addShareCommands();
    void showOpenWith(const QList<QByteArray> &files);
    void openWith(const App &app, const QList<QByteArray> &files, bool always);
    void showShare();
    void sendTo(const Receiver &receiver, const QList<QByteArray> &paths);

    void addArchiveCommands();
    QList<QByteArray> chosenArchives() const;
    QByteArray folderForCopies() const;
    void createArchive();
    void archiveMade(const Operations::Job &job);
    void unlock(const QByteArray &path, std::function<void()> unlocked);
    void watchOutside(const FilesOutside *files);
    void withFile(const QByteArray &path, std::function<void(const QByteArray &)> run);

    void connectOperations();
    void transfer(Operations::Transfer kind, const QList<QByteArray> &sources,
                  const QByteArray &destination, bool ask);
    void startQuietly(Operations::Transfer kind, const QList<QByteArray> &sources,
                      const QByteArray &destination);
    void transferStarted(const QList<QByteArray> &sources, bool moves = false);
    void filesDropped(const QList<QByteArray> &paths, const QByteArray &folder,
                      Qt::DropAction action);
    void putOnClipboard(const QList<QByteArray> &paths, bool cut, bool packed = false);
    void paste();
    void pasteContents(const QByteArray &folder);
    void rename(Pane *pane, const QByteArray &path, const QString &newName);
    void askForNewFolder(Pane *pane);
    void askForNewFile();
    void trash(const QList<QByteArray> &paths);
    void askToRemove(const QList<QByteArray> &paths);
    void showJobs();
    void answerJob(quint64 job);
    void operationsChanged();
    void updateExpected();
    void jobFinished(const Operations::Job &job);
    void markFailed(const QList<QByteArray> &paths);
    bool mayQuit();

    void showEntryMenu(const QPoint &at, bool onEntry);
    void showColumnMenu(const QPoint &at);
    void showPathMenu(const QByteArray &path, const QPoint &at);
    void showTabMenu(int index, const QPoint &at);
    void showMarksMenu(const QPoint &at);
    void showPlaceMenu(const QByteArray &folder, int favorite, const QPoint &at);
    void showTitleMenu(const QPoint &at);
    void showPlacesMenu();
    void showAppMenu();
    void showToolbarMenu(const QString &item, const QPoint &at);
    void showSettings(SettingsWindow::Page page);
    void showPalette();
    void showGoTo();
    void askForPattern(bool mark);
    void copyText(const QString &text);

    Store &m_store;
    Operations m_operations;
    Commands m_commands;
    Visits m_visits;
    SideCard *m_placesCard;
    Places *m_places;
    /// The disks that are on their way out.
    QSet<QByteArray> m_ejecting;
    QPointer<EjectDialog> m_ejectDialog;
    /// The servers that are being connected, by address.
    QHash<QString, ServerConnection *> m_connections;
    Toolbar *m_toolbar;
    QList<Pane *> m_panes;
    Arrangement m_arrangement;
    SideCard *m_inspectorCard = nullptr;
    FileInfo *m_inspector = nullptr;
    SideCard *m_previewCard = nullptr;
    FilePanel *m_preview = nullptr;
    bool m_previewShown = false;
    Shelf *m_shelf = nullptr;
    SideCard *m_shelfCard = nullptr;
    ShelfPanel *m_shelfPanel = nullptr;
    ShelfPeek *m_shelfPeek = nullptr;
    ShelfEdge *m_shelfEdge = nullptr;
    int m_shelfWidth = 270;
    SideCard *m_terminalCard = nullptr;
    TerminalPanel *m_terminal = nullptr;
    bool m_terminalShown = false;
    bool m_terminalLarge = false;
    int m_terminalHeight = 260;
    QRect m_terminalPlace;
    QVariantAnimation m_terminalMotion;
    QTimer m_follow;
    QElapsedTimer m_cursorMoved;
    JobBar *m_jobBar;
    Notice *m_notice;
    QPointer<JobPanel> m_jobPanel;
    int m_active = 0;
    int m_destination = 1;
    bool m_onePane = false;
    bool m_inStep = false;
    /// What was shown before the last change of the whole view.
    QJsonObject m_viewBefore;
    int m_placesWidth = 250;
    int m_inspectorWidth = 290;
    QList<QByteArray> m_recent;
    Grip m_grip = Grip::None;
    Arrangement::Border m_border;
    QRect m_panesArea;
    bool m_started = false;
    bool m_canUndo = false;
    bool m_canRedo = false;
    bool m_quitAnyway = false;
    /// Where the cursor was when a new archive was begun.
    QHash<Operations::JobId, std::pair<QPointer<Pane>, QByteArray>> m_packing;
    bool m_hasVaults = false;
    /// A file that is being unpacked for another program; empty if there is none.
    Archives::GoOn m_takingOut;
    /// What happens with an archive that was made only to be sent.
    QHash<Operations::JobId, std::function<void(const QByteArray &)>> m_afterPacking;
    /// The old and the new path of every rename that is under way.
    QHash<Operations::JobId, std::pair<QByteArray, QByteArray>> m_renames;
};
