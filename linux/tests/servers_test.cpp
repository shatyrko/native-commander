#include "notice.h"
#include "pane.h"
#include "places.h"
#include "server_dialogs.h"
#include "servers.h"
#include "window_fixture.h"

#include <QContextMenuEvent>
#include <QDirIterator>
#include <QLabel>
#include <QMenu>
#include <QMutex>
#include <QSignalSpy>

namespace {

class FakeConnection : public ServerConnection {
public:
    using ServerConnection::ServerConnection;

    QList<PasswordAnswer> answers;
    QList<int> choices;

    void answer(const PasswordAnswer &answer) override { answers.append(answer); }
    void choose(int choice) override { choices.append(choice); }
};

/// A system whose servers are folders of the test.
class FakeSystem : public ServerSystem {
public:
    QMutex mutex;
    /// Address and folder of what is connected.
    QMap<QString, QByteArray> connected;
    int busy = 0;
    QStringList asked;
    QPointer<FakeConnection> last;

    QList<ServerState> look(const QList<Server> &kept) override {
        const QMutexLocker lock(&mutex);
        QList<ServerState> states;
        QStringList seen;
        for (const Server &server : kept) {
            const QByteArray root = connected.value(server.address);
            states.append({server, true, root, root.isEmpty() ? root : root + "/home"});
            seen << server.address;
        }
        for (auto it = connected.cbegin(); it != connected.cend(); ++it)
            if (!seen.contains(it.key()))
                states.append({{it.key(), u"by others"_s}, false, it.value(), it.value()});
        return states;
    }
    ServerConnection *connectTo(const QString &address, QObject *parent) override {
        asked << address;
        last = new FakeConnection(parent);
        return last;
    }
    Ejection disconnect(const QByteArray &root, bool force) override {
        const QMutexLocker lock(&mutex);
        if (busy > 0 && !force)
            return {Ejection::Outcome::InUse, {}, root};
        connected.removeIf([&](const auto &one) { return one.value() == root; });
        return {Ejection::Outcome::Done, {}, {}};
    }
    void connect(const QString &address, const QByteArray &root) {
        const QMutexLocker lock(&mutex);
        connected.insert(address, root);
    }
};

} // namespace

class ServersTest : public WindowFixture {
    Q_OBJECT

    FakeSystem *m_system = nullptr;
    const QString m_attic = u"sftp://me@attic"_s;

    Pane *pane() const { return m_window->active(); }
    Places *places() const { return m_window->findChild<Places *>(); }
    QByteArray root() const { return QFile::encodeName(at(u"attic"_s)); }
    QStringList titles() const {
        QStringList titles;
        for (const Places::Entry &entry : places()->entries())
            if (!entry.server.isEmpty())
                titles << entry.title;
        return titles;
    }
    void openWith(const QList<Server> &servers) {
        m_store->settings.servers = servers;
        open();
        QTRY_COMPARE(titles().size(), servers.size());
    }
    void pressButton(const Dialog *in, const QString &text) const {
        for (Button *button : in->findChildren<Button *>())
            if (button->text() == text && button->isVisible()) {
                QTest::mouseClick(button, Qt::LeftButton);
                return;
            }
        QFAIL(qPrintable(u"no button "_s + text));
    }

private slots:
    void init() {
        begin();
        auto system = std::make_unique<FakeSystem>();
        m_system = system.get();
        ServerSystem::set(std::move(system));
        QDir(m_files->path()).mkpath(u"attic/home"_s);
        QDir(m_files->path()).mkpath(u"attic/films"_s);
        write(u"attic/home/note.txt"_s);
    }
    void cleanup() {
        end();
        // Nobody asks any more.
        QThreadPool::globalInstance()->waitForDone();
        ServerSystem::set(std::make_unique<NoServers>());
    }

    void understandsWhatPeopleType_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("address");
        const auto row = [](const char *typed, ServerKind kind, const char *address) {
            QTest::addRow("%s, %d", typed, static_cast<int>(kind))
                << QString::fromUtf8(typed) << static_cast<int>(kind) << QString::fromUtf8(address);
        };
        const auto ssh = ServerKind::Sftp;
        row("attic", ssh, "sftp://attic");
        row(" me@attic ", ssh, "sftp://me@attic");
        row("me@attic:2222", ssh, "sftp://me@attic:2222");
        row("me@attic:2222/films", ssh, "sftp://me@attic:2222/films");
        row("me@attic:/my films/", ssh, "sftp://me@attic/my%20films");
        row("me@attic:films", ssh, "sftp://me@attic/films");
        row("attic/films", ssh, "sftp://attic/films");
        row("ssh://attic", ssh, "sftp://attic");
        row("SFTP://me@attic/a%20b", ssh, "sftp://me@attic/a%20b");
        row("192.0.2.7", ssh, "sftp://192.0.2.7");
        row("[2001:db8::7]:/films", ssh, "sftp://[2001:db8::7]/films");
        row("sftp://[2001:db8::7]:2222/films", ssh, "sftp://[2001:db8::7]:2222/films");
        row("attic/films", ServerKind::Windows, "smb://attic/films");
        row("\\\\attic\\films\\old ones", ssh, "smb://attic/films/old%20ones");
        row("\\attic\\films", ServerKind::Windows, "smb://attic/films");
        row("smb://me@attic/films", ssh, "smb://me@attic/films");
        row("cloud.example/dav/me", ServerKind::WebDav, "davs://cloud.example/dav/me");
        row("https://cloud.example/dav", ssh, "davs://cloud.example/dav");
        row("http://cloud.example/dav", ssh, "dav://cloud.example/dav");
        row("ftp.example", ServerKind::Ftp, "ftp://ftp.example");
        // Never with the password.
        row("ftp://me:secret@ftp.example/a", ssh, "ftp://me@ftp.example/a");
        // Nothing of these can be an address.
        for (const char *wrong : {"", "   ", "sftp://", "gopher://attic", "me@", "my attic",
                                  "attic:99999", "smb://attic", "\\\\attic"})
            row(wrong, ssh, "");
        row("attic", ServerKind::Windows, "");
    }
    void understandsWhatPeopleType() {
        QFETCH(const QString, typed);
        QFETCH(const int, kind);
        const ServerAddress found = understoodAddress(typed, static_cast<ServerKind>(kind));
        QTEST(found.address, "address");
        QCOMPARE(found.problem.isEmpty(), !found.address.isEmpty());
        // Whatever is kept is understood again.
        if (!found.address.isEmpty())
            QCOMPARE(understoodAddress(found.address, ServerKind::Sftp).address, found.address);
    }

    void aServerHasAName() {
        QCOMPARE(nameOfServer(u"sftp://me@attic"_s), u"attic"_s);
        QCOMPARE(nameOfServer(u"smb://attic/my%20films"_s), u"my films on attic"_s);
        QCOMPARE(nameOfServer(Server{u"sftp://attic"_s, u"Upstairs"_s}), u"Upstairs"_s);
    }

    void aNewServerIsConnectedAndKept() {
        openWith({});
        run("go.server");
        auto *connect = dialog<ConnectDialog>();
        QVERIFY(connect);
        type(u"me@attic"_s);
        key(Qt::Key_Return);
        QCOMPARE(m_system->asked, QStringList{m_attic});
        QVERIFY(!dialog<ConnectDialog>());
        QTRY_COMPARE(titles(), QStringList{u"attic"_s});
        // A second wish while it is on its way changes nothing.
        emit places() -> serverWanted(m_attic);
        QCOMPARE(m_system->asked.size(), 1);

        m_system->connect(m_attic, root());
        emit m_system->last->connected(root() + "/home", root());
        ready();
        QCOMPARE(names(), QStringList{u"note.txt"_s});
        m_store->saveNow();
        const Store again;
        QCOMPARE(again.settings.servers, (QList<Server>{{m_attic, {}}}));
    }

    void aServerIsCalledByItsNameEverywhere() {
        openWith({{m_attic, {}}});
        m_system->connect(m_attic, root());
        places()->askForDisks();
        QTRY_VERIFY(places()->serverWith(root()));
        emit places() -> serverWanted(m_attic);
        ready();
        QCOMPARE(folderTitle(root()), u"attic"_s);
        QCOMPARE(shownPath(root() + "/home"), u"attic:/home"_s);
        QCOMPARE(m_window->windowTitle(), u"home – Native Commander"_s);

        // At the top there is no way further up.
        run("go.up");
        ready();
        QCOMPARE(pane()->folder(), root());
        QCOMPARE(m_window->windowTitle(), u"attic – Native Commander"_s);
        key(Qt::Key_Home);
        QVERIFY(list()->cursor());
        run("go.up");
        QCOMPARE(pane()->folder(), root());

        // The field shows the short path, and understands it.
        run("go.path");
        auto *field = pane()->findChild<QLineEdit *>();
        QVERIFY(field);
        QCOMPARE(field->text(), u"attic:/"_s);
        field->setText(u"attic:/films"_s);
        QTest::keyClick(field, Qt::Key_Return);
        ready();
        QCOMPARE(pane()->folder(), root() + "/films");

        // Its own name is for the folder of the address, which is the whole server here.
        m_store->settings.servers[0].name = u"Under the roof"_s;
        places()->askForDisks();
        QTRY_COMPARE(shownPath(root() + "/films"), u"Under the roof:/films"_s);
    }

    void twoServersNeverHaveTheSameName() {
        setServerNames({{"/a", u"attic"_s}, {"/b", u"attic"_s}, {"/c", u"a/b"_s}});
        QCOMPARE(typedPath(shownPath("/a/x"), "/"), QByteArray("/a/x"));
        QCOMPARE(typedPath(shownPath("/b/x"), "/"), QByteArray("/b/x"));
        QCOMPARE(typedPath(shownPath("/b"), "/"), QByteArray("/b"));
        QCOMPARE(typedPath(shownPath("/c/x"), "/"), QByteArray("/c/x"));
        QVERIFY(shownPath("/a/x") != shownPath("/b/x"));
        QCOMPARE(shownPath("/ab/x"), u"/ab/x"_s);
        // The name of another one is never a part of it.
        addServerName("/d", u"attic (2)"_s);
        QCOMPARE(typedPath(shownPath("/d/x"), "/"), QByteArray("/d/x"));
        setServerNames({});
        QCOMPARE(shownPath("/a/x"), u"/a/x"_s);
    }

    void theWholeServerHasTheNameOfTheComputer() {
        const auto name = [](const char *address, const char *own = "") {
            return nameOfRoot({QString::fromUtf8(address), QString::fromUtf8(own)});
        };
        QCOMPARE(name("sftp://me@attic/films"), u"attic"_s);
        QCOMPARE(name("sftp://me@attic/films", "Films"), u"attic"_s);
        QCOMPARE(name("sftp://me@attic", "Mine"), u"Mine"_s);
        QCOMPARE(name("smb://nas/music/old", "Old"), u"music on nas"_s);
        QCOMPARE(name("smb://nas/music", "Music"), u"Music"_s);
        QCOMPARE(name("davs://cloud.example/files/me", "Cloud"), u"Cloud"_s);
    }

    void aLongQuestionCanBeReadToItsEnd() {
        openWith({});
        const QString sentence = u"This server has shown a key that nobody here knows. "_s;
        new ServerChoiceDialog(m_window.get(), u"attic"_s,
                               u"Unknown server\n"_s + sentence.repeated(8), {u"Yes"_s, u"No"_s});
        auto *dialog = this->dialog<ServerChoiceDialog>();
        QVERIFY(dialog);
        int texts = 0;
        for (const QLabel *label : dialog->findChildren<QLabel *>()) {
            if (!label->wordWrap())
                continue;
            ++texts;
            QVERIFY(label->height() >= label->heightForWidth(label->width()));
        }
        QCOMPARE(texts, 1);
    }

    void eachSystemHasItsOwnPackages() {
        QCOMPARE(neededPackage(u"sftp"_s, u"pacman"_s), u"gvfs"_s);
        QCOMPARE(neededPackage(u"davs"_s, u"pacman"_s), u"gvfs-dnssd"_s);
        QCOMPARE(neededPackage(u"smb"_s, u"pacman"_s), u"gvfs-smb"_s);
        QCOMPARE(neededPackage(u"smb"_s, u"apt-get"_s), u"gvfs-backends"_s);
        QCOMPARE(neededPackage(u"dav"_s, {}), u"gvfs"_s);
    }

    void aTabOfALostServerGoesHome() {
        const QByteArray place = qgetenv("XDG_RUNTIME_DIR");
        if (place.isEmpty())
            QSKIP("Nobody is signed in here, so no server can be shown as a folder.");
        QVERIFY(isOnLostServer(place + "/gvfs/sftp:host=gone.invalid/films"));
        QVERIFY(!isOnLostServer(root()));
    }

    void nothingOnAServerGoesToATrash() {
        openWith({{m_attic, {}}});
        m_system->connect(m_attic, root());
        places()->askForDisks();
        QTRY_VERIFY(places()->serverWith(root()));
        emit places() -> serverWanted(m_attic);
        ready();
        key(Qt::Key_End);
        run("file.trash");
        // There is a question at once, and the first answer is a no.
        QVERIFY(m_window->findChild<Dialog *>());
        QVERIFY(QFile::exists(at(u"attic/home/note.txt"_s)));
        key(Qt::Key_Escape);
        QVERIFY(QFile::exists(at(u"attic/home/note.txt"_s)));
    }

    void aWrongAddressStaysInTheDialog() {
        openWith({});
        run("go.server");
        type(u"gopher://attic"_s);
        key(Qt::Key_Return);
        QVERIFY(dialog<ConnectDialog>());
        QVERIFY(m_system->asked.isEmpty());
    }

    void whatFailsCanBeCorrected() {
        openWith({{m_attic, {}}});
        emit places() -> serverWanted(m_attic);
        emit m_system->last->failed(u"There is no such computer."_s);
        auto *again = dialog<ConnectDialog>();
        QVERIFY(again);
        const QList<Label *> labels = again->findChildren<Label *>();
        QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](const Label *label) {
            return label->text() == u"There is no such computer."_s;
        }));
        key(Qt::Key_Return);
        QCOMPARE(m_system->asked, (QStringList{m_attic, m_attic}));
    }

    void thePasswordGoesToTheServer() {
        openWith({{m_attic, {}}});
        emit places() -> serverWanted(m_attic);
        PasswordQuestion question;
        question.user = u"me"_s;
        question.wantsUser = question.canBeKept = true;
        const QPointer<FakeConnection> connection = m_system->last;
        emit connection->passwordWanted(question);
        QVERIFY(dialog<ServerPasswordDialog>());
        type(u"secret"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<ServerPasswordDialog>());
        QCOMPARE(connection->answers.size(), 1);
        QCOMPARE(connection->answers.at(0).user, u"me"_s);
        QCOMPARE(connection->answers.at(0).password, u"secret"_s);
        QVERIFY(!connection->answers.at(0).keep);
        // An answer is no refusal.
        QTest::qWait(1);
        QVERIFY(connection);
        // The password is nowhere in what this program stores.
        m_store->saveNow();
        QDirIterator all(m_home->path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (all.hasNext()) {
            QFile file(all.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY2(!file.readAll().contains("secret"), qPrintable(file.fileName()));
        }
    }

    void escapeEndsTheConnecting() {
        openWith({{m_attic, {}}});
        emit places() -> serverWanted(m_attic);
        const QPointer<FakeConnection> connection = m_system->last;
        emit connection->passwordWanted({});
        key(Qt::Key_Escape);
        QTRY_VERIFY(!connection);
        QVERIFY(!dialog<Dialog>());
        // It can be tried again.
        emit places() -> serverWanted(m_attic);
        QCOMPARE(m_system->asked.size(), 2);
    }

    void anUnknownServerIsNotTrustedByAccident() {
        openWith({{m_attic, {}}});
        emit places() -> serverWanted(m_attic);
        const QPointer<FakeConnection> connection = m_system->last;
        const QString text = u"Unknown Server\nNobody can prove that this is attic."_s;
        emit connection->choiceWanted(text, {u"Log In Anyway"_s, u"Cancel Login"_s});
        auto *question = dialog<ServerChoiceDialog>();
        QVERIFY(question);
        key(Qt::Key_Return);
        key(Qt::Key_Space);
        QVERIFY(connection->choices.isEmpty());
        pressButton(question, u"Cancel Login"_s);
        QCOMPARE(connection->choices, QList<int>{1});
    }

    void aConnectedServerIsLetGo() {
        m_system->connect(m_attic, root());
        openWith({{m_attic, {}}});
        QTRY_VERIFY(places()->serverWith(root() + "/home"));
        emit places() -> folderWanted(root() + "/home");
        ready();
        QVERIFY(m_window->commands().find(u"go.eject"_s)->isPossible());
        run("go.eject");
        QTRY_VERIFY(m_system->connected.isEmpty());
        ready();
        QCOMPARE(m_window->pane(0)->folder(), homeFolder());
        QTRY_VERIFY(!places()->serverWith(root()));
        QCOMPARE(titles(), QStringList{u"attic"_s});
    }

    void oneInUseAsksFirst() {
        m_system->connect(m_attic, root());
        m_system->busy = 1;
        openWith({{m_attic, {}}});
        QTRY_VERIFY(places()->serverWith(root()));
        emit places() -> disconnectWanted(root());
        QTRY_VERIFY(dialog<Dialog>());
        QVERIFY(!m_system->connected.isEmpty());
        pressButton(dialog<Dialog>(), u"Disconnect Anyway"_s);
        QTRY_VERIFY(m_system->connected.isEmpty());
    }

    void whatOthersHaveConnectedIsThereToo() {
        m_system->connect(u"smb://attic/films"_s, root());
        open();
        QTRY_COMPARE(titles(), QStringList{u"by others"_s});
        QVERIFY(m_store->settings.servers.isEmpty());
    }

    void theLineOfAServer() {
        openWith({{m_attic, {}}});
        // A click on it connects, and its button ends that.
        places()->resize(px(260), px(700));
        const auto lineOf = [&] {
            for (int y = 0; y < places()->viewport()->height(); y += px(8)) {
                QSignalSpy wanted(places(), &Places::serverMenuWanted);
                const QPoint at(px(60), y);
                QContextMenuEvent event(QContextMenuEvent::Mouse, at, at);
                QApplication::sendEvent(places()->viewport(), &event);
                if (!wanted.isEmpty())
                    return y + px(4);
            }
            return -1;
        };
        const int y = lineOf();
        QVERIFY(y > 0);
        for (QWidget *menu : QApplication::topLevelWidgets())
            if (qobject_cast<QMenu *>(menu))
                menu->close();
        QTest::mouseClick(places()->viewport(), Qt::LeftButton, {}, QPoint(px(60), y));
        QCOMPARE(m_system->asked, QStringList{m_attic});
        const QPointer<FakeConnection> connection = m_system->last;
        const QRect button = places()->buttonRectOf(m_attic);
        QVERIFY(button.isValid());
        QTest::mouseClick(places()->viewport(), Qt::LeftButton, {}, button.center());
        QTRY_VERIFY(!connection);
    }
};

QTEST_MAIN(ServersTest)
#include "servers_test.moc"
