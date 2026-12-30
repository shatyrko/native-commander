/// Servers with the real GVfs. Only for the box of servers_in_a_box.sh, where it cannot reach the
/// files, the keyring or the network of a person.

#include "servers.h"

#include "format.h"
#include "listing.h"
#include "operations.h"
#include "text_editor.h"

#include <QDir>
#include <QFile>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <unistd.h>

using namespace Qt::StringLiterals;

class ServersRealTest : public QObject {
    Q_OBJECT

    const QString m_address = qEnvironmentVariable("NC_TEST_SERVER");
    /// The same folder, seen without the server.
    const QString m_served = qEnvironmentVariable("NC_TEST_SERVED");
    QByteArray m_folder;
    QTemporaryDir m_data;

    QString there(const QString &name) const { return m_served + u'/' + name; }
    QByteArray here(const QString &name) const { return m_folder + '/' + QFile::encodeName(name); }

    void put(const QString &name, const QByteArray &text) const {
        QDir().mkpath(QFileInfo(there(name)).path());
        QFile file(there(name));
        QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
        file.write(text);
    }
    static QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(not there)");
    }
    void link(const QByteArray &to, const QString &name) const {
        QCOMPARE(::symlink(to.constData(), QFile::encodeName(there(name)).constData()), 0);
    }
    /// The job when it is over. Without failures it is gone from the list after a while.
    static Operations::Job finished(Operations &operations, quint64 id) {
        std::optional<Operations::Job> found;
        const auto look = [&] {
            const Operations::Job *job = operations.job(id);
            if (job && job->isOver())
                found = *job;
            return found.has_value();
        };
        [&] { QTRY_VERIFY_WITH_TIMEOUT(look(), 20'000); }();
        for (const Operations::Failure &failure :
             found ? found->failures : QList<Operations::Failure>())
            qInfo() << failure.path << failure.reason;
        return found.value_or(Operations::Job{});
    }
    Operations::Job copied(Operations &operations, Operations::Transfer kind,
                           const QByteArray &source, const QByteArray &to) const {
        QString problem;
        const auto plan = operations.plan(kind, {source}, to, {}, {}, &problem);
        [&] {
            QVERIFY2(plan != 0, qPrintable(problem));
            QTRY_VERIFY(operations.plan(plan)->state == Operations::Plan::State::Ready);
        }();
        return finished(operations, operations.start(plan));
    }

private slots:
    void initTestCase() {
        if (m_address.isEmpty() || QFile::exists(u"/run/user/%1/bus"_s.arg(::getuid())))
            QSKIP("Only in the box");
        tellCoreAboutLinks();
        const std::unique_ptr<ServerConnection> way(
            ServerSystem::the().connectTo(m_address, nullptr));
        QSignalSpy connected(way.get(), &ServerConnection::connected);
        QSignalSpy failed(way.get(), &ServerConnection::failed);
        QTRY_VERIFY_WITH_TIMEOUT(!connected.isEmpty() || !failed.isEmpty(), 20'000);
        QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
        m_folder = connected.at(0).at(0).toByteArray();
        qInfo() << m_folder;
        QVERIFY(QFileInfo(QFile::decodeName(m_folder)).isDir());
    }

    void itIsSeenAsConnected() {
        const QList<ServerState> kept = ServerSystem::the().look({{m_address, u"Box"_s}});
        QCOMPARE(kept.size(), 1);
        QVERIFY(m_folder.startsWith(kept.at(0).root) && kept.at(0).start == m_folder);
        const QList<ServerState> found = ServerSystem::the().look({});
        QCOMPARE(found.size(), 1);
        QVERIFY(!found.at(0).kept);
        qInfo() << found.at(0).server.address << found.at(0).server.name;
    }

    void whatIsMissingIsSaid() {
        const std::unique_ptr<ServerConnection> way(
            ServerSystem::the().connectTo(u"gopher://nowhere"_s, nullptr));
        QSignalSpy failed(way.get(), &ServerConnection::failed);
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 20'000);
        qInfo() << failed.at(0).at(0).toString();
        QVERIFY(!failed.at(0).at(0).toString().isEmpty());
    }

    void linksAreShownAsLinks() {
        put(u"list/inner/file"_s, "x");
        link("inner", u"list/link"_s);
        link("inner/file", u"list/filelink"_s);
        link(".", u"list/loop"_s);
        const auto listing = Listing::open(here(u"list"_s));
        QVERIFY(listing.listing);
        QMap<QString, int> kinds;
        for (size_t i = 0; i < listing.listing->count(); ++i) {
            const auto row = listing.listing->row(i);
            kinds.insert(displayName(*row), row->kind);
        }
        QCOMPARE(kinds, (QMap<QString, int>{{u"inner"_s, NC_KIND_FOLDER},
                                            {u"link"_s, NC_KIND_SYMLINK},
                                            {u"filelink"_s, NC_KIND_SYMLINK},
                                            {u"loop"_s, NC_KIND_SYMLINK}}));
    }

    void deletingALinkKeepsWhatItLeadsTo() {
        Operations operations(QFile::encodeName(m_data.path()));
        put(u"precious/file"_s, "do not touch");
        put(u"old/a"_s, "a");
        put(u"old/deep/b"_s, "b");
        link("../precious", u"old/link"_s);
        link("../../precious/file", u"old/deep/filelink"_s);
        link(".", u"old/loop"_s);
        link("precious", u"alone"_s);
        const Operations::Job job =
            finished(operations, operations.remove({here(u"old"_s), here(u"alone"_s)}));
        QVERIFY(job.isOver());
        QCOMPARE(job.failureCount, 0);
        QVERIFY(!QFileInfo::exists(there(u"old"_s)));
        QVERIFY(!QFileInfo(there(u"alone"_s)).isSymLink());
        QCOMPARE(read(there(u"precious/file"_s)), QByteArray("do not touch"));
    }

    void thereIsNoTrash() {
        Operations operations(QFile::encodeName(m_data.path()));
        put(u"wanted"_s, "x");
        const Operations::Job job = finished(operations, operations.trash({here(u"wanted"_s)}));
        QCOMPARE(job.failureCount, 1);
        QCOMPARE(job.failures.at(0).kind, Operations::Failure::Kind::NoTrash);
        QVERIFY(QFileInfo::exists(there(u"wanted"_s)));
        QVERIFY(QDir(m_served).entryList({u".Trash*"_s}, QDir::Dirs | QDir::Hidden).isEmpty());
    }

    void aFolderGoesThereAndBack() {
        Operations operations(QFile::encodeName(m_data.path()));
        const QTemporaryDir local;
        QDir(local.path()).mkpath(u"box/inner/empty"_s);
        QByteArray large(5'000'000, 'x');
        for (qsizetype i = 0; i < large.size(); i += 777)
            large[i] = static_cast<char>(i);
        for (const auto &[name, contents] :
             {std::pair{u"box/large"_s, large}, std::pair{u"box/inner/small"_s, QByteArray("s")},
              std::pair{u"box/nothing"_s, QByteArray()}}) {
            QFile file(local.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(contents);
        }
        const QByteArray box = QFile::encodeName(local.filePath(u"box"_s));
        auto job = copied(operations, Operations::Transfer::Copy, box, m_folder);
        QCOMPARE(job.failureCount, 0);
        QCOMPARE(job.notes.size(), 0);
        QCOMPARE(read(there(u"box/large"_s)), large);
        QCOMPARE(read(there(u"box/inner/small"_s)), QByteArray("s"));
        QVERIFY(QFileInfo(there(u"box/inner/empty"_s)).isDir());

        // Back, together with a link and with the folder to which it leads.
        link("inner", u"box/link"_s);
        QDir(local.path()).mkpath(u"back"_s);
        const QByteArray back = QFile::encodeName(local.filePath(u"back"_s));
        job = copied(operations, Operations::Transfer::Move, here(u"box"_s), back);
        QCOMPARE(job.failureCount, 0);
        QCOMPARE(read(local.filePath(u"back/box/large"_s)), large);
        QCOMPARE(QFile::symLinkTarget(local.filePath(u"back/box/link"_s)),
                 local.filePath(u"back/box/inner"_s));
        QCOMPARE(read(local.filePath(u"back/box/link/small"_s)), QByteArray("s"));
        QVERIFY(!QFileInfo::exists(there(u"box"_s)));

        // And there again by an undo.
        const auto undone = finished(operations, operations.undo());
        QVERIFY(QFileInfo::exists(there(u"box/large"_s)));
    }

    void aTextIsSavedThere() {
        put(u"texts/notes.txt"_s, "one\r\ntwo\r\n");
        QVERIFY(QFile::setPermissions(there(u"texts/notes.txt"_s),
                                      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto permissions = QFile::permissions(there(u"texts/notes.txt"_s));
        TextEditor editor;
        QSignalSpy opened(&editor, &TextEditor::opened);
        editor.open(here(u"texts/notes.txt"_s), {}, false, {});
        QTRY_COMPARE(opened.count(), 1);
        auto *field = editor.findChild<QPlainTextEdit *>();
        for (const char *word : {"first ", "second "}) {
            field->insertPlainText(QString::fromLatin1(word));
            bool isSaved = false;
            editor.save([&](bool saved) { isSaved = saved; });
            QTRY_VERIFY(isSaved);
            QVERIFY(!editor.isUnsaved());
        }
        QCOMPARE(read(there(u"texts/notes.txt"_s)), "first second one\r\ntwo\r\n");
        QCOMPARE(QFile::permissions(there(u"texts/notes.txt"_s)), permissions);
        // Nothing else is left there.
        QCOMPARE(QDir(there(u"texts"_s))
                     .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{u"notes.txt"_s});
    }

    void aNameThatIsTakenStays() {
        Operations operations(QFile::encodeName(m_data.path()));
        put(u"one"_s, "one");
        put(u"two"_s, "two");
        const auto job = finished(operations, operations.rename(here(u"one"_s), "two"));
        QCOMPARE(job.failureCount, 1);
        QCOMPARE(read(there(u"two"_s)), QByteArray("two"));
        QCOMPARE(read(there(u"one"_s)), QByteArray("one"));
    }

    void itIsLetGo() {
        const QByteArray root = ServerSystem::the().look({}).at(0).root;
        QFile open(QFile::decodeName(here(u"precious/file"_s)));
        QVERIFY(open.open(QIODevice::ReadOnly));
        QCOMPARE(open.read(2), QByteArray("do"));
        const Ejection busy = ServerSystem::the().disconnect(root, false);
        qInfo() << "with an open file:" << static_cast<int>(busy.outcome) << busy.reason;
        open.close();
        if (busy.outcome != Ejection::Outcome::Done)
            QCOMPARE(ServerSystem::the().disconnect(root, false).outcome, Ejection::Outcome::Done);
        QVERIFY(ServerSystem::the().look({}).isEmpty());
    }
};

QTEST_MAIN(ServersRealTest)
#include "servers_real_test.moc"
