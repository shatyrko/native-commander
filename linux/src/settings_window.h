#pragma once

#include "dialog.h"
#include "store.h"

class Commands;

/// Opens the window of the settings at a page. Every change works at once; `changed` tells the
/// panes.
class SettingsWindow : public Dialog {
    Q_OBJECT

public:
    enum class Page { Looks, Toolbar, Files, Questions, Terminal, Keys, About };

    SettingsWindow(QWidget *window, Store &store, Commands &commands, Page page);

signals:
    void changed();
    void reopenWanted();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void showPage(Page page);
    QWidget *looksPage();
    QWidget *toolbarPage();
    QWidget *filesPage();
    QWidget *questionsPage();
    QWidget *terminalPage();
    QWidget *keysPage();
    QWidget *aboutPage();
    void addSwitch(QBoxLayout *layout, const QString &text, const QString &note,
                   bool Settings::*value);
    void save();

    Store &m_store;
    Commands &m_commands;
    QWidget *m_tabs;
    QWidget *m_place;
    QWidget *m_page = nullptr;
    Page m_current = Page::Looks;
};
