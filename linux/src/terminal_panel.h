#pragma once

#include "controls.h"
#include "store.h"
#include "terminal_view.h"

class TabStrip;

/// The terminals below the panes: tabs, a search, and the buttons for its size.
class TerminalPanel : public QWidget {
    Q_OBJECT

public:
    TerminalPanel(const Store &store, const Commands &commands, QWidget *parent = nullptr);

    void openTab(const QByteArray &folder);
    /// Asks first if something still runs in there.
    void closeTab(int index);
    void showTab(int index);
    int tabCount() const { return static_cast<int>(m_tabs.size()); }
    int currentTab() const { return m_current; }
    TerminalView *current() const { return m_tabs.isEmpty() ? nullptr : m_tabs.at(m_current).view; }
    QStringList titles() const;

    void takeKeys();
    bool hasKeys() const;
    void startSearch();
    /// What runs in the terminals apart from the shells.
    QStringList running() const;
    void setLarge(bool large);
    void applySettings();
    /// Shells that wait in a folder of this disk go to another one, because they would keep it in
    /// use.
    void leaveDisk(const QByteArray &mounted, const QByteArray &to);

signals:
    void newTabWanted();
    void hideWanted();
    void largeWanted();
    /// The last tab is gone.
    void emptied();
    void folderWanted(const QByteArray &folder);
    void goHereWanted();
    void linkWanted(const TerminalView::Link &link);
    /// For the application of the file.
    void fileWanted(const QByteArray &path);
    void keysTaken(bool taken);

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Tab {
        TerminalView *view;
        QString title;
        QElapsedTimer age;
        QString message; ///< Why the shell is not there.
    };

    void place();
    void look();
    void updateTabs();
    void updateMessage();
    void removeTab(int index);
    void endSearch();
    void search(bool upwards);
    void showMenu(const QPoint &at, const TerminalView::Link &link);
    void showTabMenu(int index, const QPoint &at);
    TerminalChoice choice() const;

    const Store &m_store;
    const Commands &m_commands;
    QList<Tab> m_tabs;
    int m_current = 0;
    TabStrip *m_strip;
    TextField *m_text;
    Label *m_found;
    IconButton *m_up;
    IconButton *m_down;
    IconButton *m_find;
    IconButton *m_large;
    IconButton *m_hide;
    Label *m_message;
    bool m_searching = false;
    QTimer m_look; ///< What runs is asked a moment after something has changed.
};
