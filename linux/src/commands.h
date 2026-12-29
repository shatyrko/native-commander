#pragma once

#include "icons.h"

#include <QAction>
#include <QKeySequence>
#include <QMap>
#include <QObject>

#include <functional>

/// Everything the program can do on a key press. The menus, the buttons, the palette and the page
/// of the keys all come from this list, so nothing can be reached in only one way.
struct Command {
    QString id;
    QString group;
    QString title;
    Icon icon = Icon::None;
    QList<QKeySequence> usualKeys;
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
    /// What differs from the usual keys, for the settings file.
    QMap<QString, QStringList> changedKeys() const;
    void setChangedKeys(const QMap<QString, QStringList> &keys);

    /// The title and the keys, for the tip of a button.
    static QString tip(const Command &command);

signals:
    void keysChanged();
    /// A key was pressed for something that is not possible now.
    void refused(const QString &reason);

private:
    void start(const Command &command);

    QWidget *m_window;
    QList<Command *> m_all;
    QMap<QString, Command *> m_byId;
};

QString keyText(const QKeySequence &keys);
