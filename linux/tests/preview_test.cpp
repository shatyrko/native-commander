#include "file_panel.h"
#include "font_view.h"
#include "model_view.h"
#include "package_view.h"
#include "quick_view.h"
#include "sheet_view.h"
#include "window_fixture.h"

#include <QDirIterator>
#include <QPlainTextEdit>

/// Files that few programs show without being asked: packages, databases, models, fonts, films.
class PreviewTest : public WindowFixture {
    Q_OBJECT

    QuickView *quick() const { return m_window->findChild<QuickView *>(); }
    FileView *view() const { return quick() ? quick()->panel()->view() : nullptr; }
    const Preview *shown() const { return view() ? view()->shown() : nullptr; }
    bool isShown(const QString &name) const {
        return shown() && shown()->path == QFile::encodeName(at(name));
    }
    /// Opens Quick View on a file, or goes to it there.
    void look(const QString &name) const {
        put(name);
        if (!quick())
            key(Qt::Key_Space);
        QTRY_VERIFY2(isShown(name), qPrintable(name));
        // It has to have grown to its size before it hears the keys.
        QTRY_VERIFY(view()->isVisible());
    }
    QString text() const { return view()->findChild<QPlainTextEdit *>()->toPlainText(); }

    static QByteArray hex(const char *digits) { return QByteArray::fromHex(digits); }
    /// A second of silence.
    static QByteArray sound() {
        QByteArray wave = hex("52494646a41f000057415645666d74201000000001000100401f0000401f0000"
                              "01000800646174610000000000");
        wave.chop(5);
        const QByteArray silence(8000, '\x80');
        const auto length = static_cast<quint32>(silence.size());
        for (int i = 0; i < 4; ++i)
            wave.append(static_cast<char>(length >> (8 * i) & 0xff));
        return wave + silence;
    }

private slots:
    void init() {
        begin();
        fill(u"plain.txt"_s, "a text\n");
    }
    void cleanup() { end(); }

    void anArchiveTellsWhatIsInIt() {
        fill(u"trip/days/first.txt"_s, QByteArray(3000, 'a'));
        fill(u"trip/days/second.txt"_s, QByteArray(2000, 'b'));
        fill(u"trip/notes.txt"_s, QByteArray(1000, 'c'));
        Operations::PackOrder order;
        for (const QString &name : {u"trip/days"_s, u"trip/notes.txt"_s})
            order.sources.append(QFile::encodeName(at(name)));
        order.folder = QFile::encodeName(m_files->path());
        order.name = "trip.zip";
        order.format = Operations::PackFormat::Zip;
        Operations operations(QFile::encodeName(m_home->filePath(u"packing"_s)));
        const Operations::JobId job = operations.pack(order, nullptr);
        QTRY_VERIFY(operations.job(job) && operations.job(job)->isOver());

        open();
        look(u"trip.zip"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Package);
        const auto *package = view()->findChild<PackageView *>();
        QVERIFY(package->isVisible());
        QCOMPARE(package->title(), u"%1 | 3 files in 1 folder"_s.arg(formatSize(6000)));
        QCOMPARE(package->rows(), QStringList({u"days | "_s + formatSize(5000),
                                               u"notes.txt | "_s + formatSize(1000)}));
        QVERIFY(view()->details().contains(u"3 files"_s));
        QVERIFY(!view()->canZoom());
        // A click on something in it goes there.
        emit view()->pathWanted(QFile::encodeName(at(u"trip.zip/days"_s)));
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
        QTRY_COMPARE(current(), u"days"_s);
    }

    void aPackageOfASystemTellsAboutItself() {
        const QString file = QFINDTESTDATA("files/small.deb");
        QVERIFY(QFile::copy(file, at(u"small.deb"_s)));
        open();
        look(u"small.deb"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Package);
        const auto *package = view()->findChild<PackageView *>();
        QCOMPARE(package->title(), u"small  1.2 | Package for Debian and Ubuntu"_s);
        QCOMPARE(package->factNamed(u"Needs"_s), u"libc6 (>= 2.34), zlib1g"_s);
        QCOMPARE(package->factNamed(u"Made for"_s), u"amd64"_s);
        QCOMPARE(package->rows(), QStringList(u"usr/bin/small"_s));
    }

    void aCompressedFileIsShownByWhatIsInIt() {
        const QByteArray packed = hex("1f8b08000000000002ffcbcf4be52a29cfe72ac9284a4de50200b6d5e625"
                                      "0e000000");
        fill(u"words.txt.gz"_s, packed);
        open();
        look(u"words.txt.gz"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Text);
        QCOMPARE(text(), u"one\ntwo\nthree\n"_s);
        QVERIFY(!view()->canEdit());
        QVERIFY(view()->facts().contains(u"%1, %2 unpacked"_s.arg(
            formatSize(static_cast<quint64>(packed.size())), formatSize(14))));
        // What cannot be unpacked is shown like any other file.
        fill(u"broken.txt.gz"_s, packed.first(12) + QByteArray(30, '\7'));
        QTRY_VERIFY(names().contains(u"broken.txt.gz"_s));
        look(u"broken.txt.gz"_s);
        QVERIFY(shown()->kind == Preview::Kind::Bytes || shown()->kind == Preview::Kind::Package);
    }

    void aDatabaseIsShownAsTables() {
        const QString file = QFINDTESTDATA("../../documents/tests/files/small.sqlite");
        QVERIFY(QFile::copy(file, at(u"cookies"_s)));
        open();
        look(u"cookies"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Document);
        QVERIFY(view()->findChild<SheetView *>()->isVisible());
        QStringList tables;
        for (const Sheet &sheet : shown()->sheets)
            tables << sheet.name;
        QVERIFY(tables.contains(u"songs"_s) && tables.contains(u"pairs"_s));
    }

    void aTextOnOneLineGetsLines() {
        const QByteArray json =
            "{\"boats\":[{\"name\":\"Seagull\"},{\"name\":\"Wave\"}],\"open\":true}";
        fill(u"data.json"_s, json);
        fill(u"good.json"_s, "{\n  \"open\": true\n}\n");
        open();
        look(u"data.json"_s);
        QVERIFY(text().startsWith(u"{\n  \"boats\": ["_s));
        QVERIFY(view()->isTidied() && view()->canEdit());
        key(Qt::Key_M);
        QCOMPARE(text(), QString::fromUtf8(json));
        key(Qt::Key_M);
        QVERIFY(text().contains(u"\n  \"open\": true\n"_s));
        look(u"good.json"_s);
        QVERIFY(!view()->hasSource());
    }

    void theEndOfALogIsShown() {
        QByteArray log;
        for (int i = 0; log.size() < 3 * 1024 * 1024; ++i)
            log += "line " + QByteArray::number(i) + " of a long story\n";
        fill(u"server.log.1"_s, log);
        fill(u"short.log"_s, "only this\n");
        open();
        look(u"server.log.1"_s);
        QVERIFY(shown()->isCut && shown()->isFromEnd);
        QVERIFY(text().startsWith(u"line "_s));
        QVERIFY(log.endsWith(text().last(60).toUtf8()));
        const QScrollBar *bar = view()->findChild<QPlainTextEdit *>()->verticalScrollBar();
        QVERIFY(bar->maximum() > 0);
        QCOMPARE(bar->value(), bar->maximum());
        QVERIFY(view()->facts().contains(u"only the end is shown"_s));
        look(u"short.log"_s);
        QCOMPARE(text(), u"only this\n"_s);
    }

    void aModelCanBeTurned() {
        fill(u"box.obj"_s, "v 0 0 0\nv 4 0 0\nv 4 3 0\nv 0 3 0\nf 1 2 3 4\n");
        fill(u"broken.stl"_s, "solid but no more\n");
        open();
        look(u"box.obj"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Model);
        QVERIFY(view()->details().contains(u"2 triangles"_s));
        auto *model = view()->findChild<ModelView *>();
        const NcView before = model->looks();
        key(Qt::Key_Right, Qt::ShiftModifier);
        QVERIFY(model->looks().turn != before.turn);
        QVERIFY(isShown(u"box.obj"_s));
        key(Qt::Key_Plus);
        QVERIFY(model->looks().zoom > before.zoom);
        const QPoint middle = model->rect().center();
        QTest::mousePress(model, Qt::LeftButton, {}, middle);
        QTest::mouseMove(model, middle + QPoint(0, 40));
        QTest::mouseRelease(model, Qt::LeftButton, {}, middle + QPoint(0, 40));
        QVERIFY(model->looks().tilt > before.tilt);
        // Edges become smooth a moment later.
        QTRY_VERIFY(model->looks().is_fine);
        const QImage picture = model->grab().toImage();
        QVERIFY(picture.pixel(picture.rect().center()) != picture.pixel(2, 2));
        key(Qt::Key_0);
        QCOMPARE(model->looks().turn, before.turn);
        QCOMPARE(model->looks().zoom, 1.0F);
        look(u"broken.stl"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Text);
    }

    void aFontShowsItsLetters() {
        QString font;
        for (QDirIterator files(u"/usr/share/fonts"_s, {u"*Sans-Regular.ttf"_s}, QDir::Files,
                                QDirIterator::Subdirectories);
             font.isEmpty() && files.hasNext();)
            font = files.next();
        fill(u"broken.ttf"_s, QByteArray("\0\1\0\0", 4) + QByteArray(200, '\3'));
        open();
        look(u"broken.ttf"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Font);
        QVERIFY(!view()->canZoom());
        if (font.isEmpty())
            QSKIP("There is no font to look at");
        QVERIFY(QFile::copy(font, at(u"good.ttf"_s)));
        QTRY_VERIFY(names().contains(u"good.ttf"_s));
        look(u"good.ttf"_s);
        const auto *letters = view()->findChild<FontView *>();
        QVERIFY(letters->isVisible());
        QVERIFY(letters->samples().constFirst().startsWith(u"The quick"_s));
        QVERIFY(view()->details().contains(letters->title()));
    }

    void aPictureThatIsTooLargeSaysSo() {
        fill(
            u"huge.png"_s,
            hex("89504e470d0a1a0a0000000d494844520000ea600000c350080200000051ef99f70000000c49444154"
                "789c6360a03d00000064000186643c350000000049454e44ae426082"));
        open();
        look(u"huge.png"_s);
        QCOMPARE(shown()->kind, Preview::Kind::Problem);
        QVERIFY(shown()->text.contains(formatCount(60000)));
    }

    void musicPlaysInQuickViewOnly() {
        fill(u"song.wav"_s, sound());
        open();
        if (!MediaView::isPossible()) {
            look(u"song.wav"_s);
            QVERIFY(!view()->mediaView());
            return;
        }
        run("view.preview");
        put(u"song.wav"_s);
        const FileView *beside = m_window->preview()->view();
        QTRY_VERIFY(beside->mediaView());
        QVERIFY(!beside->mediaView()->isPlaying());
        QCOMPARE(beside->mediaView()->length(), 1000);
        run("view.preview");

        look(u"song.wav"_s);
        QTRY_VERIFY(view()->mediaView() && view()->mediaView()->isPlaying());
        const MediaView *media = view()->mediaView();
        key(Qt::Key_P);
        QTRY_VERIFY(!media->isPlaying());
        key(Qt::Key_P);
        QTRY_VERIFY(media->isPlaying());
        // Something else is shown, so it has to be quiet.
        look(u"plain.txt"_s);
        QVERIFY(!view()->mediaView() && !media->isPlaying());

        m_store->settings.playsAtOnce = false;
        key(Qt::Key_Escape);
        QTRY_VERIFY(!quick());
        look(u"song.wav"_s);
        QTRY_VERIFY(view()->mediaView());
        QVERIFY(!view()->mediaView()->isPlaying());
    }
};

QTEST_MAIN(PreviewTest)
#include "preview_test.moc"
