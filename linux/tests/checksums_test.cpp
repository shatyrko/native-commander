#include "checksums_dialog.h"
#include "notice.h"
#include "window_fixture.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QProcess>

/// Checksums of files, and lists of them.
class ChecksumsTest : public WindowFixture {
    Q_OBJECT

    static QByteArray sha(const QByteArray &contents) {
        return QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex();
    }
    static QByteArray md5(const QByteArray &contents) {
        return QCryptographicHash::hash(contents, QCryptographicHash::Md5).toHex();
    }
    void show(const QStringList &names) {
        for (const QString &name : names)
            if (names.size() > 1)
                mark(name);
            else
                put(name);
        run("file.checksums");
        QTRY_VERIFY(dialog<ChecksumsDialog>());
        QTRY_VERIFY(dialog<ChecksumsDialog>()->isDone());
    }
    void mark(const QString &name) {
        put(name);
        key(Qt::Key_Insert);
    }
    void click(const QString &text) const {
        for (Button *button : dialog<ChecksumsDialog>()->findChildren<Button *>())
            if (button->text() == text) {
                QVERIFY(button->isEnabled());
                return QTest::mouseClick(button, Qt::LeftButton);
            }
        QFAIL("There is no such button");
    }
    QString verdict() const { return dialog<ChecksumsDialog>()->verdict()->text(); }
    QString line(int index) const {
        const SumList::Line line = dialog<ChecksumsDialog>()->files()->lines().at(index);
        return line.name + u": "_s + line.text;
    }

private slots:
    void init() {
        QGuiApplication::clipboard()->clear();
        begin();
    }
    void cleanup() { end(); }

    void aFileIsComparedWithACopiedSum() {
        fill(u"a.iso"_s, "hello");
        QGuiApplication::clipboard()->setText(
            QString::fromLatin1("SHA256: " + sha("hello").toUpper()));
        open();
        show({u"a.iso"_s});
        // It was copied before, so nobody has to paste it.
        TextField *field = dialog<ChecksumsDialog>()->field();
        QCOMPARE(field->text(), QString::fromLatin1(sha("hello")));
        QCOMPARE(verdict(), u"SHA-256 is the same: this is exactly that file."_s);
        field->setText(QString::fromLatin1(sha("hellO")));
        QCOMPARE(verdict(), u"SHA-256 is different: this is another file, or it is damaged."_s);
        field->setText(QString::fromLatin1(md5("hello")));
        QVERIFY(verdict().startsWith(u"MD5 is the same: the file is complete."_s));
        field->setText(u"hello"_s);
        QCOMPARE(verdict(), u"This is no MD5, SHA-1, SHA-256 or SHA-512."_s);
        field->clear();
        QVERIFY(verdict().isEmpty());
        QGuiApplication::clipboard()->setText(u"something else"_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ChecksumsDialog>());
        show({u"a.iso"_s});
        QVERIFY(dialog<ChecksumsDialog>()->field()->text().isEmpty());
    }

    void aFileInAnArchiveIsCountedToo() {
        fill(u"in/a.iso"_s, "hello");
        fill(u"in/SHA256SUMS"_s, sha("hello") + "  a.iso\n");
        QProcess tar;
        tar.start(u"tar"_s,
                  {u"-C"_s, at(u"in"_s), u"-cf"_s, at(u"x.tar"_s), u"a.iso"_s, u"SHA256SUMS"_s});
        QVERIFY(tar.waitForFinished() && tar.exitCode() == 0);
        open(at(u"x.tar"_s));
        QTRY_VERIFY(names().contains(u"a.iso"_s));
        list()->setCursorPath("a.iso");
        run("file.checksums");
        QTRY_VERIFY(dialog<ChecksumsDialog>() && dialog<ChecksumsDialog>()->isDone());
        dialog<ChecksumsDialog>()->field()->setText(QString::fromLatin1(sha("hello")));
        QCOMPARE(verdict(), u"SHA-256 is the same: this is exactly that file."_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ChecksumsDialog>());
        list()->setCursorPath("SHA256SUMS");
        run("file.checksums");
        QTRY_VERIFY(dialog<ChecksumsDialog>() && dialog<ChecksumsDialog>()->isDone());
        QCOMPARE(verdict(), u"The file is right."_s);
    }

    void aListInTheFolderIsAsked() {
        fill(u"a.iso"_s, "hello");
        fill(u"b.iso"_s, "hello");
        fill(u"SHA256SUMS"_s, sha("hello") + "  a.iso\n" + sha("other") + " *b.iso\n");
        open();
        show({u"a.iso"_s});
        QCOMPARE(verdict(), u"It is what “SHA256SUMS” in this folder says."_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ChecksumsDialog>());
        show({u"b.iso"_s});
        QVERIFY(verdict().startsWith(u"“SHA256SUMS” in this folder says something else"_s));
    }

    void severalFilesAreCompared() {
        fill(u"a"_s, "hello");
        fill(u"b"_s, "other");
        fill(u"c"_s, "hello");
        open();
        show({u"a"_s, u"c"_s});
        QCOMPARE(verdict(), u"Both files are the same."_s);
        QCOMPARE(line(1), u"c: same as “a”"_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ChecksumsDialog>());
        mark(u"b"_s);
        run("file.checksums");
        QTRY_VERIFY(dialog<ChecksumsDialog>() && dialog<ChecksumsDialog>()->isDone());
        QCOMPARE(verdict(), u"Some files are the same: 2 of 3 are there more than once."_s);
        click(u"Copy All"_s);
        const QString all = QGuiApplication::clipboard()->text();
        QCOMPARE(all.count(u'\n'), 3);
        QVERIFY(all.contains(QString::fromLatin1(sha("other") + "  b\n")));
        click(u"Save as File"_s);
        QTRY_COMPARE(m_window->notice()->text(), u"“SHA256SUMS” is ready"_s);
        QCOMPARE(QString::fromUtf8(read(u"SHA256SUMS"_s)), all);
    }

    void aListIsChecked() {
        fill(u"a"_s, "hello");
        fill(u"sub/b"_s, "hello");
        fill(u"sums.md5"_s, "# a remark\n" + md5("hello") + "  a\n" + md5("else") + "  ./sub/b\n" +
                                md5("x") + "  c\n");
        open();
        show({u"sums.md5"_s});
        QCOMPARE(line(0), u"a: right"_s);
        QCOMPARE(line(1), u"sub/b: different"_s);
        QCOMPARE(line(2), u"c: not there"_s);
        QCOMPARE(verdict(), u"One file is damaged, or it is another one. One file is not there. "
                            "1 of 3 are right."_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ChecksumsDialog>());
        // A sum alone belongs to the file that is called like the list.
        fill(u"a.md5"_s, md5("hello") + "\n");
        QTRY_VERIFY(names().contains(u"a.md5"_s));
        show({u"a.md5"_s});
        QCOMPARE(verdict(), u"The file is right."_s);
    }

    void whatOnlyLooksLikeAListIsAFile() {
        fill(u"notes.md5"_s, "nothing of that kind");
        open();
        show({u"notes.md5"_s});
        QVERIFY(dialog<ChecksumsDialog>()->field());
        click(u"Save as File"_s);
        QTRY_COMPARE(m_window->notice()->text(), u"“notes.md5.sha256” is ready"_s);
        QCOMPARE(read(u"notes.md5.sha256"_s), sha("nothing of that kind") + "  notes.md5\n");
    }
};

QTEST_MAIN(ChecksumsTest)
#include "checksums_test.moc"
