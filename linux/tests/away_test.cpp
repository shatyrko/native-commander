#include "window_fixture.h"

#include "job_panel.h"

#include <QApplication>
#include <QProcess>

#include <cstdio>
#include <unistd.h>

/// A disk that is not there any more, as a person sees it. The disk is a real one for the system:
/// this program runs with a table of file systems for itself, in which it may attach and detach
/// some.
class AwayTest : public WindowFixture {
    Q_OBJECT

private:
    using State = Operations::JobState;

    std::unique_ptr<QTemporaryDir> m_disk;

    static void system(const QString &program, const QStringList &arguments) {
        QProcess process;
        process.start(program, arguments);
        QVERIFY(process.waitForFinished());
        QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
    }
    void attach() const { system(u"mount"_s, {u"--bind"_s, m_disk->path(), at(u"STICK"_s)}); }
    void detach() const { system(u"umount"_s, {u"--lazy"_s, at(u"STICK"_s)}); }

    Operations::Job job() const {
        const QList<Operations::Job> jobs = m_window->operations().jobs();
        return jobs.isEmpty() ? Operations::Job{} : jobs.last();
    }

    /// The program was closed in the middle of a copy, and now it is open again without the disk.
    void goOnWithoutTheDisk() {
        open(at(u"from"_s), at(u"STICK"_s));
        put(u"letters"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(job().files.done > 100);
        m_window.reset();
        detach();
        open(at(u"from"_s), at(u"from"_s));
        QTRY_COMPARE(job().state, State::Interrupted);
        m_window->operations().resume(job().id);
        QTRY_COMPARE(job().state, State::Away);
    }

private slots:
    void init() {
        begin();
        m_store->settings.askBeforeCopy = false;
        m_disk = std::make_unique<QTemporaryDir>();
        // Something of its own, so that it is not the disk with all the other files.
        system(u"mount"_s, {u"-t"_s, u"tmpfs"_s, u"stick"_s, m_disk->path()});
        QDir(m_files->path()).mkpath(u"STICK"_s);
        attach();
        for (int i = 0; i < 20'000; ++i)
            fill(u"from/letters/%1.txt"_s.arg(i), "hello");
    }
    void cleanup() {
        end();
        system(u"umount"_s, {u"--lazy"_s, m_disk->path()});
    }

    void theJobGoesOnWhenTheDiskIsBack() {
        goOnWithoutTheDisk();
        QCOMPARE(job().waitsFor, u"STICK"_s);
        QVERIFY(progressText(job()).startsWith(u"“STICK” is not connected"_s));
        QVERIFY(job().failures.isEmpty());
        run("view.jobs");
        auto *panel = dialog<JobPanel>();
        QVERIFY(panel);
        const QByteArray picture = qgetenv("NC_TEST_PICTURE");
        if (!picture.isEmpty())
            QVERIFY(m_window->grab().save(QFile::decodeName(picture)));
        // To look at once does not help as long as it is not there.
        m_window->operations().resume(job().id);
        QTest::qWait(100);
        QCOMPARE(job().state, State::Away);
        attach();
        m_window->operations().resume(job().id);
        QTRY_COMPARE_WITH_TIMEOUT(job().state, State::Done, 30'000);
        QCOMPARE(job().files.done, 20'000U);
        QCOMPARE(QDir(at(u"STICK/letters"_s)).count(), 20'002U);
        detach();
    }

    void stoppingSaysWhatMayBeLeft() {
        goOnWithoutTheDisk();
        m_window->operations().cancel(job().id);
        QTRY_COMPARE(job().state, State::Cancelled);
        QVERIFY(job().failures.isEmpty());
        QCOMPARE(job().notes.size(), 1);
        QVERIFY(job().notes.first().contains(u"unfinished hidden file"_s));
    }
};

int main(int argc, char **argv) {
    constexpr const char *inside = "NC_TEST_OWN_TABLE";
    if (!qEnvironmentVariableIsSet(inside)) {
        const QStringList own = {u"--user"_s, u"--map-root-user"_s, u"--mount"_s};
        if (QProcess::execute(u"unshare"_s, own + QStringList{u"true"_s}) != 0) {
            std::puts("skipped: this system does not let people attach file systems");
            return 0;
        }
        qputenv(inside, "1");
        std::vector<char *> arguments;
        for (const char *one : {"unshare", "--user", "--map-root-user", "--mount"})
            arguments.push_back(const_cast<char *>(one));
        arguments.insert(arguments.end(), argv, argv + argc);
        arguments.push_back(nullptr);
        execvp("unshare", arguments.data());
        std::perror("unshare");
        return 1;
    }
    const QApplication application(argc, argv);
    AwayTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "away_test.moc"
