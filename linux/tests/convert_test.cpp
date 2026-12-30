#include "file_work.h"
#include "notice.h"
#include "pictures_dialog.h"
#include "window_fixture.h"

#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QSignalSpy>

using PictureFiles::Format;

/// Pictures that become other files.
class ConvertTest : public WindowFixture {
    Q_OBJECT

    void paint(const QString &name, QSize size, const QColor &color) const {
        QImage picture(size, QImage::Format_ARGB32);
        picture.fill(color);
        QVERIFY(picture.save(at(name)));
    }
    QStringList planned() const {
        QStringList all;
        for (const ChangeList::Line &line :
             dialog<PicturesDialog>()->findChild<ChangeList *>()->lines())
            all << line.after;
        return all;
    }
    QByteArray contents(const QString &name) const {
        QFile file(at(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    /// All texts of the window in front.
    QString shownText() const {
        QStringList texts;
        if (dialog<Dialog>())
            for (const auto *label : dialog<Dialog>()->findChildren<QLabel *>())
                texts << label->text();
        return texts.join(u'\n');
    }
    Choice *choice(int number) const {
        return dialog<PicturesDialog>()->findChildren<Choice *>().at(number);
    }

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void aPictureBecomesEveryFormat() {
        paint(u"red.png"_s, QSize(300, 200), Qt::red);
        QVERIFY(PictureFiles::formats().contains(Format::Png));
        QVERIFY(PictureFiles::formats().contains(Format::Jpeg));
        for (const Format format : PictureFiles::formats()) {
            QString problem;
            const QImage picture =
                PictureFiles::read(QFile::encodeName(at(u"red.png"_s)), {}, problem);
            QCOMPARE(picture.size(), QSize(300, 200));
            const QByteArray bytes = PictureFiles::write(picture, {format, 80, 0}, problem);
            QVERIFY2(!bytes.isEmpty(), qPrintable(problem));
            const QImage back = QImage::fromData(bytes);
            const bool isIcon = format == Format::Ico;
            QVERIFY2(!back.isNull(), qPrintable(PictureFiles::titleOf(format)));
            QCOMPARE(back.width(), isIcon ? 256 : 300);
            const QColor color = back.pixelColor(100, 100);
            QVERIFY(color.red() > 240 && color.green() < 20 && color.blue() < 20);
        }
    }

    void sizesOnlyBecomeSmaller() {
        QString problem;
        QImage picture(2000, 1000, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        QCOMPARE(
            QImage::fromData(PictureFiles::write(picture, {Format::Png, 80, 500}, problem)).size(),
            QSize(500, 250));
        QCOMPARE(
            QImage::fromData(PictureFiles::write(picture, {Format::Png, 80, 3840}, problem)).size(),
            QSize(2000, 1000));
    }

    void clearPartsBecomeWhiteWhereThereAreNone() {
        QString problem;
        QImage picture(20, 20, QImage::Format_ARGB32);
        picture.fill(Qt::transparent);
        const QImage back =
            QImage::fromData(PictureFiles::write(picture, {Format::Jpeg, 92, 0}, problem));
        QVERIFY(back.pixelColor(10, 10).lightness() > 250);
        QCOMPARE(QImage::fromData(PictureFiles::write(picture, {Format::Png, 92, 0}, problem))
                     .pixelColor(3, 3)
                     .alpha(),
                 0);
    }

    void aPhotographIsUpright() {
        QImage picture(40, 20, QImage::Format_RGB32);
        picture.fill(Qt::green);
        QImageWriter writer(at(u"turned.jpg"_s));
        writer.setTransformation(QImageIOHandler::TransformationRotate90);
        QVERIFY(writer.write(picture));
        QString problem;
        QCOMPARE(PictureFiles::read(QFile::encodeName(at(u"turned.jpg"_s)), {}, problem).size(),
                 QSize(20, 40));
    }

    void newFilesTakeNoName() {
        fill(u"a.png"_s, "old");
        QString problem;
        const QByteArray folder = QFile::encodeName(m_files->path());
        QCOMPARE(nameOf(writeNewFile(folder, u"a"_s, u".png"_s, "new", {}, problem)), "a (2).png");
        QCOMPARE(nameOf(writeNewFile(folder, u"a"_s, u".png"_s, "new", {}, problem)), "a (3).png");
        // A link that leads nowhere has a name, too.
        QVERIFY(QFile::link(u"/nowhere"_s, at(u"b.png"_s)));
        QCOMPARE(nameOf(writeNewFile(folder, u"b"_s, u".png"_s, "new", {}, problem)), "b (2).png");
        const QByteArray longName =
            writeNewFile(folder, QString(300, u'ü'), u".png"_s, "new", {}, problem);
        QVERIFY2(!longName.isEmpty(), qPrintable(problem));
        QVERIFY(writeNewFile(folder + "/none", u"a"_s, u".png"_s, "new", {}, problem).isEmpty());
        QVERIFY(!problem.isEmpty());
    }

    void severalAreConvertedAndTakenBack() {
        paint(u"a.png"_s, QSize(60, 40), Qt::red);
        paint(u"b.png"_s, QSize(60, 40), Qt::blue);
        fill(u"b.jpg"_s, "is there already");
        fill(u"c.txt"_s, "no picture");
        const QDateTime taken = QDateTime::currentDateTime().addYears(-3);
        QFile old(at(u"a.png"_s));
        QVERIFY(old.open(QIODevice::ReadWrite));
        QVERIFY(old.setFileTime(taken, QFileDevice::FileModificationTime));
        old.close();
        open();
        put(u"c.txt"_s);
        QVERIFY(!m_window->commands().find(u"file.convertPictures"_s)->isPossible());
        put(u"a.png"_s);
        key(Qt::Key_Insert);
        put(u"b.png"_s);
        key(Qt::Key_Insert);
        run("file.convertPictures");
        QVERIFY(dialog<PicturesDialog>());
        const int jpeg = static_cast<int>(PictureFiles::formats().indexOf(Format::Jpeg));
        choice(0)->setCurrent(jpeg);
        emit choice(0)->chosen(jpeg);
        QTRY_COMPARE(planned(), (QStringList{u"a.jpg"_s, u"b (2).jpg"_s}));
        // The size of the first one is there before anything happens.
        QTRY_VERIFY(
            std::ranges::any_of(dialog<PicturesDialog>()->findChildren<Label *>(),
                                [](Label *one) { return one->text().contains("becomes"_L1); }));
        Choice *names = dialog<PicturesDialog>()->findChildren<Choice *>().constLast();
        names->setCurrent(1);
        emit names->chosen(1);
        QCOMPARE(planned(), (QStringList{u"a.jpg"_s, QString()}));
        names->setCurrent(0);
        emit names->chosen(0);
        key(Qt::Key_Return);
        QTRY_VERIFY(QFile::exists(at(u"b (2).jpg"_s)));
        QTRY_COMPARE(m_window->notice()->text(), u"2 files are ready"_s);
        QCOMPARE(QImage(at(u"a.jpg"_s)).size(), QSize(60, 40));
        QCOMPARE(QFileInfo(at(u"a.jpg"_s)).lastModified().date(), taken.date());
        QCOMPARE(contents(u"b.jpg"_s), "is there already");
        QTest::mouseClick(
            m_window->notice(), Qt::LeftButton, {},
            QPoint(m_window->notice()->width() - 30, m_window->notice()->height() / 2));
        QTRY_VERIFY(!QFile::exists(at(u"a.jpg"_s)) && !QFile::exists(at(u"b (2).jpg"_s)));
        QVERIFY(QFile::exists(at(u"a.png"_s)) && QFile::exists(at(u"b.jpg"_s)));
    }

    void whatIsNoPictureIsTold() {
        fill(u"broken.png"_s, "no picture at all");
        open();
        put(u"broken.png"_s);
        run("file.convertPictures");
        QTRY_VERIFY(dialog<PicturesDialog>());
        key(Qt::Key_Return);
        QTRY_VERIFY(shownText().contains(u"broken.png: "_s));
        QCOMPARE(names().size(), 1);
    }

    void workCanBeStopped() {
        open();
        std::atomic<int> begun = 0;
        QList<FileWork::Task> tasks;
        for (int i = 0; i < 50; ++i)
            tasks.append({QByteArray::number(i), [&begun](const Archives::GoOn &goOn) {
                              ++begun;
                              for (int wait = 0; wait < 400 && goOn->load(); ++wait)
                                  QThread::msleep(5);
                              return Made{};
                          }});
        auto *work = new FileWork(m_window.get(), u"Working"_s, tasks);
        QSignalSpy finished(work, &FileWork::finished);
        QTRY_VERIFY(dialog<ReadingDialog>());
        dialog<ReadingDialog>()->findChild<Button *>()->clicked();
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(begun.load(), 1);
        QTRY_VERIFY(!dialog<Dialog>());
    }
};

QTEST_MAIN(ConvertTest)
#include "convert_test.moc"
