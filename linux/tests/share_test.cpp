#include "clipboard.h"
#include "notice.h"
#include "palette.h"
#include "share_dialog.h"
#include "window_fixture.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QImage>

/// Files on their way to other programs and other people.
class ShareTest : public WindowFixture {
    Q_OBJECT

    PaletteList *shown() const { return dialog<ShareDialog>()->findChild<PaletteList *>(); }
    QStringList titles() const {
        QStringList titles;
        for (const Found &one : shown()->all())
            titles << one.title + (one.keys.isEmpty() ? QString() : u" "_s + one.keys);
        return titles;
    }

private slots:
    void init() {
        begin();
        fill(u"notes.txt"_s, "Hello\n");
        QDir(m_files->path()).mkpath(u"trip"_s);
        fill(u"trip/a.txt"_s, "a");
        QImage picture(8, 6, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(at(u"red.png"_s)));
        m_apps->apps = {PaintedApps::named("org.mozilla.thunderbird.desktop", u"Thunderbird"_s),
                        PaintedApps::named("editor.desktop", u"Editor"_s),
                        PaintedApps::named("dinosaur.desktop", u"Dinosaur"_s),
                        PaintedApps::named("signal-desktop.desktop", u"Signal"_s),
                        PaintedApps::named("org.telegram.desktop.desktop", u"Telegram"_s)};
        open();
    }
    void cleanup() { end(); }

    void aProgramIsChosenOnce() {
        put(u"notes.txt"_s);
        run("file.openWith");
        auto *palette = m_window->findChild<Palette *>();
        QVERIFY(palette);
        key(Qt::Key_Down);
        key(Qt::Key_Return);
        QCOMPARE(m_apps->opened.size(), 1);
        QCOMPARE(m_apps->opened.constFirst().app, "editor.desktop");
        QCOMPARE(m_apps->opened.constFirst().words, QStringList{at(u"notes.txt"_s)});
        QVERIFY(m_apps->usual.isEmpty());
    }

    void aProgramIsChosenForAlways() {
        put(u"notes.txt"_s);
        run("file.openWith");
        type(u"tele"_s);
        key(Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(m_apps->opened.constFirst().app, "org.telegram.desktop.desktop");
        QCOMPARE(m_apps->usual, "org.telegram.desktop.desktop");
        // A folder has no program.
        put(u"trip"_s);
        QVERIFY(!m_window->commands().find(u"file.openWith"_s)->possible());
    }

    void shareCopies() {
        put(u"red.png"_s);
        run("file.share");
        QVERIFY(dialog<ShareDialog>());
        QCOMPARE(titles(), (QStringList{u"Copy as Picture I"_s, u"Copy as Text T"_s,
                                        u"Copy as File F"_s, u"Copy Path P"_s, u"Open With… W"_s,
                                        u"Thunderbird 1"_s, u"Signal 2"_s, u"Telegram 3"_s}));
        key(Qt::Key_I);
        QTRY_VERIFY(!dialog<ShareDialog>());
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(8, 6));
        run("file.share");
        key(Qt::Key_P);
        QCOMPARE(QGuiApplication::clipboard()->text(), at(u"red.png"_s));
        put(u"notes.txt"_s);
        run("file.share");
        key(Qt::Key_T);
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), u"Hello\n"_s);
        QVERIFY(m_apps->opened.isEmpty());
    }

    void programsGetFilesTheirWay() {
        put(u"notes.txt"_s);
        run("file.share");
        key(Qt::Key_3);
        QCOMPARE(m_apps->opened.size(), 1);
        QCOMPARE(m_apps->opened.constLast().words,
                 (QStringList{u"telegram"_s, u"-sendpath"_s, at(u"notes.txt"_s)}));
        run("file.share");
        key(Qt::Key_1);
        QCOMPARE(m_apps->opened.constLast().words,
                 (QStringList{u"thunderbird"_s, u"-compose"_s,
                              u"attachment='file://%1'"_s.arg(at(u"notes.txt"_s))}));
        // Signal takes files only when somebody pastes them.
        run("file.share");
        key(Qt::Key_2);
        QCOMPARE(m_apps->opened.constLast().app, "signal-desktop.desktop");
        QVERIFY(m_apps->opened.constLast().words.isEmpty());
        QCOMPARE(m_window->notice()->text(), u"Paste it in Signal with Ctrl+V"_s);
        QCOMPARE(filesOnClipboard().paths,
                 QList<QByteArray>{QFile::encodeName(at(u"notes.txt"_s))});
    }

    void aFolderIsPackedFirst() {
        put(u"trip"_s);
        run("file.share");
        QVERIFY(titles().contains(u"Telegram 3"_s));
        QVERIFY(!titles().contains(u"Copy as Text T"_s));
        key(Qt::Key_3);
        QTRY_COMPARE(m_apps->opened.size(), 1);
        const QString sent = m_apps->opened.constFirst().words.constLast();
        QCOMPARE(sent, m_home->filePath(u"shared/trip.zip"_s));
        QVERIFY(QFileInfo(sent).size() > 0);
        QCOMPARE(names().size(), 3);
    }

    void programsHaveAnOrder() {
        put(u"notes.txt"_s);
        run("file.share");
        // Telegram is the last one. It goes up by two.
        key(Qt::Key_Up);
        key(Qt::Key_Up, Qt::ShiftModifier);
        key(Qt::Key_Up, Qt::ShiftModifier);
        key(Qt::Key_Up, Qt::ShiftModifier);
        QVERIFY(titles().contains(u"Telegram 1"_s));
        key(Qt::Key_Escape);
        run("file.share");
        QVERIFY(titles().contains(u"Telegram 1"_s));
        QVERIFY(titles().contains(u"Signal 3"_s));
    }
};

QTEST_MAIN(ShareTest)
#include "share_test.moc"
