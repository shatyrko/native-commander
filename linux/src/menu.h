#pragma once

#include "commands.h"

#include <QMenu>

/// A menu in the look of the program. Typing letters leaves only the entries that contain them,
/// and brings those of the menus in it, too.
class Menu : public QMenu {
    Q_OBJECT

public:
    /// `header` stands above the entries, for example the name of the file.
    explicit Menu(QWidget *parent, const QString &header = {}, const QString &note = {});

    /// A command that is not possible now is left out, or shown pale if `always`.
    QAction *addCommand(const Command *command, bool always = false);
    QAction *addEntry(const QString &title, Icon icon, std::function<void()> run,
                      const QString &keys = {});
    Menu *addSubmenu(const QString &title, Icon icon);
    /// The possible ones in a menu of their own; a single one without it.
    void addCommands(const QString &title, Icon icon, const QList<const Command *> &commands);
    static void setDanger(QAction *action);
    static void setIcon(QAction *action, Icon icon);

    /// Opens at a place of the screen and returns at once. It deletes itself when it is closed.
    void openAt(const QPoint &globalPosition);
    /// Opens below a button.
    void openBelow(const QWidget *button);

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void applySearch(const QString &text);

    QAction *m_top = nullptr;
    QString m_header;
    QString m_note;
    QString m_search;
    QList<QAction *> m_hiddenBySearch;
    /// Stand for entries of the menus in this one.
    QList<QAction *> m_broughtBySearch;
};
