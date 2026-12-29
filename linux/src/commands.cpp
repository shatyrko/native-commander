#include "commands.h"

#include <QWidget>

#include <algorithm>

using namespace Qt::StringLiterals;

QString keyText(const QKeySequence &keys) {
    QString text = keys.toString(QKeySequence::NativeText);
    text.replace("Return"_L1, "Enter"_L1);
    text.replace("PgUp"_L1, "PageUp"_L1);
    text.replace("PgDown"_L1, "PageDown"_L1);
    text.replace("Del"_L1, "Delete"_L1);
    text.replace("Ins"_L1, "Insert"_L1);
    return text;
}

namespace {

QList<QKeySequence> keysIn(const QString &text) {
    QList<QKeySequence> keys;
    for (const QString &key : text.split(u' ', Qt::SkipEmptyParts))
        keys.append(QKeySequence(key, QKeySequence::PortableText));
    return keys;
}

/// What is different for people who come from Files (GNOME) or Dolphin (KDE). Where the two do not
/// agree, the key that is free here wins, and often both work.
const QMap<QString, QString> &desktopKeys() {
    static const QMap<QString, QString> keys{
        {u"go.refresh"_s, u"F5 Ctrl+R"_s},
        {u"go.path"_s, u"Ctrl+L F6"_s},
        {u"go.search"_s, u"Ctrl+F Ctrl+Shift+S"_s},
        {u"go.up"_s, u"Alt+Up Backspace"_s},
        {u"file.copy"_s, u"Shift+F5"_s},
        {u"file.copyHere"_s, {}},
        {u"file.move"_s, u"Shift+F6"_s},
        {u"file.rename"_s, u"F2"_s},
        {u"file.newFolder"_s, u"Ctrl+Shift+N F7"_s},
        {u"file.trash"_s, u"Del"_s},
        {u"file.delete"_s, u"Shift+Del"_s},
        {u"file.view"_s, u"Space"_s},
        {u"file.edit"_s, {}},
        {u"tab.newFromFolder"_s, u"Ctrl+Return Ctrl+Up"_s},
        {u"edit.copyName"_s, {}},
        {u"mark.opposite"_s, u"Ctrl+Shift+I Num+*"_s},
        {u"mark.pattern"_s, u"Ctrl+S Num++ Ctrl+="_s},
        {u"pane.add"_s, u"F3"_s},
        {u"terminal.toggle"_s, u"F4 Ctrl+`"_s},
        {u"view.filter"_s, u"Ctrl+I"_s},
        {u"view.places"_s, u"F9 Ctrl+B"_s},
        {u"view.grid"_s, u"Ctrl+1"_s},
        {u"view.list"_s, u"Ctrl+2"_s},
        {u"view.columns"_s, u"Ctrl+3"_s},
    };
    return keys;
}

QList<QKeySequence> usualIn(const Command &command, KeySet set) {
    const auto other = desktopKeys().constFind(command.id);
    return set == KeySet::Desktop && other != desktopKeys().constEnd() ? keysIn(*other)
                                                                       : command.commanderKeys;
}

} // namespace

QString Command::keyText() const {
    const auto keys = action->shortcuts();
    return keys.isEmpty() ? fixedKey : ::keyText(keys.constFirst());
}

Commands::Commands(QWidget *window) : QObject(window), m_window(window) {}

Command &Commands::add(const QString &id, const QString &group, const QString &title, Icon icon,
                       const QString &keys, std::function<void()> run) {
    auto *command = new Command;
    command->id = id;
    command->group = group;
    command->title = title;
    command->icon = icon;
    command->run = std::move(run);
    command->commanderKeys = keysIn(keys);
    command->usualKeys = command->commanderKeys;
    command->action = new QAction(title, this);
    command->action->setShortcuts(command->usualKeys);
    command->action->setShortcutContext(Qt::WindowShortcut);
    connect(command->action, &QAction::triggered, this, [this, command] { start(*command); });
    m_window->addAction(command->action);
    connect(this, &QObject::destroyed, [command] { delete command; });
    m_all.append(command);
    m_byId.insert(id, command);
    return *command;
}

Command *Commands::find(const QString &id) const {
    return m_byId.value(id);
}

void Commands::run(const QString &id) {
    if (const Command *command = find(id))
        start(*command);
}

void Commands::start(const Command &command) {
    if (command.isPossible()) {
        command.run();
        return;
    }
    const QString reason = command.reason ? command.reason() : QString();
    if (!reason.isEmpty())
        emit refused(reason);
}

Command *Commands::ownerOf(const QKeySequence &keys) const {
    for (Command *command : m_all)
        if (command->action->shortcuts().contains(keys))
            return command;
    return nullptr;
}

void Commands::setKeys(const QString &id, const QList<QKeySequence> &keys) {
    Command *command = find(id);
    if (!command)
        return;
    takeAway(keys, command);
    command->action->setShortcuts(keys);
    emit keysChanged();
}

/// One key can only do one thing.
void Commands::takeAway(const QList<QKeySequence> &keys, const Command *taker) {
    for (const QKeySequence &key : keys)
        for (Command *owner : std::as_const(m_all)) {
            auto left = owner->action->shortcuts();
            if (owner != taker && left.removeAll(key) > 0)
                owner->action->setShortcuts(left);
        }
}

void Commands::resetKeys() {
    for (Command *command : m_all)
        command->action->setShortcuts(command->usualKeys);
    emit keysChanged();
}

void Commands::useSet(KeySet set) {
    if (set == m_set)
        return;
    QMap<QString, QStringList> changed = changedKeys();
    // What a command only lost to another one is no wish of its own.
    for (const Command *command : std::as_const(m_all)) {
        const auto keys = command->keys();
        const auto isOwn = [&](const QKeySequence &key) {
            return command->usualKeys.contains(key);
        };
        const auto isThere = [&](const QKeySequence &key) { return ownerOf(key) != nullptr; };
        if (std::all_of(keys.begin(), keys.end(), isOwn) &&
            std::all_of(command->usualKeys.begin(), command->usualKeys.end(), isThere))
            changed.remove(command->id);
    }
    m_set = set;
    for (Command *command : std::as_const(m_all)) {
        command->usualKeys = usualIn(*command, set);
    }
    resetKeys();
    setChangedKeys(changed);
}

QMap<QString, QStringList> Commands::changedKeys() const {
    QMap<QString, QStringList> changed;
    for (const Command *command : m_all) {
        const auto keys = command->action->shortcuts();
        if (keys == command->usualKeys)
            continue;
        QStringList texts;
        for (const QKeySequence &key : keys)
            texts << key.toString(QKeySequence::PortableText);
        changed.insert(command->id, texts);
    }
    return changed;
}

void Commands::setChangedKeys(const QMap<QString, QStringList> &changed) {
    for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
        Command *command = find(it.key());
        if (!command)
            continue;
        QList<QKeySequence> keys;
        for (const QString &text : it.value())
            keys.append(QKeySequence(text, QKeySequence::PortableText));
        takeAway(keys, command);
        command->action->setShortcuts(keys);
    }
    emit keysChanged();
}

QString Commands::tellingKeyText(const Command &command, KeySet set) {
    const auto keys = usualIn(command, set);
    const auto others =
        usualIn(command, set == KeySet::Desktop ? KeySet::Commander : KeySet::Desktop);
    for (const QKeySequence &key : keys)
        if (!others.contains(key))
            return ::keyText(key);
    return keys.isEmpty() ? command.fixedKey : ::keyText(keys.constFirst());
}

QString Commands::tip(const Command &command) {
    const QString keys = command.keyText();
    return keys.isEmpty() ? command.title : command.title + "  "_L1 + keys;
}
