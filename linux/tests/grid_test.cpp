#include "window_fixture.h"

#include <QDirIterator>
#include <QImage>
#include <QLineEdit>
#include <QPainter>

/// Files as tiles, and small pictures of what is in them.
class GridTest : public WindowFixture {
    Q_OBJECT

private:
    void photo(const QString &name, const QSize &size, const QColor &color) const {
        QImage image(size, QImage::Format_RGB32);
        image.fill(color);
        QVERIFY(image.save(at(name)));
    }
    void run(const char *command) const {
        m_window->commands().run(QLatin1StringView(command));
        ready();
    }
    /// What is drawn there, in the list of the active pane.
    QColor seen(const QPoint &position) const {
        return list()->viewport()->grab().toImage().pixelColor(position);
    }
    /// The tile under this place, found with a click like a person does it.
    QString clicked(const QPoint &position, Qt::KeyboardModifiers modifiers = {}) const {
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, modifiers, position);
        return current();
    }
    QSize cell() const {
        const int across =
            list()->linesOnScreen() / qMax(1, list()->viewport()->height() / rowOf());
        return {(list()->viewport()->width() - px(16)) / across, rowOf()};
    }
    int rowOf() const { return px(list()->tileSide() + 66); }
    /// The middle of the picture of a tile.
    QPoint middle(int column, int row) const {
        const QSize size = cell();
        return {px(8) + size.width() * column + size.width() / 2,
                px(6) + size.height() * row + px(2 + 10 + list()->tileSide() / 2)};
    }

private slots:
    void init() {
        begin();
        QDir(m_files->path()).mkpath(u"folder/inside"_s);
        for (int i = 1; i <= 20; ++i)
            write(u"file %1.txt"_s.arg(i, 2, 10, QLatin1Char('0')));
        open(m_files->path());
        // With room for five tiles in a row.
        run("view.onePane");
        run("view.grid");
    }
    void cleanup() { end(); }

    void arrowsWalkOverTiles() {
        const int across =
            list()->linesOnScreen() / qMax(1, list()->viewport()->height() / rowOf());
        QVERIFY(across >= 2);
        list()->setCursorPath("folder");
        key(Qt::Key_Right);
        QCOMPARE(current(), u"file 01.txt"_s);
        key(Qt::Key_Down);
        QCOMPARE(current(), u"file %1.txt"_s.arg(1 + across, 2, 10, QLatin1Char('0')));
        key(Qt::Key_Up);
        key(Qt::Key_Left);
        QCOMPARE(current(), u"folder"_s);
        // Nothing above and nothing below: the cursor stays in its column.
        key(Qt::Key_Up);
        QCOMPARE(current(), u"folder"_s);
        key(Qt::Key_End);
        QCOMPARE(current(), u"file 20.txt"_s);
        key(Qt::Key_Down);
        QCOMPARE(current(), u"file 20.txt"_s);
        QVERIFY(list()->scrollPosition() > 0);
        key(Qt::Key_Home);
        QVERIFY(current().isEmpty());
        QCOMPARE(list()->scrollPosition(), 0);
    }

    void shiftMarksARange() {
        list()->setCursorPath("folder");
        key(Qt::Key_Right, Qt::ShiftModifier);
        key(Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(chosen(), (QStringList{u"file 01.txt"_s, u"file 02.txt"_s, u"folder"_s}));
        key(Qt::Key_Left, Qt::ShiftModifier);
        QCOMPARE(marked(), 2);
    }

    void theMouseFindsTheTile() {
        QCOMPARE(clicked(middle(1, 0)), u"folder"_s);
        // The corner marks, like the icon in the list.
        const QPoint corner(middle(1, 0) -
                            QPoint(px(list()->tileSide() / 2), px(list()->tileSide() / 2)));
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, {}, corner);
        QCOMPARE(marked(), 1);
        QTest::mouseDClick(list()->viewport(), Qt::LeftButton, {}, middle(1, 0));
        ready();
        QCOMPARE(readable(m_window->active()->folder()), at(u"folder"_s));
    }

    void aFrameMarksWhatItTouches() {
        QWidget *view = list()->viewport();
        // From the end of the list, where nothing is, up to a tile of the last row.
        list()->setScrollPosition(1000000);
        const QPoint from(view->width() - 2, view->height() - 2);
        QTest::mousePress(view, Qt::LeftButton, {}, from);
        QTest::mouseMove(view, QPoint(px(20), view->height() - px(80)));
        QVERIFY(marked() >= 1);
        const qulonglong many = marked();
        QTest::mouseMove(view, from - QPoint(px(3), px(3)));
        QVERIFY(marked() < many);
        QTest::mouseMove(view, QPoint(px(20), view->height() - px(80)));
        QTest::mouseRelease(view, Qt::LeftButton, {}, QPoint(px(20), view->height() - px(80)));
        QCOMPARE(marked(), many);
        QVERIFY(chosen().contains(u"file 20.txt"_s));
    }

    void photosAreShownAsTheyAre() {
        photo(u"0 red.png"_s, {400, 200}, Qt::red);
        photo(u"0 tall.jpg"_s, {300, 900}, Qt::blue);
        run("go.refresh");
        QTRY_VERIFY(list()->listing()->find("0 tall.jpg"));
        QTRY_VERIFY(seen(middle(2, 0)).red() > 200 && seen(middle(2, 0)).green() < 60);
        QTRY_VERIFY(seen(middle(3, 0)).blue() > 200);
        // Whole, and not cut off: above the wide one is the ground.
        const QPoint above = middle(2, 0) - QPoint(0, px(list()->tileSide() * 2 / 5));
        QVERIFY(seen(above).red() < 120);
        // In the list the same pictures stand in for the icons.
        run("view.list");
        QTRY_VERIFY([&] {
            const QImage image = list()->viewport()->grab().toImage();
            for (int y = 0; y < image.height(); ++y)
                if (image.pixelColor(px(40), y).red() > 200 &&
                    image.pixelColor(px(40), y).green() < 60)
                    return true;
            return false;
        }());
    }

    void aChangedPhotoGetsANewPicture() {
        photo(u"0 one.png"_s, {300, 300}, Qt::red);
        run("go.refresh");
        QTRY_VERIFY(seen(middle(2, 0)).red() > 200);
        photo(u"0 one.png"_s, {320, 320}, Qt::green);
        run("go.refresh");
        QTRY_VERIFY(seen(middle(2, 0)).green() > 200 && seen(middle(2, 0)).red() < 60);
    }

    void aDamagedPhotoKeepsItsIcon() {
        QFile file(at(u"0 bad.png"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("this is no picture");
        file.close();
        run("go.refresh");
        QTest::qWait(150);
        QCOMPARE(clicked(middle(2, 0)), u"0 bad.png"_s);
    }

    void theSizeChangesAroundTheFirstTile() {
        for (int i = 21; i <= 90; ++i)
            write(u"file %1.txt"_s.arg(i));
        run("go.refresh");
        QTRY_COMPARE(list()->listing()->count(), 91);
        list()->setScrollPosition(rowOf() * 2);
        const int across =
            list()->linesOnScreen() / qMax(1, list()->viewport()->height() / rowOf());
        const int first = 2 * across;
        for (int i = 0; i < 6; ++i)
            run("view.smallerPictures");
        QCOMPARE(list()->tileSide(), usualTile < leastTile + 144 ? leastTile : usualTile - 144);
        for (int i = 0; i < 6; ++i)
            run("view.largerPictures");
        run("view.usualPictures");
        QCOMPARE(list()->tileSide(), usualTile);
        const int row = (list()->scrollPosition() - px(6) + rowOf() / 2) / rowOf();
        QCOMPARE(row * across, first);
    }

    void eachTabHasItsView() {
        m_window->active()->newTab(QFile::encodeName(at(u"folder"_s)));
        ready();
        QCOMPARE(list()->view(), FileList::View::Grid);
        run("view.list");
        m_window->active()->nextTab(1);
        ready();
        QCOMPARE(list()->view(), FileList::View::Grid);
        QVERIFY(m_window->commands().find(u"view.grid"_s)->isOn());
        list()->setTileSide(200);
        m_window->close();
        m_window.reset();
        m_store = std::make_unique<Store>();
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->resize(1200, 700);
        m_window->show();
        m_window->start({}, {});
        ready();
        QCOMPARE(list()->view(), FileList::View::Grid);
        QCOMPARE(list()->tileSide(), 200);
        m_window->active()->nextTab(1);
        QCOMPARE(list()->view(), FileList::View::List);
    }

    void openedFoldersAreClosed() {
        run("view.list");
        list()->setCursorPath("folder");
        key(Qt::Key_Right);
        QTRY_VERIFY(list()->listing()->find("folder/inside"));
        list()->setCursorPath("folder/inside");
        run("view.grid");
        QVERIFY(!list()->listing()->find("folder/inside"));
        QCOMPARE(current(), u"folder"_s);
    }

    void aNameIsChangedInItsTile() {
        list()->setCursorPath("file 01.txt");
        run("file.rename");
        QVERIFY(list()->isRenaming());
        auto *field = list()->viewport()->findChild<QLineEdit *>();
        QVERIFY(field && field->hasFocus());
        QVERIFY(
            field->geometry().contains(middle(2, 0) + QPoint(0, px(list()->tileSide() / 2 + 14))));
        field->setText(u"new.txt"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(QFile::exists(at(u"new.txt"_s)));
    }

    void slowPicturesAreKeptOnTheDisk() {
        QTemporaryDir kept;
        Thumbnails::the().setFolder(kept.path());
        // Noise takes long to read and does not get small.
        QImage noise(5000, 5000, QImage::Format_RGB32);
        quint32 seed = 1;
        for (int y = 0; y < noise.height(); ++y) {
            auto *line = reinterpret_cast<quint32 *>(noise.scanLine(y));
            for (int x = 0; x < noise.width(); ++x)
                line[x] = 0xff000000 | (seed = seed * 1664525 + 1013904223) >> 8;
        }
        QVERIFY(noise.save(at(u"0 noise.png"_s), nullptr, 100));
        run("go.refresh");
        const QByteArray path = QFile::encodeName(at(u"0 noise.png"_s));
        const QFileInfo info(at(u"0 noise.png"_s));
        const Thumbnails::Wish wish{path, info.lastModified().toSecsSinceEpoch(),
                                    static_cast<quint64>(info.size())};
        QTRY_VERIFY_WITH_TIMEOUT(!Thumbnails::the().find(wish).isNull(), 20000);
        QDirIterator files(kept.path(), QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(files.hasNext());
        // Nothing in it says which file it is about.
        QVERIFY(!files.next().contains(u"noise"_s));
        Thumbnails::the().setFolder({});
    }
};

QTEST_MAIN(GridTest)
#include "grid_test.moc"
