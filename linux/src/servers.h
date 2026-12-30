#pragma once

#include "disks.h"

#include <QObject>
#include <QStringList>
#include <memory>

/// A server that is kept in Places.
struct Server {
    QString address; ///< Such as sftp://me@attic/films, and never with a password.
    QString name;    ///< Empty for the one that follows from the address.

    bool operator==(const Server &) const = default;
};

enum class ServerKind { Sftp, Windows, WebDav, Ftp };

/// What a person has typed as an address.
struct ServerAddress {
    QString address; ///< In the way in which it is kept. Empty if something is wrong.
    QString problem; ///< What is wrong with it.
};

/// Understands `sftp://attic`, `me@attic:/films` and `\\attic\films`. What says nothing about its
/// kind is of the kind that was chosen.
ServerAddress understoodAddress(const QString &typed, ServerKind kind);
QString nameOfServer(const QString &address);
QString nameOfServer(const Server &server);

/// A server that is kept, or that some program has connected.
/// What the folder that stands for the whole server is called. An own name is for the folder to
/// which the address leads, so it counts only if both are the same.
QString nameOfRoot(const Server &server);

struct ServerState {
    Server server;
    bool kept = false;
    /// Where it is among the folders, and where a person begins in it. Empty if not connected.
    QByteArray root;
    QByteArray start;

    bool operator==(const ServerState &) const = default;
};

struct PasswordQuestion {
    QString text;
    QString user;
    QString domain;
    bool wantsUser = false;
    bool wantsDomain = false;
    bool wantsPassword = true;
    bool canBeKept = false;
    bool canBeGuest = false;
    bool isAgain = false; ///< The last answer was not right.
};

struct PasswordAnswer {
    QString user;
    QString domain;
    QString password;
    bool keep = false; ///< In the keyring of the system. This program never keeps one.
    bool guest = false;
};

/// The way to one server. When it is deleted, the connecting ends.
class ServerConnection : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    virtual void answer(const PasswordAnswer &answer) = 0;
    virtual void choose(int choice) = 0;

signals:
    void passwordWanted(const PasswordQuestion &question);
    /// For example, whether an unknown server is to be trusted.
    void choiceWanted(const QString &text, const QStringList &choices);
    /// Where the person begins, and the folder that stands for the whole server.
    void connected(const QByteArray &folder, const QByteArray &root);
    /// The reason is empty if the person knows it already.
    void failed(const QString &reason);
};

/// Who connects servers: the system with GVfs, or a stand-in of the tests. The system also keeps
/// the passwords, and shows a server as a folder, so that everything else works as on a disk.
class ServerSystem {
public:
    virtual ~ServerSystem() = default;

    static ServerSystem &the();
    static void set(std::unique_ptr<ServerSystem> system);

    /// Can take long, so it is for another thread.
    virtual QList<ServerState> look(const QList<Server> &kept) = 0;
    virtual ServerConnection *connectTo(const QString &address, QObject *parent) = 0;
    /// For another thread, too. `force` also takes it from programs that have files of it open.
    virtual Ejection disconnect(const QByteArray &root, bool force) = 0;
};

/// The package that a kind of server needs on a system with this program for packages: `pacman`,
/// `apt-get` or another one. Each system divides GVfs in its own way.
QString neededPackage(const QString &scheme, const QString &installer);

/// On a server that is not connected (any more). Asks the system, but not the servers.
bool isOnLostServer(const QByteArray &folder);

/// GVfs shows links on servers as the folders to which they lead. This tells the core the truth,
/// without which it would not go into any folder there.
void tellCoreAboutLinks();
