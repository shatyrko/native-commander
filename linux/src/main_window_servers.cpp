/// Servers: connecting, asking for what they want to know, and letting go of them.

#include "main_window.h"

#include "dialog.h"
#include "format.h"
#include "menu.h"
#include "notice.h"
#include "places.h"
#include "server_dialogs.h"
#include "servers.h"
#include "shelf.h"
#include "terminal_panel.h"

#include <QFuture>
#include <QPromise>
#include <QThread>

using namespace Qt::StringLiterals;

void MainWindow::addServerCommands() {
    m_commands.add(u"go.server"_s, tr("Go"), tr("Connect to Server…"), Icon::Server, u"Ctrl+K"_s,
                   [this] { askForServer({}, {}); });
    connect(m_places, &Places::serverWanted, this, &MainWindow::goToServer);
    connect(m_places, &Places::serversChanged, this, [this] {
        for (Pane *pane : std::as_const(m_panes))
            pane->showNames();
        updateFolder();
    });
    connect(m_places, &Places::stopWanted, this, &MainWindow::stopConnecting);
    connect(m_places, &Places::disconnectWanted, this, [this](const QByteArray &root) {
        if (const auto state = m_places->serverWith(root))
            disconnectServer(root, nameOfServer(state->server), false);
    });
    connect(m_places, &Places::serverMenuWanted, this, &MainWindow::showServerMenu);
}

void MainWindow::askForServer(const Server &server, const QString &problem) {
    auto *dialog = new ConnectDialog(this, server, problem);
    connect(dialog, &ConnectDialog::wanted, this, [this](const Server &wanted, bool keep) {
        if (keep)
            keepServer(wanted);
        connectServer(wanted);
    });
}

void MainWindow::keepServer(const Server &server) {
    auto &servers = m_store.settings.servers;
    const auto known = std::find_if(servers.begin(), servers.end(), [&](const Server &one) {
        return one.address == server.address;
    });
    if (known == servers.end())
        servers.append(server);
    else if (!server.name.isEmpty())
        known->name = server.name;
    serversChanged();
}

void MainWindow::serversChanged() {
    m_store.save();
    m_places->askForDisks();
}

void MainWindow::goToServer(const QString &address) {
    const auto state = m_places->server(address);
    if (state && !state->start.isEmpty()) {
        setTerminalLarge(false);
        active()->open(state->start);
        return;
    }
    connectServer(state ? state->server : Server{address, {}});
}

void MainWindow::connectServer(const Server &server) {
    if (m_connections.contains(server.address))
        return;
    ServerConnection *connection = ServerSystem::the().connectTo(server.address, this);
    m_connections.insert(server.address, connection);
    m_places->setConnecting(server, true);
    const QString name = nameOfServer(server);

    // A closed dialog is a no. Its answer comes after it has closed.
    const auto noAnswer = [this, address = server.address, connection](Dialog *dialog) {
        auto answered = std::make_shared<bool>(false);
        connect(dialog, &Dialog::closed, connection, [this, address, answered] {
            QMetaObject::invokeMethod(
                this,
                [this, address, answered] {
                    if (!*answered)
                        stopConnecting(address);
                },
                Qt::QueuedConnection);
        });
        return answered;
    };
    connect(connection, &ServerConnection::passwordWanted, this,
            [this, connection, name, noAnswer](const PasswordQuestion &question) {
                auto *dialog = new ServerPasswordDialog(this, name, question);
                const auto answered = noAnswer(dialog);
                connect(dialog, &ServerPasswordDialog::answered, connection,
                        [connection, answered](const PasswordAnswer &answer) {
                            *answered = true;
                            connection->answer(answer);
                        });
            });
    connect(connection, &ServerConnection::choiceWanted, this,
            [this, connection, name, noAnswer](const QString &text, const QStringList &choices) {
                auto *dialog = new ServerChoiceDialog(this, name, text, choices);
                const auto answered = noAnswer(dialog);
                connect(dialog, &ServerChoiceDialog::chosen, connection,
                        [connection, answered](int choice) {
                            *answered = true;
                            connection->choose(choice);
                        });
            });
    connect(connection, &ServerConnection::connected, this,
            [this, server](const QByteArray &folder, const QByteArray &root) {
                stopConnecting(server.address);
                addServerName(root, nameOfRoot(server));
                m_places->askForDisks();
                setTerminalLarge(false);
                active()->open(folder);
            });
    connect(connection, &ServerConnection::failed, this, [this, server](const QString &reason) {
        stopConnecting(server.address);
        if (!reason.isEmpty())
            askForServer(server, reason);
    });
}

void MainWindow::stopConnecting(const QString &address) {
    if (ServerConnection *connection = m_connections.take(address)) {
        connection->disconnect(this);
        connection->deleteLater();
    }
    m_places->setConnecting({address, {}}, false);
}

void MainWindow::disconnectServer(const QByteArray &root, const QString &name, bool force) {
    if (m_ejecting.contains(root))
        return;
    m_ejecting.insert(root);
    m_places->setEjecting(root, true);
    // The files that this window itself has open there would keep it.
    m_terminal->leaveDisk(root, homeFolder());
    for (Pane *pane : std::as_const(m_panes))
        pane->leaveDisk(root);
    auto promise = std::make_shared<QPromise<Ejection>>();
    promise->future().then(this, [this, root, name](const Ejection &ejection) {
        m_ejecting.remove(root);
        m_places->setEjecting(root, false);
        m_places->askForDisks();
        switch (ejection.outcome) {
        case Ejection::Outcome::Done:
            m_shelf->look();
            m_notice->show(tr("“%1” is disconnected").arg(name));
            break;
        case Ejection::Outcome::InUse:
            askToConfirm(
                this, tr("“%1” is still in use").arg(name),
                tr("Some program has files of this server open. What it has not stored yet "
                   "would be lost."),
                {}, tr("Disconnect Anyway"), Button::Kind::Danger,
                [this, root, name] { disconnectServer(root, name, true); });
            break;
        case Ejection::Outcome::Failed:
            showProblem(this, tr("“%1” could not be disconnected").arg(name), ejection.reason);
            break;
        }
    });
    QThread *thread = QThread::create([promise, root, force] {
        promise->start();
        promise->addResult(ServerSystem::the().disconnect(root, force));
        promise->finish();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void MainWindow::showServerMenu(const QString &address, const QPoint &at) {
    const auto found = m_places->server(address);
    if (!found)
        return;
    const ServerState state = *found;
    const QString name = nameOfServer(state.server);
    auto *menu = new Menu(this, name);
    const bool isConnected = !state.root.isEmpty();
    menu->addEntry(isConnected ? tr("Open") : tr("Connect"), Icon::FolderOpen,
                   [this, address] { goToServer(address); });
    if (isConnected) {
        menu->addEntry(tr("Open in a New Tab"), Icon::Plus,
                       [this, state] { active()->newTab(state.start); });
        menu->addEntry(tr("Open in Other Pane"), Icon::TwoPanes,
                       [this, state] { other()->open(state.start); });
    }
    menu->addEntry(tr("Copy Address"), Icon::Link, [this, address] { copyText(address); });
    if (isConnected)
        menu->addEntry(tr("Disconnect"), Icon::Eject,
                       [this, state, name] { disconnectServer(state.root, name, false); });
    menu->addSeparator();
    if (!state.kept) {
        menu->addEntry(tr("Keep in Places"), Icon::Star,
                       [this, state] { keepServer(state.server); });
        menu->openAt(at);
        return;
    }
    const auto place = [this, address]() -> Server * {
        for (Server &server : m_store.settings.servers)
            if (server.address == address)
                return &server;
        return nullptr;
    };
    menu->addEntry(tr("Rename in Places…"), Icon::Pencil, [this, place, name] {
        askForText(
            this, tr("Rename in Places"), {}, name, tr("Save"), {},
            [this, place](const QString &text) {
                if (Server *server = place()) {
                    server->name = text.trimmed();
                    serversChanged();
                }
            },
            tr("The server itself keeps its name."));
    });
    menu->addEntry(tr("Remove from Places"), Icon::X, [this, address] {
        m_store.settings.servers.removeIf(
            [&](const Server &server) { return server.address == address; });
        serversChanged();
    });
    menu->openAt(at);
}
