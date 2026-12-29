#pragma once

#include "commands.h"
#include "listing.h"
#include "pane.h"
#include "places.h"
#include "settings_window.h"
#include "store.h"
#include "toolbar.h"
#include "visits.h"

#include <QWidget>

/// The window: places at the left, the toolbar, and two panes. It knows all commands.
class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(Store &store, QWidget *parent = nullptr);

    /// Shows what was open last time, or the given folders.
    void start(const QByteArray &left, const QByteArray &right);

    Pane *pane(int index) const { return m_panes.at(static_cast<size_t>(index)); }
    Pane *active() const { return pane(m_active); }
    Pane *other() const { return pane(1 - m_active); }
    FileList *list() const { return active()->list(); }
    QLineEdit *filter() const { return m_toolbar->filter(); }
    Commands &commands() { return m_commands; }
    Toolbar *toolbar() const { return m_toolbar; }

    void activate(int index);
    void setOnePane(bool one);
    /// The share of the left pane, from 0 to 1.
    void setSplit(double share);
    void setZoom(int percent);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /// What is below the pointer between the cards and at the border of the window.
    enum class Grip { None, Split, PlacesWidth, Border };

    void addCommands();
    void addFileCommands();
    void addNavigationCommands();
    void addMarkCommands();
    void addViewCommands();
    void connectPane(int index);
    void place();
    Grip gripAt(const QPoint &position, Qt::Edges *edges = nullptr) const;
    void updateFolder();
    void updateFilterCount();
    void rememberFolder(const QByteArray &folder);
    void saveState();
    void applySettings();
    void openFile(const QByteArray &path);
    void openPath(const QByteArray &path);
    void editFile(const QByteArray &path);
    void showQuickView();

    void showEntryMenu(const QPoint &at, bool onEntry);
    void showColumnMenu(const QPoint &at);
    void showPathMenu(const QByteArray &path, const QPoint &at);
    void showTabMenu(int index, const QPoint &at);
    void showMarksMenu(const QPoint &at);
    void showPlaceMenu(const QByteArray &folder, int favorite, const QPoint &at);
    void showTitleMenu(const QPoint &at);
    void showAppMenu();
    void showSettings(SettingsWindow::Page page);
    void showPalette();
    void showGoTo();
    void askForPattern(bool mark);
    void copyText(const QString &text);

    Store &m_store;
    Commands m_commands;
    Visits m_visits;
    QWidget *m_placesCard;
    Places *m_places;
    Toolbar *m_toolbar;
    std::array<Pane *, 2> m_panes;
    int m_active = 0;
    bool m_onePane = false;
    double m_split = 0.5;
    int m_placesWidth = 250;
    QList<QByteArray> m_recent;
    Grip m_grip = Grip::None;
    bool m_started = false;
};
