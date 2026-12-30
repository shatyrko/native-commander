/// Servers with GVfs, the part of GNOME that most distributions have.

// Before everything of Qt, for which "signals" is a word of its own.
#include <gio/gio.h>

#include "servers.h"

#include "format.h"
#include "native_commander.h"

#include <QCoreApplication>
#include <QDir>
#include <QMutex>
#include <QStandardPaths>
#include <QThread>

#include <QUrl>
#include <filesystem>

using namespace Qt::StringLiterals;

namespace {

QString say(const char *text) {
    return QCoreApplication::translate("Servers", text);
}

struct Unref {
    void operator()(gpointer object) const {
        if (object)
            g_object_unref(object);
    }
};
template<typename T> using Held = std::unique_ptr<T, Unref>;

/// An error that is freed with this.
struct Trouble {
    GError *error = nullptr;

    Trouble() = default;
    Trouble(const Trouble &) = delete;
    Trouble &operator=(const Trouble &) = delete;
    ~Trouble() { g_clear_error(&error); }

    bool is(GIOErrorEnum code) const { return g_error_matches(error, G_IO_ERROR, code); }
};

QByteArray taken(char *text) {
    const QByteArray copy(text);
    g_free(text);
    return copy;
}

QByteArray pathOf(GFile *file) {
    return file ? taken(g_file_get_path(file)) : QByteArray();
}

QByteArray rootOf(GMount *mount) {
    const Held<GFile> root(g_mount_get_root(mount));
    return pathOf(root.get());
}

/// Where a person begins: in the folder of the address, or in the one that the server proposes.
QByteArray startOf(GMount *mount, GFile *file, const QString &address) {
    if (QUrl(address).path().size() > 1)
        return pathOf(file);
    const Held<GFile> usual(g_mount_get_default_location(mount));
    const QByteArray path = pathOf(usual.get());
    return path.isEmpty() ? rootOf(mount) : path;
}

/// A text of GVfs in the language of the person.
bool isTextOfGvfs(const GError *error, const char *text) {
    return error && g_strcmp0(error->message, g_dgettext("gvfs", text)) == 0;
}

/// The program with which this system installs packages.
QString installer() {
    for (const QString &name : {u"apt-get"_s, u"pacman"_s})
        if (!QStandardPaths::findExecutable(name).isEmpty())
            return name;
    return {};
}

QString reasonOf(const Trouble &trouble, const QString &address) {
    if (trouble.error && trouble.error->domain == G_RESOLVER_ERROR)
        return say("There is no computer with this name, or it cannot be reached from here.");
    if (isTextOfGvfs(trouble.error, "Host key verification failed"))
        return say(
            "The server shows another key than the last time. It may have been set up anew, but "
            "it may also be somebody who pretends to be it. If you know why, remove the old key "
            "with “ssh-keygen -R” and the name of the server, and connect again.");
    if (trouble.is(G_IO_ERROR_HOST_NOT_FOUND))
        return say("There is no computer with this name, or it cannot be reached from here.");
    if (trouble.is(G_IO_ERROR_TIMED_OUT))
        return say("The server did not answer in time.");
    if (trouble.is(G_IO_ERROR_CONNECTION_REFUSED))
        return say("The computer is there, but nothing on it answers to this kind of address.");
    if (trouble.is(G_IO_ERROR_HOST_UNREACHABLE) || trouble.is(G_IO_ERROR_NETWORK_UNREACHABLE))
        return say("There is no way to this server. Is the network connected?");
    if (trouble.is(G_IO_ERROR_NOT_SUPPORTED) || trouble.is(G_IO_ERROR_NOT_MOUNTED))
        return say("The system cannot connect servers of this kind yet. It needs the package %1.")
            .arg(neededPackage(QUrl(address).scheme(), installer()));
    return trouble.error ? QString::fromUtf8(trouble.error->message) : QString();
}

/// What the window and the thread that connects have in common.
struct Attempt {
    QString address;
    GMainContext *context = g_main_context_new();
    GCancellable *cancellable = g_cancellable_new();
    /// Only for the thread.
    GMountOperation *operation = nullptr;
    bool wasAsked = false;
    /// The person did not choose the first answer, which is always the one that goes on.
    bool wasRefused = false;

    QMutex mutex;
    ServerConnection *listener = nullptr;

    Attempt() = default;
    Attempt(const Attempt &) = delete;
    Attempt &operator=(const Attempt &) = delete;
    ~Attempt() {
        g_object_unref(cancellable);
        g_main_context_unref(context);
    }

    /// In the thread of the window, if anybody is still interested.
    void tell(std::function<void(ServerConnection *)> what) {
        const QMutexLocker lock(&mutex);
        if (listener)
            QMetaObject::invokeMethod(
                listener, [to = listener, what = std::move(what)] { what(to); },
                Qt::QueuedConnection);
    }
};

/// Runs something in the thread that connects.
void runIn(const std::shared_ptr<Attempt> &attempt, std::function<void(GMountOperation *)> what) {
    struct Task {
        std::shared_ptr<Attempt> attempt;
        std::function<void(GMountOperation *)> what;
    };
    GSource *source = g_idle_source_new();
    g_source_set_callback(
        source,
        [](gpointer data) -> gboolean {
            const auto *task = static_cast<Task *>(data);
            if (task->attempt->operation)
                task->what(task->attempt->operation);
            return G_SOURCE_REMOVE;
        },
        new Task{attempt, std::move(what)},
        [](gpointer data) { delete static_cast<Task *>(data); });
    g_source_attach(source, attempt->context);
    g_source_unref(source);
}

/// Without this, GIO would answer the question itself a moment later: with "nobody is here".
void keepQuestion(GMountOperation *operation, const char *name) {
    g_signal_stop_emission_by_name(operation, name);
}

void askPassword(GMountOperation *operation, const char *message, const char *user,
                 const char *domain, GAskPasswordFlags flags, gpointer data) {
    keepQuestion(operation, "ask-password");
    auto *attempt = static_cast<Attempt *>(data);
    PasswordQuestion question;
    question.text = QString::fromUtf8(message);
    question.user = QString::fromUtf8(user);
    question.domain = QString::fromUtf8(domain);
    question.wantsUser = flags & G_ASK_PASSWORD_NEED_USERNAME;
    question.wantsDomain = flags & G_ASK_PASSWORD_NEED_DOMAIN;
    question.wantsPassword = flags & G_ASK_PASSWORD_NEED_PASSWORD;
    question.canBeKept = flags & G_ASK_PASSWORD_SAVING_SUPPORTED;
    question.canBeGuest = flags & G_ASK_PASSWORD_ANONYMOUS_SUPPORTED;
    question.isAgain = std::exchange(attempt->wasAsked, true);
    attempt->tell([question](ServerConnection *to) { emit to->passwordWanted(question); });
}

void askQuestion(GMountOperation *operation, const char *message, char **choices, gpointer data) {
    keepQuestion(operation, "ask-question");
    QStringList texts;
    for (char **choice = choices; choice && *choice; ++choice)
        texts << QString::fromUtf8(*choice);
    static_cast<Attempt *>(data)->tell(
        [text = QString::fromUtf8(message), texts](ServerConnection *to) {
            emit to->choiceWanted(text, texts);
        });
}

/// Something that GIO does in the background, waited for.
struct Waiting {
    GMainLoop *loop;
    Trouble trouble;
    bool busy = false;
};

void connectNow(const std::shared_ptr<Attempt> &attempt) {
    g_main_context_push_thread_default(attempt->context);
    const Held<GFile> file(g_file_new_for_uri(attempt->address.toUtf8().constData()));
    Waiting waiting{g_main_loop_new(attempt->context, FALSE), {}, false};
    attempt->operation = g_mount_operation_new();
    g_signal_connect(attempt->operation, "ask-password", G_CALLBACK(askPassword), attempt.get());
    g_signal_connect(attempt->operation, "ask-question", G_CALLBACK(askQuestion), attempt.get());
    g_file_mount_enclosing_volume(
        file.get(), G_MOUNT_MOUNT_NONE, attempt->operation, attempt->cancellable,
        [](GObject *source, GAsyncResult *result, gpointer data) {
            auto *to = static_cast<Waiting *>(data);
            g_file_mount_enclosing_volume_finish(G_FILE(source), result, &to->trouble.error);
            g_main_loop_quit(to->loop);
        },
        &waiting);
    g_main_loop_run(waiting.loop);
    g_main_loop_unref(waiting.loop);
    g_clear_object(&attempt->operation);

    const Trouble &trouble = waiting.trouble;
    if (!trouble.error || trouble.is(G_IO_ERROR_ALREADY_MOUNTED)) {
        Trouble other;
        const Held<GMount> mount(g_file_find_enclosing_mount(file.get(), nullptr, &other.error));
        const QByteArray folder =
            mount ? startOf(mount.get(), file.get(), attempt->address) : QByteArray();
        if (folder.isEmpty())
            attempt->tell([reason = other.error ? reasonOf(other, attempt->address)
                                                : QString()](ServerConnection *to) {
                emit to->failed(
                    reason.isEmpty()
                        ? say("The server is connected, but the system does not show it as "
                              "a folder. It needs the package %1.")
                              .arg(installer() == "pacman"_L1 ? u"gvfs"_s : u"gvfs-fuse"_s)
                        : reason);
            });
        else
            attempt->tell([folder, root = rootOf(mount.get())](ServerConnection *to) {
                emit to->connected(folder, root);
            });
    } else {
        // The person said no to a question, or has turned away.
        const bool isKnown = attempt->wasRefused || trouble.is(G_IO_ERROR_FAILED_HANDLED) ||
                             trouble.is(G_IO_ERROR_CANCELLED);
        attempt->tell([reason = isKnown ? QString() : reasonOf(trouble, attempt->address)](
                          ServerConnection *to) { emit to->failed(reason); });
    }
    g_main_context_pop_thread_default(attempt->context);
}

class GvfsConnection : public ServerConnection {
public:
    GvfsConnection(const QString &address, QObject *parent) : ServerConnection(parent) {
        m_attempt->address = address;
        m_attempt->listener = this;
        QThread *thread = QThread::create([attempt = m_attempt] { connectNow(attempt); });
        connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        thread->start();
    }

    ~GvfsConnection() override {
        {
            const QMutexLocker lock(&m_attempt->mutex);
            m_attempt->listener = nullptr;
        }
        // Nobody waits for the thread: a server that does not answer would stop the window.
        g_cancellable_cancel(m_attempt->cancellable);
        runIn(m_attempt, [](GMountOperation *operation) {
            g_mount_operation_reply(operation, G_MOUNT_OPERATION_ABORTED);
        });
    }

    void answer(const PasswordAnswer &answer) override {
        runIn(m_attempt, [answer](GMountOperation *operation) {
            g_mount_operation_set_username(operation, answer.user.toUtf8().constData());
            g_mount_operation_set_domain(operation, answer.domain.toUtf8().constData());
            g_mount_operation_set_password(operation, answer.password.toUtf8().constData());
            g_mount_operation_set_anonymous(operation, answer.guest);
            g_mount_operation_set_password_save(operation, answer.keep ? G_PASSWORD_SAVE_PERMANENTLY
                                                                       : G_PASSWORD_SAVE_NEVER);
            g_mount_operation_reply(operation, G_MOUNT_OPERATION_HANDLED);
        });
    }

    void choose(int choice) override {
        runIn(m_attempt, [choice, attempt = m_attempt.get()](GMountOperation *operation) {
            attempt->wasRefused = choice != 0;
            g_mount_operation_set_choice(operation, choice);
            g_mount_operation_reply(operation, G_MOUNT_OPERATION_HANDLED);
        });
    }

private:
    std::shared_ptr<Attempt> m_attempt = std::make_shared<Attempt>();
};

QByteArray shownIn() {
    return QByteArray(g_get_user_runtime_dir()) + "/gvfs";
}

class Gvfs : public ServerSystem {
public:
    QList<ServerState> look(const QList<Server> &kept) override {
        const QString shown = QFile::decodeName(shownIn());
        const QStringList names = QDir(shown).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QList<ServerState> states;
        for (const Server &server : kept) {
            ServerState state{server, true, {}, {}};
            // Whoever has not connected anything does not have to start GVfs for that answer.
            if (!names.isEmpty()) {
                const Held<GFile> file(g_file_new_for_uri(server.address.toUtf8().constData()));
                const Held<GMount> mount(g_file_find_enclosing_mount(file.get(), nullptr, nullptr));
                if (mount) {
                    state.root = rootOf(mount.get());
                    state.start = startOf(mount.get(), file.get(), server.address);
                }
            }
            states.append(state);
        }
        for (const QString &name : names) {
            const QByteArray root = QFile::encodeName(shown + u'/' + name);
            const bool isKept = std::any_of(states.cbegin(), states.cend(),
                                            [&](const auto &state) { return state.root == root; });
            if (!isKept)
                addOther(states, root);
        }
        return states;
    }

    ServerConnection *connectTo(const QString &address, QObject *parent) override {
        return new GvfsConnection(address, parent);
    }

    Ejection disconnect(const QByteArray &root, bool force) override {
        GMainContext *context = g_main_context_new();
        g_main_context_push_thread_default(context);
        const Ejection ejection = disconnectHere(context, root, force);
        g_main_context_pop_thread_default(context);
        g_main_context_unref(context);
        return ejection;
    }

private:
    /// Another program has connected it.
    static void addOther(QList<ServerState> &states, const QByteArray &root) {
        const Held<GFile> file(g_file_new_for_path(root.constData()));
        const Held<GMount> mount(g_file_find_enclosing_mount(file.get(), nullptr, nullptr));
        if (!mount)
            return;
        const Held<GFile> top(g_mount_get_root(mount.get()));
        const QString address = QString::fromUtf8(taken(g_file_get_uri(top.get())));
        // Telephones, cameras and the like come the same way. They stay with the program that has
        // connected them.
        if (const ServerAddress known = understoodAddress(address, ServerKind::Sftp);
            known.address.isEmpty())
            return;
        states.append({{address, QString::fromUtf8(taken(g_mount_get_name(mount.get())))},
                       false,
                       root,
                       startOf(mount.get(), top.get(), {})});
    }

    static Ejection disconnectHere(GMainContext *context, const QByteArray &root, bool force) {
        const Held<GFile> file(g_file_new_for_path(root.constData()));
        const Held<GMount> mount(g_file_find_enclosing_mount(file.get(), nullptr, nullptr));
        // Somebody was faster, and this is what the person wants.
        if (!mount)
            return {Ejection::Outcome::Done, {}, {}};
        Waiting waiting{g_main_loop_new(context, FALSE), {}, false};
        const Held<GMountOperation> operation(g_mount_operation_new());
        g_signal_connect(
            operation.get(), "show-processes",
            G_CALLBACK(+[](GMountOperation *on, const char *, GArray *, char **, gpointer data) {
                keepQuestion(on, "show-processes");
                static_cast<Waiting *>(data)->busy = true;
                g_mount_operation_reply(on, G_MOUNT_OPERATION_ABORTED);
            }),
            &waiting);
        g_mount_unmount_with_operation(
            mount.get(), force ? G_MOUNT_UNMOUNT_FORCE : G_MOUNT_UNMOUNT_NONE, operation.get(),
            nullptr,
            [](GObject *source, GAsyncResult *result, gpointer data) {
                auto *to = static_cast<Waiting *>(data);
                g_mount_unmount_with_operation_finish(G_MOUNT(source), result, &to->trouble.error);
                g_main_loop_quit(to->loop);
            },
            &waiting);
        g_main_loop_run(waiting.loop);
        g_main_loop_unref(waiting.loop);
        const Trouble &trouble = waiting.trouble;
        if (!trouble.error || trouble.is(G_IO_ERROR_NOT_MOUNTED))
            return {Ejection::Outcome::Done, {}, {}};
        if (waiting.busy || trouble.is(G_IO_ERROR_BUSY))
            return {Ejection::Outcome::InUse, {}, root};
        return {Ejection::Outcome::Failed, reasonOf(trouble, {}), {}};
    }
};

std::unique_ptr<ServerSystem> &system() {
    static std::unique_ptr<ServerSystem> system = std::make_unique<Gvfs>();
    return system;
}

extern "C" bool tellLinks(const uint8_t *folder, size_t length, NcLinks *links) {
    const QByteArray path(reinterpret_cast<const char *>(folder), static_cast<qsizetype>(length));
    const Held<GFile> file(g_file_new_for_path(path.constData()));
    // Without the part of GVfs that belongs in this program, GIO sees no more than the core does.
    if (g_file_is_native(file.get()))
        return false;
    const Held<GFileEnumerator> all(g_file_enumerate_children(
        file.get(),
        G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK
                                       "," G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr));
    if (!all)
        return false;
    while (true) {
        Trouble trouble;
        const Held<GFileInfo> info(g_file_enumerator_next_file(all.get(), nullptr, &trouble.error));
        if (!info)
            return !trouble.error;
        // Servers that know no links do not say anything about them.
        if (!g_file_info_get_attribute_boolean(info.get(), G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK))
            continue;
        const QByteArray name = g_file_info_get_name(info.get());
        const QByteArray text = g_file_info_get_attribute_byte_string(
            info.get(), G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET);
        const auto bytes = [](const QByteArray &of) {
            return reinterpret_cast<const uint8_t *>(of.constData());
        };
        nc_links_add(links, bytes(name), static_cast<size_t>(name.size()), bytes(text),
                     static_cast<size_t>(text.size()));
    }
}

} // namespace

ServerSystem &ServerSystem::the() {
    return *system();
}

void ServerSystem::set(std::unique_ptr<ServerSystem> other) {
    system() = std::move(other);
}

bool isOnLostServer(const QByteArray &folder) {
    const QByteArray above = shownIn() + '/';
    if (!folder.startsWith(above))
        return false;
    const QByteArray name = folder.sliced(above.size()).split('/').constFirst();
    // Only the names: asking for more would ask the server, and it may not answer.
    std::error_code problem;
    for (std::filesystem::directory_iterator it(above.toStdString(), problem), end;
         !problem && it != end; it.increment(problem))
        if (it->path().filename().native() == name.toStdString())
            return false;
    return true;
}

void tellCoreAboutLinks() {
    nc_links_tell_with(tellLinks);
}
