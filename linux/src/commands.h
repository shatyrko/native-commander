#pragma once

#include "icons.h"

#include <QAction>
#include <QKeySequence>
#include <QMap>
#include <QObject>

#include <functional>

/// Which keys the commands have until a person changes them.
enum class KeySet {
    Commander, ///< As in Total Commander and Midnight Commander: F5 copies, F6 moves.
    Desktop,   ///< As in the file managers of GNOME and KDE: F5 refreshes, F3 adds a pane.
};

/// Everything the program can do on a key press. The menus, the buttons, the palette and the page
/// of the keys all come from this list, so nothing can be reached in only one way.
struct Command {
    QString id;
    QString group;
    QString title;
    Icon icon = Icon::None;
    QList<QKeySequence> usualKeys; ///< In the set that is used now.
    QList<QKeySequence> commanderKeys;
    QString fixedKey; ///< A key of the list itself, which cannot be changed; only shown.
    std::function<void()> run;
    std::function<bool()> possible; ///< Empty if it always is.
    /// Why it is not possible now, where a person may wonder; may be empty.
    std::function<QString()> reason;
    std::function<bool()> on; ///< For something that can be on or off.
    QAction *action = nullptr;

    bool isPossible() const { return !possible || possible(); }
    bool isOn() const { return on && on(); }
    QList<QKeySequence> keys() const { return action->shortcuts(); }
    /// The first key as a person reads it: "Ctrl+Shift+P".
    QString keyText() const;
};

class Commands : public QObject {
    Q_OBJECT

public:
    /// The keys work while `window` is the active window.
    explicit Commands(QWidget *window);

    /// `keys` are separated by spaces, for example "F2 Shift+F6".
    Command &add(const QString &id, const QString &group, const QString &title, Icon icon,
                 const QString &keys, std::function<void()> run);

    Command *find(const QString &id) const;
    const QList<Command *> &all() const { return m_all; }
    void run(const QString &id);

    /// Gives a command other keys. Whoever had one of them loses it.
    void setKeys(const QString &id, const QList<QKeySequence> &keys);
    Command *ownerOf(const QKeySequence &keys) const;
    void resetKeys();
    /// Keys that the person has changed stay as they are.
    void useSet(KeySet set);
    KeySet set() const { return m_set; }
    /// What differs from the usual keys, for the settings file.
    QMap<QString, QStringList> changedKeys() const;
    void setChangedKeys(const QMap<QString, QStringList> &keys);

    /// The title and the keys, for the tip of a button.
    static QString tip(const Command &command);
    /// The key of a command that shows best what a set is like: one that the other set has not.
    static QString tellingKeyText(const Command &command, KeySet set);

signals:
    void keysChanged();
    /// A key was pressed for something that is not possible now.
    void refused(const QString &reason);

private:
    void start(const Command &command);
    void takeAway(const QList<QKeySequence> &keys, const Command *taker);

    QWidget *m_window;
    KeySet m_set = KeySet::Commander;
    QList<Command *> m_all;
    QMap<QString, Command *> m_byId;
};

QString keyText(const QKeySequence &keys);
