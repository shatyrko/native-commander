#include "disks.h"
#include "eject_dialog.h"
#include "notice.h"
#include "window_fixture.h"

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QProcess>
#include <QSignalSpy>
#include <QThread>

namespace {

const QString service = u"org.freedesktop.UDisks2"_s;
const QString root = u"/org/freedesktop/UDisks2"_s;
const QString stick = root + u"/block_devices/stick1"_s;
const QString second = root + u"/block_devices/stick2"_s;
const QString inner = root + u"/block_devices/inner"_s;
const QString stickDrive = root + u"/drives/Stick"_s;

/// The service of the system for disks, with a stick that has two parts.
class FakeService : public QDBusVirtualObject {
public:
    using QDBusVirtualObject::QDBusVirtualObject;

    QByteArray mounted;
    QByteArray alsoMounted;
    bool encrypted = false;
    bool ejectable = false;
    /// How often it says that the disk is in use, and for which part.
    int busy = 0;
    QString busyPart = stick;
    QString refuses;
    QStringList done;

    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        const QString path = message.path();
        const QString what = message.member();
        const QVariantList arguments = message.arguments();
        const QString part = path.section(u'/', -1);
        const auto answer = [&](const QVariant &value) {
            return connection.send(message.createReply(value));
        };
        const auto object = [](const QString &to) {
            return QVariant::fromValue(QDBusObjectPath(to));
        };
        if (what == u"ResolveDevice"_s)
            return answer(QVariant::fromValue(QList<QDBusObjectPath>{QDBusObjectPath(stick)}));
        if (what == u"GetBlockDevices"_s) {
            QList<QDBusObjectPath> all;
            for (const QString &one : {stick, second, inner})
                all << QDBusObjectPath(one);
            return answer(QVariant::fromValue(all));
        }
        if (what == u"Get"_s) {
            const QString name = arguments.at(1).toString();
            QVariant value = false;
            if (name == u"Drive"_s)
                value = object(path == inner                ? root + u"/drives/Inner"_s
                               : path == stick && encrypted ? u"/"_s
                                                            : stickDrive);
            else if (name == u"CryptoBackingDevice"_s)
                value =
                    object(path == stick && encrypted ? root + u"/block_devices/locked"_s : u"/"_s);
            else if (name == u"MountPoints"_s)
                value = folders(path);
            else if (name == u"Ejectable"_s)
                value = ejectable;
            else if (name == u"CanPowerOff"_s)
                value = !ejectable;
            return answer(QVariant::fromValue(QDBusVariant(value)));
        }
        if (what == u"Unmount"_s) {
            if (path == busyPart && busy != 0) {
                --busy;
                return connection.send(message.createErrorReply(
                    u"org.freedesktop.UDisks2.Error.DeviceBusy"_s, u"target is busy"_s));
            }
            if (!refuses.isEmpty())
                return connection.send(
                    message.createErrorReply(u"org.freedesktop.UDisks2.Error.Failed"_s, refuses));
            (path == stick ? mounted : alsoMounted).clear();
        }
        done << what + u' ' + part;
        return connection.send(message.createReply());
    }

private:
    /// Written by hand, because the program does not tell Qt about this type either.
    QVariant folders(const QString &path) const {
        const QByteArray folder = path == stick    ? mounted
                                  : path == second ? alsoMounted
                                                   : QByteArray("/home");
        QDBusArgument list;
        list.beginArray(QMetaType(QMetaType::QByteArray));
        // UDisks ends them with a zero.
        if (!folder.isEmpty())
            list << folder + '\0';
        list.endArray();
        return QVariant::fromValue(list);
    }
};

} // namespace

/// Taking a disk out, with a service that only says it does.
class DisksTest : public WindowFixture {
    Q_OBJECT

private:
    std::unique_ptr<FakeService> m_service;
    QByteArray m_disk;

    EjectDialog *dialog() const { return m_window->findChild<EjectDialog *>(); }
    QString notice() const { return m_window->findChild<Notice *>()->text(); }

private slots:
    void initTestCase() {
        if (qEnvironmentVariableIsEmpty("NC_TEST_BUS"))
            QSKIP("dbus-daemon is not installed");
        QDBusConnection bus =
            QDBusConnection::connectToBus(qEnvironmentVariable("NC_TEST_BUS"), u"disks"_s);
        QVERIFY(bus.isConnected());
        m_service = std::make_unique<FakeService>();
        QVERIFY(bus.registerVirtualObject(root, m_service.get(), QDBusConnection::SubPath));
        QVERIFY(bus.registerService(service));
        // Nothing here may ever reach the real disks.
        const QDBusConnection system = QDBusConnection::systemBus();
        QVERIFY(system.isConnected());
        QCOMPARE(system.interface()->serviceOwner(service).value(), bus.baseService());
    }
    void cleanupTestCase() { QDBusConnection::disconnectFromBus(u"disks"_s); }

    void init() {
        begin();
        QDir(m_files->path()).mkpath(u"stick/pictures"_s);
        write(u"stick/a film"_s);
        m_disk = QFile::encodeName(at(u"stick"_s));
        m_service->mounted = m_disk;
        m_service->alsoMounted.clear();
        m_service->encrypted = m_service->ejectable = false;
        m_service->busy = 0;
        m_service->busyPart = stick;
        m_service->refuses.clear();
        m_service->done.clear();
        open(at(u"stick/pictures"_s));
        m_window->places()->setDisks(
            {{"/", u"File System"_s, 10, 100, false}, {m_disk, u"STICK"_s, 10, 100, true}});
    }
    void cleanup() { end(); }

    void aDiskIsEjected() {
        m_window->active()->newTab(m_disk);
        QTRY_VERIFY(!m_window->active()->isReading());
        key(Qt::Key_E, Qt::ControlModifier);
        QTRY_COMPARE(notice(), u"“STICK” can be taken out now"_s);
        QCOMPARE(m_service->done, QStringList({u"Unmount stick1"_s, u"PowerOff Stick"_s}));
        // Nobody stays in a folder that is not there any more.
        QCOMPARE(m_window->active()->folder(), homeFolder());
        QCOMPARE(m_window->active()->tabFolder(0), homeFolder());
        QCOMPARE(m_window->pane(1)->folder(), QFile::encodeName(m_files->path()));
        QVERIFY(!dialog());
    }

    void allPartsOfTheDiskGo() {
        m_service->alsoMounted = "/run/media/second";
        m_service->encrypted = true;
        m_service->ejectable = true;
        const Ejection ejection = ejectInBackground();
        QVERIFY2(ejection.outcome == Ejection::Outcome::Done, qPrintable(ejection.reason));
        QCOMPARE(m_service->done, QStringList({u"Unmount stick1"_s, u"Lock locked"_s,
                                               u"Unmount stick2"_s, u"Eject Stick"_s}));
    }

    void theOtherPartMayBeInUse() {
        m_service->alsoMounted = "/run/media/second";
        m_service->busy = 1;
        m_service->busyPart = second;
        const Ejection ejection = ejectInBackground();
        QCOMPARE(ejection.outcome, Ejection::Outcome::InUse);
        QCOMPARE(ejection.inUse, "/run/media/second");
    }

    void aDialogSaysWhoUsesTheDisk() {
        QProcess program;
        program.setWorkingDirectory(at(u"stick"_s));
        program.start(u"sleep"_s, {u"60"_s});
        QVERIFY(program.waitForStarted());
        m_service->busy = 1;
        m_window->eject(m_disk);
        QTRY_VERIFY(dialog());
        QTRY_COMPARE(dialog()->users().size(), 1);
        QCOMPARE(dialog()->users().constFirst().name, u"sleep"_s);
        QCOMPARE(dialog()->users().constFirst().whose, DiskUser::Whose::Started);
        QCOMPARE(m_service->done, QStringList());
        QCOMPARE(m_window->active()->folder(), m_disk + "/pictures");
        // The program ends, and nobody has to press anything.
        program.kill();
        program.waitForFinished();
        QTRY_COMPARE(notice(), u"“STICK” can be taken out now"_s);
        QTRY_VERIFY(!dialog());
        QCOMPARE(m_service->done.constFirst(), u"Unmount stick1"_s);
    }

    void aDiskCanStayIn() {
        // Nobody can be seen, so it is not tried again and again.
        m_service->busy = -1;
        m_window->eject(m_disk);
        QTRY_VERIFY(dialog());
        QTest::qWait(1'300);
        QVERIFY(dialog());
        QCOMPARE(dialog()->users().size(), 0);
        const int before = m_service->busy;
        key(Qt::Key_Return);
        QTRY_COMPARE(m_service->busy, before - 1);
        QVERIFY(dialog());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog());
        QCOMPARE(m_window->active()->folder(), m_disk + "/pictures");
        QCOMPARE(m_service->done, QStringList());
    }

    void theReasonIsSaid() {
        m_service->refuses = u"the stick is on fire"_s;
        m_window->eject(m_disk);
        QTRY_VERIFY(m_window->findChild<Dialog *>());
        QVERIFY(!dialog());
        bool said = false;
        for (const QLabel *label : m_window->findChild<Dialog *>()->findChildren<QLabel *>())
            said = said || label->text().contains(m_service->refuses);
        QVERIFY(said);
        key(Qt::Key_Escape);
    }

    void theButtonInPlacesEjects() {
        Places *places = m_window->places();
        places->setDisks(
            {{"/", u"File System"_s, 10, 100, false}, {m_disk, u"STICK"_s, 10, 100, true}});
        const QRect button = places->ejectRectOf(m_disk);
        QVERIFY(places->viewport()->rect().contains(button));
        QTest::mouseClick(places->viewport(), Qt::LeftButton, {}, button.center());
        QTRY_COMPARE(m_service->done, QStringList({u"Unmount stick1"_s, u"PowerOff Stick"_s}));
        QTRY_COMPARE(notice(), u"“STICK” can be taken out now"_s);
    }

private:
    /// The service answers on this thread, so nobody may wait for it here.
    Ejection ejectInBackground() const {
        Ejection result;
        const std::unique_ptr<QThread> thread(QThread::create([&] { result = ejectDisk(m_disk); }));
        QSignalSpy finished(thread.get(), &QThread::finished);
        thread->start();
        if (!thread->isFinished())
            finished.wait(10'000);
        thread->wait();
        return result;
    }
};

/// The bus has to be there first: whoever asks for the bus of the system once keeps its address.
int main(int argc, char **argv) {
    QProcess daemon;
    daemon.start(u"dbus-daemon"_s, {u"--session"_s, u"--nofork"_s, u"--print-address"_s});
    if (daemon.waitForStarted() && daemon.waitForReadyRead()) {
        const QByteArray address = daemon.readLine().trimmed();
        qputenv("NC_TEST_BUS", address);
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", address);
    }
    int result = 1;
    {
        QApplication app(argc, argv);
        DisksTest test;
        result = QTest::qExec(&test, argc, argv);
    }
    daemon.kill();
    daemon.waitForFinished();
    return result;
}

#include "disks_test.moc"
