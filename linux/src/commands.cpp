#include "commands.h"

#include <QWidget>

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
    for (const QString &key : keys.split(u' ', Qt::SkipEmptyParts))
        command->usualKeys.append(QKeySequence(key, QKeySequence::PortableText));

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
    for (const QKeySequence &key : keys) {
        Command *owner = ownerOf(key);
        if (!owner || owner == command)
            continue;
        auto left = owner->action->shortcuts();
        left.removeAll(key);
        owner->action->setShortcuts(left);
    }
    command->action->setShortcuts(keys);
    emit keysChanged();
}

void Commands::resetKeys() {
    for (Command *command : m_all)
        command->action->setShortcuts(command->usualKeys);
    emit keysChanged();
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
        command->action->setShortcuts(keys);
    }
    emit keysChanged();
}

QString Commands::tip(const Command &command) {
    const QString keys = command.keyText();
    return keys.isEmpty() ? command.title : command.title + "  "_L1 + keys;
}
